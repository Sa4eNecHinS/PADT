const firstRetry = 250;
let retryDelay = firstRetry;
let retryTimer;
let connection;

function tabContext(windowId, tab, tabId = tab?.id) {
    return {
        window_id: windowId,
        tab_id: tabId ?? null,
        url: tab?.url ?? null,
        title: tab?.title ?? null
    };
}

async function snapshot() {
    const windows = await chrome.windows.getAll({ populate: true, windowTypes: ["normal", "popup"] });
    return {
        type: "snapshot",
        focused_window_id: windows.find((window) => window.focused)?.id ?? null,
        windows: windows.map((window) => tabContext(window.id, window.tabs?.find((tab) => tab.active)))
    };
}

function enqueue(makeMessage) {
    const current = connection;
    if (!current?.ready) {
        return;
    }
    // Take the observations at event time, but send in event order, even if a
    // later WebExtensions query finishes first. Never send on a replacement port.
    const message = Promise.resolve(makeMessage()).catch(() => null);
    current.queue = current.queue.then(async () => {
        const value = await message;
        if (current !== connection) {
            return;
        }
        if (!value) {
            reconnect(current);
        } else {
            current.port.postMessage(value);
        }
    }).catch(() => reconnect(current));
}

function reconnect(current) {
    if (current !== connection) {
        return;
    }
    connection = undefined;
    current.port.disconnect();
    retryTimer = setTimeout(() => {
        retryTimer = undefined;
        connect();
    }, retryDelay);
    retryDelay = Math.min(5000, retryDelay * 2);
}

function connect() {
    if (connection || retryTimer !== undefined) {
        return;
    }
    const port = chrome.runtime.connectNative("com.padt.browser");
    const current = { port, ready: false, queue: Promise.resolve() };
    connection = current;
    port.onMessage.addListener((message) => {
        if (current === connection && !current.ready && message.status === "ready") {
            current.ready = true;
            retryDelay = firstRetry;
            enqueue(snapshot);
        }
    });
    port.onDisconnect.addListener(() => {
        void chrome.runtime.lastError; // Expected while PADT is not running.
        reconnect(current);
    });
}

chrome.tabs.onActivated.addListener(({ windowId, tabId }) => {
    enqueue(async () => {
        const tab = await chrome.tabs.get(tabId).catch(() => null);
        return { type: "tab", ...tabContext(windowId, tab, tabId) };
    });
});

chrome.tabs.onUpdated.addListener((tabId, changeInfo, tab) => {
    if (tab.active && (changeInfo.url !== undefined || changeInfo.title !== undefined)) {
        enqueue(() => ({ type: "tab", ...tabContext(tab.windowId, tab, tabId) }));
    }
});

chrome.windows.onFocusChanged.addListener((windowId) => {
    enqueue(() => ({ type: "focus", window_id: windowId === chrome.windows.WINDOW_ID_NONE ? null : windowId }));
}, { windowTypes: ["normal", "popup"] });

// Structural changes can invalidate a previously selected tab or remove a pairing.
for (const event of [chrome.windows.onCreated, chrome.windows.onRemoved,
    chrome.tabs.onAttached, chrome.tabs.onDetached, chrome.tabs.onReplaced]) {
    event.addListener(() => enqueue(snapshot));
}

// Wake the worker on browser startup even if no tab event is delivered.
chrome.runtime.onStartup.addListener(connect);
connect();
