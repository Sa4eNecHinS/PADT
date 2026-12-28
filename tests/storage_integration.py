"""Exercise persistence, recovery and notifications through the real daemon."""

import json
import os
import signal
import sqlite3
import subprocess
import tempfile
import time
import uuid
from contextlib import closing
from datetime import datetime
from pathlib import Path

import idle_integration as ipc
from idle_integration import daemon, expect, occupied


def rows(database):
    assert database.is_file()
    with closing(sqlite3.connect(database)) as db:
        assert db.execute('PRAGMA journal_mode').fetchone() == ('wal',)
        db.row_factory = sqlite3.Row
        return [dict(row) for row in db.execute('SELECT * FROM intervals ORDER BY rowid')]


def records(logs):
    return [json.loads(line) for path in sorted(logs.glob('*.jsonl'))
            for line in path.read_text().splitlines()]


def exercise():
    root = Path(ipc.env['HOME'])
    database = root / 'padt/padt.db'
    logs = root / '.local/share/padt/logs'
    alerts = root / 'alerts'
    alerts.touch()

    def notifications():
        return alerts.read_text().splitlines()

    # The build directory, unlike /tmp on some systems, permits execution.
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as tools:
        ipc.env['PATH'] = tools + os.pathsep + ipc.env['PATH']
        notify = Path(tools) / 'notify-send'
        notify.write_text('#!/bin/sh\nprintf "%s\\n" "$*" >> "$HOME/alerts"\n')
        notify.chmod(0o700)
        tmux = Path(tools) / 'tmux'
        tmux.write_text('#!/bin/sh\nprintf "%s\\ttty\\tfocused\\twork\\t%%1\\tnvim\\t/tmp/a b\\n" "$PPID"\n')
        tmux.chmod(0o700)
        default_window = ipc.window
        ipc.window = json.dumps({'address': '0x1', 'pid': os.getpid(), 'class': 'ghostty',
                                 'title': 'a "quoted" title — file'}).encode()
        with daemon(None, 300) as (proc, change):
            expect(proc, '[tmux] session="work"')
        ipc.window = default_window
        first, = rows(database)
        assert records(logs) == [first]
        assert uuid.UUID(first['event_id']).version == 4
        assert first == dict(event_id=first['event_id'], kind='activity', app='ghostty', sub_app='nvim',
                             title='a "quoted" title — file', cwd='/tmp/a b', url=None,
                             tmux_session='work', tmux_pane='%1', start_time=first['start_time'],
                             end_time=first['end_time'])
        assert 0 < first['start_time'] <= first['end_time'] <= time.time_ns() // 1_000_000
        assert not notifications()

        # A busy writer prevents SQLite commits, but both journal appends must survive SIGKILL.
        with closing(sqlite3.connect(database)) as db:
            with daemon(None, 300, stop=signal.SIGKILL, expected=-signal.SIGKILL) as (proc, change):
                db.execute('BEGIN IMMEDIATE')
                for _ in range(2):
                    change('closewindow>>a', occupied)
                    expect(proc, '[activity]')
                    change('activewindowv2>>a', None)
                assert rows(database) == [first]
                pending = records(logs)
                assert len(pending) == 3 and len({row['event_id'] for row in pending}) == 3
                assert len(notifications()) == 1 and 'PADT: Warning SQLite' in notifications()[0]
        # Recover an older day's valid unterminated record and skip broken records.
        old = dict(first, event_id=str(uuid.uuid4()), url='https://example.org/')
        previous = logs / '2000-01-01.jsonl'
        previous.write_text('{}\n' + json.dumps(first) + '\n' + json.dumps(old))
        today = logs / datetime.now().strftime('%Y-%m-%d.jsonl')
        with today.open('a') as journal:
            journal.write('{"event_id":"torn')
        with daemon(None, 300):
            restored = rows(database)
            assert len(restored) == 4 and all(event in restored for event in pending + [old])
        assert today.read_text().splitlines()[-2] == '{"event_id":"torn'
        last = json.loads(today.read_text().splitlines()[-1])
        assert rows(database) == restored + [last]
        with daemon(occupied, 300):
            assert rows(database) == restored + [last]
        assert len(notifications()) == 1

        # A write lock released while PADT is quiet must trigger a timed replay.
        with daemon(None, 300) as (proc, change), closing(sqlite3.connect(database)) as db:
            db.execute('BEGIN IMMEDIATE')
            change('closewindow>>a', occupied)
            expect(proc, '[activity]')
            lost = json.loads(today.read_text().splitlines()[-1])
            assert lost not in rows(database)
            db.rollback()
            deadline = time.monotonic() + 5
            while lost not in rows(database):
                assert time.monotonic() < deadline, 'SQLite did not recover without another event'
                time.sleep(0.05)
            assert len(notifications()) == 2
            change('activewindowv2>>a', None)
        assert len(rows(database)) == 7

        # Journal path obstructed: retain SQLite-only records, then recover the journal.
        backup = logs.rename(logs.with_name('saved'))
        logs.touch()
        with daemon(None, 300) as (proc, change):
            change('closewindow>>a', occupied)
            expect(proc, '[activity]')
            assert len(rows(database)) == 8
            assert len(notifications()) == 3 and 'Warning Journal' in notifications()[-1]
            logs.unlink()
            backup.rename(logs)
            change('activewindowv2>>a', None)
        assert len(rows(database)) == 9
        assert json.loads(today.read_text().splitlines()[-1]) == rows(database)[-1]
        assert len(notifications()) == 3

        # Losing the remaining backend on shutdown must unwind the tmux listener.
        logs.rename(backup)
        logs.touch()
        with closing(sqlite3.connect(database)) as db:
            with daemon(None, 300, expected=1):
                db.execute('BEGIN IMMEDIATE')
        assert 'Warning Journal' in notifications()[-2] and 'PADT: SOS' in notifications()[-1]
        assert '-u critical' in notifications()[-1]

        # No usable backend at startup: fail before attempting compositor IPC.
        database.rename(database.with_suffix('.saved'))
        database.mkdir()
        count = len(notifications())
        failed = subprocess.run([ipc.binary], env=ipc.env, capture_output=True, timeout=3)
        assert failed.returncode == 1 and b'[storage] critical' in failed.stderr
        assert len(notifications()) == count + 1 and 'PADT: SOS' in notifications()[-1]

        # SQLite unavailable at startup, then restored at the next completion.
        logs.unlink()
        backup.rename(logs)
        with daemon(None, 300):
            database.rmdir()
            database.with_suffix('.saved').rename(database)
        assert len(rows(database)) == 10 and 'Warning SQLite' in notifications()[-1]

        # No XDG override: a new database is rebuilt from the same journals.
        del ipc.env['XDG_DATA_HOME']
        with daemon(occupied, 300):
            fallback = rows(root / '.local/share/padt/padt.db')
        assert len(fallback) == 9 and all(row in rows(database) for row in fallback)

        # A detached database must not silently absorb new writes. A failing
        # notification helper must not affect journal durability or recovery.
        notify.write_text('#!/bin/sh\nexit 1\n')
        ipc.env['XDG_DATA_HOME'] = str(root)
        with daemon(None, 300) as (proc, change):
            moved = database.parent.rename(root / 'moved')
            database.parent.touch()
            change('closewindow>>a', occupied)
            expect(proc, '[activity]')
            journal_only = json.loads(today.read_text().splitlines()[-1])
            database.parent.unlink()
            moved.rename(database.parent)
            assert journal_only not in rows(database)
            # Terminate before the retry deadline, with no current activity.
        assert journal_only in rows(database)


ipc.run(exercise)
