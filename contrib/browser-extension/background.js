async function printContext(tab) {
    const window = await chrome.windows.get(tab.windowId);

    console.log(JSON.stringify({
        window_id: tab.windowId,
        tab_id: tab.id,
        url: tab.url ?? null,
        focused: window.focused
    }));
}

chrome.tabs.onActivated.addListener((info) => {
    chrome.tabs.get(info.tabId)
        .then(printContext)
        .catch(console.warn);
});

chrome.tabs.onUpdated.addListener((tabId, changeInfo, tab) => {
    if (tab.active && changeInfo.url !== undefined) {
        printContext(tab).catch(console.warn);
    }
});

chrome.windows.onFocusChanged.addListener((windowId) => {
    console.log("[window focus changed]", windowId);
});
