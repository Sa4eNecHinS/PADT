"""Run the real event loop against temporary Hyprland IPC sockets."""

import json
import os
import re
import select
import signal
import socket
import sqlite3
import subprocess
import sys
import tempfile
from contextlib import closing, contextmanager
from pathlib import Path


binary = sys.argv[1]
hook = Path(f"/tmp/padt-tmux-{os.getuid()}.sock")
window = b'{"address":"0xa","class":"editor","title":"file","pid":1}'
empty = b'{"windows":0}'
occupied = b'{"windows":1}'


def listener(path):
    sock = socket.socket(socket.AF_UNIX)
    sock.bind(str(path))
    sock.listen()
    sock.settimeout(3)
    return sock


def reply(command, response):
    with requests.accept()[0] as conn:
        conn.settimeout(3)
        with conn.makefile('rb') as stream:
            assert stream.read() == command
        conn.sendall(response)


def snapshot(workspace):
    if workspace is None:
        reply(b'j/activewindow', window)
    else:
        reply(b'j/activewindow', b'{}')
        reply(b'j/activeworkspace', workspace)


def expect(proc, prefix):
    while True:
        assert select.select([proc.stdout], [], [], 3)[0], f'timed out awaiting {prefix}'
        line = proc.stdout.readline().decode().strip()
        assert line, f'process exited awaiting {prefix}'
        print(line)
        log.append(line)
        if line.startswith(prefix):
            return line


@contextmanager
def daemon(workspace, threshold, *args, stop=signal.SIGTERM, expected=0):
    log.clear()
    with subprocess.Popen([binary, *args], env=env, stdout=subprocess.PIPE, bufsize=0) as proc:
        try:
            with events.accept()[0] as stream:
                snapshot(workspace)
                expect(proc, f'[idle] threshold={threshold}s')
                expect(proc, '[tmux] listening')

                def change(event, state, *, refresh=True):
                    stream.sendall(event.encode() + b'\n')
                    if refresh:
                        snapshot(state)
                        expect(proc, '[desktop] workspace=')

                yield proc, change
                proc.send_signal(stop)
                tail, _ = proc.communicate(timeout=3)
                print(tail.decode(), end='')
                log.extend(tail.decode().splitlines())
                assert proc.returncode == expected
                assert hook.exists() == (stop == signal.SIGKILL)
        finally:
            if proc.poll() is None:
                proc.terminate()


def intervals():
    return re.findall(r'\[(activity|idle)\] start=(.*?) end=(.*?) duration=(\d+)ms', '\n'.join(log))


def exercise():
    # No focus is not evidence of emptiness, including a failed workspace query.
    with daemon(occupied, 300) as (proc, change):
        assert '[desktop] workspace=occupied window=none' in log
        for invalid in (b'{}', b'not JSON', b'{"windows":-1}', b'{"windows":false}'):
            change('focusedmon>>DP-1,2', invalid)
            assert log[-1] == '[desktop] workspace=unknown window=none'
    assert not intervals() and not any('pending' in line for line in log)

    with daemon(None, 1, '--idle-threshold', '1') as (proc, change):
        # Hyprland's event id omits the 0x prefix. The v2 payload resolves
        # title invalidation in place without another request or interval.
        change('windowtitle>>a\nwindowtitlev2>>a,updated\nwindowtitlev2>>b,other', None, refresh=False)
        expect(proc, '[desktop] title window=0xb')
        assert not select.select([requests], [], [], 0)[0]
        change('workspacev2>>2,2', empty)
        expect(proc, '[idle] pending')
        change('workspace>>3', empty)
        with socket.socket(socket.AF_UNIX) as client:
            client.connect(str(hook))
            client.sendall(b'precmd %1\n')
        expect(proc, '[zsh] precmd')
        # The timer must fire without a compositor event or more requests.
        expect(proc, '[idle] confirmed')
        assert not select.select([requests], [], [], 0)[0]
        change('workspacev2>>4,4', empty)
        change('movewindowv2>>a,3,3', None)
        expect(proc, '[idle] start=')
    before, idle, after = intervals()
    assert [before[0], idle[0], after[0]] == ['activity', 'idle', 'activity']
    assert before[2] == idle[1] and idle[2] == after[1] and int(idle[3]) >= 1000
    assert sum(line.startswith('[idle] pending') for line in log) == 1
    database = Path(env['XDG_DATA_HOME']) / 'padt/padt.db'
    with closing(sqlite3.connect(database)) as db:
        db.row_factory = sqlite3.Row
        rows = [dict(row) for row in db.execute('SELECT * FROM intervals ORDER BY rowid')]
    assert [row['kind'] for row in rows] == ['activity', 'idle', 'activity']
    assert rows[0]['title'] == 'updated' and rows[2]['title'] == 'file'
    assert rows[0]['end_time'] == rows[1]['start_time'] and rows[1]['end_time'] == rows[2]['start_time']
    assert rows[1]['app'] is None and rows[1]['end_time'] - rows[1]['start_time'] == int(idle[3])
    logs = Path(env['HOME']) / '.local/share/padt/logs'
    assert rows == [json.loads(line) for path in sorted(logs.glob('*.jsonl'))
                    for line in path.read_text().splitlines()]

    for value in ('0', '-1', '1x', '999999999999999999999'):
        bad = subprocess.run([binary, '--idle-threshold', value], env=env, timeout=3)
        assert bad.returncode != 0

    # Replay must also restore idle intervals, not just activity.
    with closing(sqlite3.connect(database)) as db:
        db.execute("DELETE FROM intervals WHERE kind = 'idle'")
        db.commit()
    # Restart empty with the saved threshold. SIGINT completes confirmed idle.
    with daemon(empty, 1, stop=signal.SIGINT) as (proc, change):
        expect(proc, '[idle] confirmed')
    assert len(intervals()) == 1 and intervals()[0][0] == 'idle'
    with closing(sqlite3.connect(database)) as db:
        assert db.execute('SELECT kind, COUNT(*) FROM intervals GROUP BY kind ORDER BY kind').fetchall() == [
            ('activity', 2), ('idle', 2)]
        db.row_factory = sqlite3.Row
        restored = db.execute('SELECT * FROM intervals WHERE event_id = ?', (rows[1]['event_id'],)).fetchone()
        assert dict(restored) == rows[1]

    with daemon(None, 60, '--idle-threshold', '60') as (proc, change):
        change('closewindow>>a', empty)
        entry = expect(proc, '[idle] pending').split('at=')[1]
        change('openwindow>>b,1,editor,file', occupied)
        leave = expect(proc, '[idle] unclassified').split('at=')[1]
        change('activewindowv2>>a', None)
    assert [i[0] for i in intervals()] == ['activity', 'activity']
    assert intervals()[0][2] == entry and intervals()[1][1] >= leave

    with daemon(empty, 60):
        pass
    assert not intervals() and log[-1].startswith('[idle] unclassified')
    with daemon(empty, 300, '--reset-idle-threshold'):
        pass
    setting = Path(env['XDG_CONFIG_HOME']) / 'padt/idle-threshold'
    assert not setting.exists()
    with daemon(occupied, 300):
        pass
    assert not intervals()
    setting.write_text('10 trailing garbage\n')
    with daemon(occupied, 300):
        pass
    with closing(sqlite3.connect(database)) as db:
        assert db.execute('SELECT COUNT(*) FROM intervals').fetchone() == (6,)


log = []


def run(test):
    global env, events, requests
    if hook.exists():
        print('Skipping: tmux hook socket already in use')
        sys.exit(77)
    with tempfile.TemporaryDirectory() as root:
        # Preserve compositor detection precedence even in nested sessions.
        env = dict(os.environ, XDG_RUNTIME_DIR=root, HYPRLAND_INSTANCE_SIGNATURE='test', NIRI_SOCKET='unused',
                   XDG_CONFIG_HOME=root, XDG_DATA_HOME=root, HOME=root)
        directory = Path(root) / 'hypr/test'
        directory.mkdir(parents=True)
        with listener(directory / '.socket2.sock') as events, listener(directory / '.socket.sock') as requests:
            test()


if __name__ == '__main__':
    run(exercise)
