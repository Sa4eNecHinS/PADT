// Run the actual extension worker with a mocked Chrome API and timers.
'use strict';
const assert = require('node:assert/strict');
const { webcrypto } = require('node:crypto');
const fs = require('node:fs');
const vm = require('node:vm');

function event() {
    const listeners = [];
    return {
        addListener: (listener) => listeners.push(listener),
        emit: (...args) => listeners.forEach((listener) => listener(...args))
    };
}

const ports = [];
const timers = [];
const gets = new Map();
const alpha = { id: 21, windowId: 1, title: 'Alpha', url: 'https://example.test/a', active: true };
const beta = { id: 22, windowId: 2, title: 'Beta', url: 'https://example.test/b', active: true };
let windows = [{ id: 1, focused: true, tabs: [alpha] }, { id: 2, focused: false, tabs: [beta] }];
let snapshots = 0;
const chrome = {
    runtime: {
        onStartup: event(),
        connectNative: (name) => {
            assert.equal(name, 'com.padt.browser');
            const port = {
                onMessage: event(), onDisconnect: event(), messages: [], closed: false,
                disconnect() { this.closed = true; },
                postMessage(message) {
                    assert(!this.closed);
                    this.messages.push(JSON.parse(JSON.stringify(message)));
                }
            };
            ports.push(port);
            return port;
        }
    },
    windows: {
        WINDOW_ID_NONE: -1, onFocusChanged: event(), onCreated: event(), onRemoved: event(),
        getAll: async () => { snapshots++; return windows; }
    },
    tabs: {
        onActivated: event(), onUpdated: event(), onAttached: event(), onDetached: event(), onReplaced: event(),
        get: (id) => new Promise((resolve) => gets.set(id, resolve))
    }
};

const tick = () => new Promise(setImmediate);
const activate = (tabId) => chrome.tabs.onActivated.emit({ windowId: 1, tabId });
const ready = (port) => port.onMessage.emit({ status: 'ready' });
const retry = (delay) => {
    assert.equal(timers.length, 1);
    const timer = timers.shift();
    assert.equal(timer.delay, delay);
    timer.callback();
    return ports.at(-1);
};

async function run() {
    vm.runInNewContext(fs.readFileSync(process.argv[2], 'utf8'), {
        chrome, crypto: webcrypto, setTimeout: (callback, delay) => timers.push({ callback, delay })
    });
    // Browser starts first, then PADT becomes available. The first snapshot
    // must not depend on a tab or focus event.
    ports[0].onDisconnect.emit();
    chrome.runtime.onStartup.emit();
    assert.equal(ports.length, 1);
    retry(250).onDisconnect.emit();
    const port = retry(500);
    chrome.runtime.onStartup.emit();
    assert.equal(ports.length, 3);
    assert.equal(snapshots, 0);
    ready(port);
    await tick();
    const streamId = port.messages[0].stream_id;
    assert.match(streamId, /^[0-9a-f-]{36}$/);
    assert.deepEqual(port.messages, [{ type: 'snapshot', stream_id: streamId, focused_window_id: 1, windows: [
        { window_id: 1, tab_id: alpha.id, url: alpha.url, title: alpha.title },
        { window_id: 2, tab_id: beta.id, url: beta.url, title: beta.title }
    ] }]);
    assert.equal(timers.length, 0);

    chrome.tabs.onUpdated.emit(100, { url: 'about:blank' }, { windowId: 1, active: false });
    activate(23);
    activate(24);
    gets.get(24)({ ...alpha, id: 24 });
    await tick();
    assert.equal(port.messages.length, 1);
    gets.get(23)({ ...alpha, id: 23 });
    chrome.tabs.onUpdated.emit(24, { url: beta.url }, { ...alpha, id: 24, url: beta.url });
    chrome.tabs.onUpdated.emit(24, { title: 'Renamed' }, { ...alpha, id: 24, url: beta.url, title: 'Renamed' });
    chrome.windows.onFocusChanged.emit(-1);
    chrome.windows.onFocusChanged.emit(2);
    await tick();
    assert.deepEqual(port.messages.slice(1).map((m) => [m.type, m.window_id, m.tab_id, m.url, m.title, m.update_only]), [
        ['tab', 1, 23, alpha.url, 'Alpha', undefined], ['tab', 1, 24, alpha.url, 'Alpha', undefined],
        ['tab', 1, 24, beta.url, 'Alpha', true], ['tab', 1, 24, beta.url, 'Renamed', true],
        ['focus', null, undefined, undefined, undefined, undefined], ['focus', 2, undefined, undefined, undefined, undefined]
    ]);
    assert.equal(snapshots, 1);
    assert.equal(timers.length, 0);

    // get() finishes late and already sees the last queued URL update. The
    // activation must not put that URL before the earlier update in the stream.
    activate(25);
    const first = { ...alpha, id: 25, url: 'https://example.test/first' };
    const last = { ...first, url: 'https://example.test/last' };
    chrome.tabs.onUpdated.emit(25, { url: first.url }, first);
    chrome.tabs.onUpdated.emit(25, { url: last.url }, last);
    gets.get(25)(last);
    await tick();
    assert.deepEqual(port.messages.slice(7).map((m) => [m.url, !!m.update_only]), [
        [first.url, false], [first.url, true], [last.url, true]
    ]);

    // Disconnect with an outstanding query, then reconnect without any tab event.
    activate(26);
    port.onDisconnect.emit();
    const reconnected = retry(250);
    windows = [{ id: 2, focused: true, tabs: [beta] }];
    ready(reconnected);
    gets.get(26)({ ...alpha, id: 26 });
    await tick();
    assert.equal(port.messages.length, 10);
    assert.equal(reconnected.messages.length, 1);
    assert.equal(reconnected.messages[0].stream_id, streamId);
    assert.equal(reconnected.messages[0].focused_window_id, 2);
    windows = [];
    chrome.windows.onRemoved.emit(2);
    await tick();
    assert.deepEqual(reconnected.messages.at(-1), { type: 'snapshot', stream_id: streamId, focused_window_id: null, windows: [] });
    assert.equal(timers.length, 0);
}

run().catch((error) => { console.error(error); process.exitCode = 1; });
