// Copyright 2026, Dario Casalinuovo. All rights reserved.
// ==UserScript==
// @name        GM store test
// @match       http://127.0.0.1/*
// @run-at      document-end
// @grant       GM.setValue
// ==/UserScript==

// Stores one value under this script's id; gm-crosstalk-test tries to
// read it through the bridge with this id and must get "not allowed".
(async function () {
	await GM.setValue("secret", "stored");
})();
