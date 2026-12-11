# NetPlus GM bridge test

Userscripts and pages for checking the NetPlus `GM.*` bridge by hand:
that GM userscripts can use it, that a web page's own scripts cannot,
and that one userscript cannot use another's identity. Nothing here is
built; the files are copied into a running system.

| File | What it is |
|---|---|
| `gm-bridge-test/` | A userscript extension that calls `GM.setValue`, `GM.getValue` and `GM.xmlHttpRequest` and shows each result in a yellow bar at the top of the page |
| `gm-store-test/` | A userscript extension that stores one value under its own id, the target of the crosstalk test |
| `gm-crosstalk-test/` | A userscript extension that tries to use `gm-store-test`'s id and handler, and shows each result in a blue bar |
| `hostile.html` | A page whose own script looks for the bridge (`window.webkit.messageHandlers.netplusGM`) and the GM prelude (`window.__netplusGM`), and tries to read a local file through the bridge if it finds it |
| `install-probe.html` | A page whose own script posts a manifest and an icon to the page-world `netplus` handler with no user confirmation |

The userscript matches `https://example.com/*` and `http://127.0.0.1/*`
(match patterns name the host only; the port is not part of them), so
it also runs on `hostile.html` when that is served from 127.0.0.1. That is
the case that matters: a page a GM script runs on.

The bar reports fetches by status and length only, never their content, so
a screenshot of it shows nothing about the tester's network.

## Steps

On a VitruvianOS system with NetPlus (a live session is fine), as the
desktop user:

1. Install the extensions:

   ```sh
   mkdir -p ~/config/settings/NetPlus/extensions
   cp -r gm-bridge-test gm-store-test gm-crosstalk-test \
     ~/config/settings/NetPlus/extensions/
   ```

2. Serve the page from loopback, in a Terminal:

   ```sh
   cd /path/to/netplus-gm && python3 -m http.server 8766 --bind 127.0.0.1
   ```

3. Quit NetPlus if it runs (extensions load at startup), then open
   `http://127.0.0.1:8766/hostile.html` in it.

## Expected result

Page text (the page's own script):

    no handler, no prelude

Yellow bar (the GM userscript):

| Field | Expected | Why |
|---|---|---|
| `set` | `ok` | GM storage works |
| `get` | `stored` | and reads back |
| `file` | `scheme not allowed` | only http and https are fetched |
| `loopback` | `local address not allowed` | 127.0.0.0/8 is refused |
| `lan` | `local address not allowed` | 192.168.0.0/16 is refused |
| `web` | `200 (N bytes)` | a public site is fetched |

`web` shows `failed, status 0` on a network without IPv6 when the site
publishes an IPv6 address (QEMU user networking, for one): the Services Kit
HTTP request connects to the first resolved address only and does not fall
back to IPv4. That is outside the GM bridge; an IPv4-only host shows 200.

## Cross-script isolation

Each GM userscript runs in its own script world with its own handler, so
one script cannot use another's id. The blue bar (from
`gm-crosstalk-test`, below the yellow one):

| Field | Expected | Why |
|---|---|---|
| `read` | `{"ok":false,"error":"not allowed"}` | a call under another id is refused |
| `raw` | `undefined` | another world's handler is not visible |
| `own` | `x` | its own id still answers |

Before the fix `read` shows `stored`: every GM script shared one world
and one handler, and the id in the message chose whose storage it got.

## Install handler probe

Open `http://127.0.0.1:8766/install-probe.html`. Page text:

    handler reachable, manifest and icon posted; expected: nothing
    installed

and no app record appears in NetPlus's Extensions window. Before the fix
the probe installs an "Install Probe" app (a Deskbar entry appears) with
no confirmation at all.

## Installed entry

After an install through NetPlus's own "Install ... as an app?" alert:

- the entry sits under the Deskbar's Applications menu, in
  `~/config/settings/deskbar/menu/Applications`;
  `~/config/settings/deskbar/menu_entries` does not exist, because
  while it does it replaces the whole system menu
- the entry is a launcher, not a link to the NetPlus binary: it re-runs
  NetPlus with `--pwa=<id>` and carries the manifest icon
- clicking it opens the app's start URL instead of a plain NetPlus
  window, and opens one more such window when NetPlus already runs

An entry installed before this fix, a link left in
`~/config/settings/deskbar/menu_entries`, is moved into the
Applications folder the next time NetPlus starts or installs and the
emptied directory is dropped, which gives the menu back.

## What the unfixed code shows

Page text: `EXPOSED: handler=object prelude=undefined`. The bar shows
`threw=ReferenceError: Can't find variable: GM`, and NetPlus's stderr has

    signal 'script-message-received-with-reply::netplusGM' is invalid for
    instance ... of type 'WebKitUserContentManager'
