"""Exercise the real daemon against one Niri EventStream UNIX socket."""

import json
import os
import select
import signal
import socket
import sqlite3
import subprocess
import sys
import tempfile
from contextlib import closing, contextmanager
from pathlib import Path

from idle_integration import binary, expect, hook, intervals, listener, log


def line(event):
    return json.dumps(event).encode() + b'\n'


def send(stream, *events):
    stream.sendall(b''.join(map(line, events)))


def workspaces(focused, selected=None):
    return {'WorkspacesChanged': {'workspaces': [
        dict(id=i, idx=idx, is_focused=i == focused, is_active=i in (focused, 88),
             output='DP-2' if i == 88 else 'DP-1', active_window_id=selected if i == 11 else None)
        for idx, i in enumerate((11, 42, 55, 88), 1)]}}


def focus(window_id):
    return {'WindowFocusChanged': {'id': window_id}}


def activate(workspace_id):
    return {'WorkspaceActivated': {'id': workspace_id, 'focused': True}}


@contextmanager
def daemon(expected=0):
    log.clear()
    with subprocess.Popen([binary, '--idle-threshold', '1'], env=env,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0) as proc:
        try:
            with server.accept()[0] as stream:
                stream.settimeout(3)
                with stream.makefile('rb') as request:
                    assert request.readline() == b'"EventStream"\n'
                expect(proc, '[tmux] listening')
                yield proc, stream
                if expected == 0:
                    proc.send_signal(signal.SIGTERM)
                tail, errors = proc.communicate(timeout=3)
                log.extend(tail.decode().splitlines())
                print(errors.decode(), end='')
                assert proc.returncode == expected and not hook.exists()
                assert not select.select([server], [], [], 0)[0], 'unexpected second Niri connection'
        finally:
            if proc.poll() is None:
                proc.terminate()


def exercise():
    terminal = dict(id=29, workspace_id=11, is_focused=True, app_id='ghostty',
                    title='shell', pid=os.getpid())
    editor = dict(id=30, workspace_id=11, is_focused=False, app_id='editor', title='file', pid=None)
    with daemon() as (proc, stream):
        # Fragment both the reply and a snapshot larger than the receive buffer.
        stream.sendall(b'{"O')
        stream.sendall(b'k":"Handled"}\n' + line(workspaces(11, 29)))
        expect(proc, '[desktop] workspace=unknown')
        snapshot = line({'WindowsChanged': {'windows': [terminal, dict(editor, title='x' * 8192)]}})
        stream.sendall(snapshot[:-1])
        assert not select.select([proc.stdout], [], [], 0.1)[0]
        stream.sendall(b'\n')
        expect(proc, '[desktop] workspace=occupied window=29')
        assert 'window=29 ' in expect(proc, '[tmux] session="work"')
        with socket.socket(socket.AF_UNIX) as client:
            client.connect(str(hook))
            client.sendall(b'tmux-focus\n')
        expect(proc, '[tmux] tmux-changed (focus)')
        send(stream, {'WindowOpenedOrChanged': {'window': editor}},
             {'WindowOpenedOrChanged': {'window': dict(terminal, title='updated')}},
             {'WindowFocusTimestampChanged': {'id': 30, 'focus_timestamp': None}},
             {'WorkspaceActiveWindowChanged': {'workspace_id': 11, 'active_window_id': 30}})
        expect(proc, '[desktop] workspace=occupied window=29')
        # Three real keyboard focus transitions in one write must survive batching.
        send(stream, focus(30), focus(29), focus(30))
        for window_id in (29, 30, 29):
            assert f'window={window_id} ' in expect(proc, '[activity]')
        send(stream, focus(None))
        expect(proc, '[desktop] workspace=occupied window=none')
        expect(proc, '[activity]')
        assert not any('[idle] pending' in entry for entry in log)
        send(stream, activate(42))
        start = expect(proc, '[idle] pending').split('at=')[1]
        send(stream, activate(55), {'WorkspaceActivated': {'id': 88, 'focused': False}})
        expect(proc, '[idle] confirmed')
        send(stream, activate(11), focus(30))
        expect(proc, '[idle] start=')
        expect(proc, '[desktop] workspace=occupied window=30')
    history = intervals()
    assert [entry[0] for entry in history] == ['activity'] * 4 + ['idle', 'activity']
    assert history[4][1] == start and int(history[4][3]) >= 1000
    assert sum(entry.startswith('[idle] pending') for entry in log) == 1
    with closing(sqlite3.connect(root / 'padt/padt.db')) as db:
        db.row_factory = sqlite3.Row
        rows = [dict(row) for row in db.execute('SELECT * FROM intervals ORDER BY rowid')]
    assert [row['app'] for row in rows] == ['ghostty', 'editor', 'ghostty', 'editor', None, 'editor']
    assert rows[0]['title'] == 'updated' and rows[0]['tmux_session'] == 'work'
    assert rows[0]['tmux_pane'] == '%3' and rows[0]['cwd'] == '/src' and rows[0]['sub_app'] == 'vim'
    assert rows[1]['tmux_session'] is None and rows[1]['title'] == 'file'
    journals = (root / '.local/share/padt/logs').glob('*.jsonl')
    assert rows == [json.loads(record) for path in sorted(journals) for record in path.read_text().splitlines()]

    # Reverse snapshot order. No idle until the focused workspace is known.
    with daemon() as (proc, stream):
        send(stream, {'Ok': 'Handled'}, {'WindowClosed': {'id': 30}}, {'WindowsChanged': {'windows': []}})
        expect(proc, '[desktop] workspace=unknown')
        send(stream, {'OverviewOpenedOrClosed': {'is_open': True}}, workspaces(42))
        assert not select.select([proc.stdout], [], [], 0.1)[0]
        send(stream, {'OverviewOpenedOrClosed': {'is_open': False}})
        expect(proc, '[idle] pending')
        send(stream, {'WorkspaceActiveWindowChanged': {'workspace_id': 42, 'active_window_id': 30}})
        expect(proc, '[idle] unclassified')
        send(stream, {'WindowOpenedOrChanged': {'window': dict(editor, workspace_id=42)}})
        expect(proc, '[desktop] workspace=occupied window=none')
        send(stream, {'WindowClosed': {'id': 30}})
        expect(proc, '[idle] confirmed')
    assert [entry[0] for entry in intervals()] == ['idle']

    with daemon(expected=1) as (proc, stream):
        send(stream, {'Err': 'subscription denied'})
    assert not intervals()
    with daemon(expected=1) as (proc, stream):
        send(stream, {'Ok': 'Handled'}, workspaces(11), {'WindowsChanged': {'windows': [dict(editor, is_focused=True)]}})
        expect(proc, '[desktop] workspace=occupied window=30')
        stream.shutdown(socket.SHUT_WR)
    assert [entry[0] for entry in intervals()] == ['activity']


if hook.exists():
    print('Skipping: tmux hook socket already in use')
    sys.exit(77)

with tempfile.TemporaryDirectory() as home, tempfile.TemporaryDirectory(dir=Path.cwd()) as tools:
    root = Path(home)
    tmux = Path(tools) / 'tmux'
    tmux.write_text('#!/bin/sh\nprintf "%s\\ttty\\tfocused\\twork\\t%%3\\tvim\\t/src\\n" "$PPID"\n')
    tmux.chmod(0o700)
    env = dict(os.environ, HOME=home, XDG_DATA_HOME=home, XDG_CONFIG_HOME=home,
               NIRI_SOCKET=str(root / 'niri.sock'), PATH=tools + os.pathsep + os.environ['PATH'])
    env.pop('HYPRLAND_INSTANCE_SIGNATURE', None)
    env.pop('XDG_RUNTIME_DIR', None)
    with listener(env['NIRI_SOCKET']) as server:
        exercise()
