"""Exercise native messaging, browser IPC, real PADT, and persistent intervals."""

import json
import os
import select
import signal
import socket
import sqlite3
import struct
import subprocess
import sys
import tempfile
from contextlib import closing, contextmanager
from pathlib import Path

from idle_integration import binary, expect, hook, listener, log

host_binary = sys.argv[2]
header = struct.Struct('=I')


def frame(value):
    body = json.dumps(value, ensure_ascii=False).encode()
    return header.pack(len(body)) + body


def tab(window, number, url, title):
    return dict(type='tab', window_id=window, tab_id=number, url=url, title=title)


def snapshot(focused, *windows, **extra):
    return dict(type='snapshot', focused_window_id=focused, windows=windows, **extra)


def browser_focus(window):
    return dict(type='focus', window_id=window)


def send(host, *messages):
    host.stdin.write(b''.join(map(frame, messages)))
    host.stdin.flush()


def niri(stream, *events):
    stream.sendall(b''.join(json.dumps(event).encode() + b'\n' for event in events))


def desktop_focus(stream, window):
    niri(stream, {'WindowFocusChanged': {'id': window}})


def window(number, title, *, focused=False, pid=os.getpid(), app='chromium'):
    return dict(id=number, title=title, is_focused=focused, pid=pid, app_id=app, workspace_id=1)


def quiet(proc):
    assert not select.select([proc.stdout], [], [], 0.08)[0], 'unexpected desktop or activity event'


def activity(proc, window_id):
    assert f' window={window_id} ' in expect(proc, '[activity]')


@contextmanager
def daemon(*windows):
    log.clear()
    with subprocess.Popen([binary], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0) as proc:
        try:
            with compositor.accept()[0] as stream:
                stream.settimeout(3)
                with stream.makefile('rb') as request:
                    assert request.readline() == b'"EventStream"\n'
                expect(proc, '[tmux] listening')
                assert socket_path.stat().st_mode & 0o077 == 0
                niri(stream, {'Ok': 'Handled'}, {'WorkspacesChanged': {'workspaces': [
                    dict(id=1, active_window_id=windows[0]['id'], is_focused=True)]}},
                    {'WindowsChanged': {'windows': windows}})
                expect(proc, f'[desktop] workspace=occupied window={windows[0]["id"]}')
                yield proc, stream
                if proc.poll() is None:
                    proc.send_signal(signal.SIGTERM)
                out, errors = proc.communicate(timeout=3)
                log.extend(out.decode().splitlines())
                print(errors.decode(), end='')
                assert proc.returncode == 0 and not socket_path.exists() and not hook.exists()
        finally:
            if proc.poll() is None:
                proc.kill()


@contextmanager
def host():
    with subprocess.Popen([host_binary], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            assert select.select([proc.stdout], [], [], 3)[0], 'native host did not respond'
            length, = header.unpack(proc.stdout.read(header.size))
            assert json.loads(proc.stdout.read(length)) == {'status': 'ready'}
            yield proc
        finally:
            if not proc.stdin.closed:
                proc.stdin.close()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                raise


def intervals():
    with closing(sqlite3.connect(root / 'padt/padt.db')) as db:
        db.row_factory = sqlite3.Row
        rows = [dict(row) for row in db.execute('SELECT * FROM intervals ORDER BY rowid')]
    journals = (root / '.local/share/padt/logs').glob('*.jsonl')
    assert rows == [json.loads(record) for path in sorted(journals) for record in path.read_text().splitlines()]
    assert all(row['kind'] == 'activity' for row in rows)
    return rows


def exercise():
    alpha = window(21, 'Alpha - Chromium', focused=True)
    beta = window(22, 'Beta - Chromium')
    editor = window(23, 'Same - Chromium', pid=os.getppid(), app='editor')
    other = window(24, 'Other profile - Google Chrome for Testing')
    a = 'https://example.test/α'
    b = 'https://example.test/b'
    c = 'https://example.test/c'
    d = 'https://example.test/d'
    e = 'https://example.test/e'
    first = tab(1, 6, a, 'Alpha')
    second = tab(2, 6, b, 'Beta')
    profile = tab(1, 6, d, 'Other profile')  # Both IDs overlap another live connection.

    # The browser can start before PADT. A refused launch must exit promptly,
    # and the next launch must work even with a stale daemon socket on disk.
    with socket.socket(socket.AF_UNIX) as stale:
        stale.bind(str(socket_path))
    assert subprocess.run([host_binary], env=env, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, timeout=3).returncode == 1
    with daemon(alpha, beta, editor, other) as (proc, stream), host() as primary, host() as secondary:
        initial = frame(snapshot(1, first, second, padding='x' * 48000))
        primary.stdin.write(initial[:2])
        primary.stdin.flush()
        quiet(proc)
        primary.stdin.write(initial[2:100])
        primary.stdin.flush()
        quiet(proc)
        primary.stdin.write(initial[100:])
        primary.stdin.flush()
        activity(proc, 21)
        send(secondary, snapshot(None, profile))
        send(primary, tab(1, 6, a, 'Renamed'), tab(2, 6, c, 'Beta'))
        niri(stream, {'WindowOpenedOrChanged': {'window': dict(alpha, title='Renamed - Chromium')}})
        expect(proc, '[desktop] workspace=occupied window=21')
        quiet(proc)

        # Same URL on a different tab, then a different URL on a different tab,
        # then navigation in that active tab. Don't collapse batched frames.
        send(primary, tab(1, 7, a, 'Renamed'), tab(1, 8, b, 'Same'), tab(1, 8, c, 'Same'))
        for _ in range(3):
            activity(proc, 21)
        desktop_focus(stream, 23)
        activity(proc, 21)
        send(primary, tab(1, 8, e, 'Same'))
        quiet(proc)  # Browser focus hasn't caught up: the editor is authoritative.

        # WM-first A -> B. The last A context must not attach to B, even within
        # the same process. Background updates to B become visible only now.
        desktop_focus(stream, 22)
        activity(proc, 23)
        send(primary, browser_focus(2))
        activity(proc, 22)
        # Browser-first B -> A. The established pairing survives a title change.
        send(primary, browser_focus(1))
        activity(proc, 22)
        desktop_focus(stream, 21)
        activity(proc, 22)
        desktop_focus(stream, 24)
        activity(proc, 21)
        send(secondary, browser_focus(1))
        activity(proc, 24)

        # Browser-side disconnect clears enrichment without affecting desktop focus.
        secondary.stdin.close()
        assert secondary.wait(timeout=3) == 0
        activity(proc, 24)
        with host() as recovered:
            send(recovered, snapshot(1, profile))
            activity(proc, 24)
            quiet(proc)
            # Lose PADT with a partial native input frame, and no new browser events.
            recovered.stdin.write(header.pack(50)[:2])
            recovered.stdin.flush()
            proc.send_signal(signal.SIGTERM)
            assert proc.wait(timeout=3) == 0 and recovered.wait(timeout=3) == 0
            assert primary.wait(timeout=3) == 0

    rows = intervals()
    assert [(row['app'], row['url']) for row in rows] == [
        ('chromium', None), ('chromium', a), ('chromium', a), ('chromium', b), ('chromium', c),
        ('editor', None), ('chromium', None), ('chromium', c), ('chromium', None),
        ('chromium', e), ('chromium', None), ('chromium', d), ('chromium', None), ('chromium', d)]
    assert rows[1]['title'] == 'Renamed - Chromium'
    assert all(before['end_time'] == after['start_time'] for before, after in zip(rows, rows[1:]))

    # Reconnect to a restarted daemon without a tab or focus event. At startup
    # duplicate captions are ambiguous and cannot learn a pairing.
    duplicate = tab(3, 10, e, 'Alpha')
    with daemon(alpha, beta) as (proc, stream), host() as primary:
        send(primary, snapshot(1, first, duplicate))
        quiet(proc)
        send(primary, snapshot(1, first))
        activity(proc, 21)
        # An independently focused profile with the same caption is not a
        # reason to use the old URL while their focus notifications disagree.
        with host() as competing:
            send(competing, snapshot(3, duplicate))
            activity(proc, 21)
        activity(proc, 21)
        send(primary, {'type': 'tab', 'window_id': 1, 'tab_id': -1})
        activity(proc, 21)
        assert primary.wait(timeout=3) == 0
    assert [row['url'] for row in intervals()[len(rows):]] == [None, a, None, a, None]


if hook.exists():
    print('Skipping: tmux hook socket already in use')
    sys.exit(77)
with tempfile.TemporaryDirectory() as home:
    root = Path(home)
    socket_path = root / 'padt-browser.sock'
    env = dict(os.environ, HOME=home, XDG_DATA_HOME=home, XDG_CONFIG_HOME=home,
               XDG_RUNTIME_DIR=home, NIRI_SOCKET=str(root / 'niri.sock'))
    env.pop('HYPRLAND_INSTANCE_SIGNATURE', None)
    with listener(env['NIRI_SOCKET']) as compositor:
        exercise()
