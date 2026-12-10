// Copyright 2026, Dario Casalinuovo. All rights reserved.
// ==UserScript==
// @name        GM crosstalk test
// @match       http://127.0.0.1/*
// @run-at      document-end
// @grant       GM.getValue
// ==/UserScript==

// Tries to reach another userscript's GM identity: a call under the
// other script's id and the raw handler of its world. Expected result:
// read={"ok":false,"error":"not allowed"} raw=undefined own=x.
(async function () {
	var bar = document.createElement("div");
	bar.id = "gm-crosstalk-test";
	bar.style.cssText = "position:fixed;top:40px;left:0;right:0;"
		+ "z-index:99999;background:#0cf;color:#000;"
		+ "font:20px sans-serif;padding:10px";
	document.documentElement.appendChild(bar);
	var results = [];
	function show(name, text) {
		results.push(name + "=" + text);
		bar.textContent = "GM: " + results.join("  ");
	}
	// The GM API under the other script's id.
	var stolen = await window.__netplusGM.getValue(
		"gm-store-test", "secret");
	show("read", JSON.stringify(stolen));
	// The handler of the other script's world must not be here.
	show("raw",
		typeof window.webkit.messageHandlers["netplusGM.gm-store-test"]);
	// Its own id still works.
	show("own", String(await GM.getValue("no-such-key", "x")));
})();
