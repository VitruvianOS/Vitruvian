/*
 * Copyright 2026, VitruvianOS Project.
 * Distributed under the terms of the LGPL License.
 */
#ifndef NET_PLUS_MESSAGES_H
#define NET_PLUS_MESSAGES_H


#include <SupportDefs.h>


enum {
	MSG_NAV_BACK		= 'navb',
	MSG_NAV_FORWARD		= 'navf',
	MSG_NAV_RELOAD		= 'navr',
	MSG_NAV_STOP		= 'navs',
	MSG_NAV_HOME		= 'navh',
	MSG_OPEN_URL		= 'ourl',
	// The settings window saved: re-apply preferences to the view.
	MSG_SETTINGS_CHANGED = 'setc',
	// Open a window; "url" string, "private" bool (optional).
	MSG_OPEN_WINDOW		= 'nowi',
	// Bookmarks panel rows; "url" string.
	MSG_BOOKMARK_GO		= 'bmgo',
	MSG_BOOKMARK_ADD	= 'bmad',
	MSG_BOOKMARK_REMOVE	= 'bmrm',
	// Bookmarks changed in any window.
	MSG_BOOKMARKS_CHANGED = 'bmcg',
	MSG_SHOW_DOWNLOADS	= 'dlsr',
	MSG_SHOW_SETTINGS	= 'stsw',
	MSG_APP_MENU		= 'apmn',
	MSG_PANEL_CLOSED	= 'pclz',
	MSG_PANEL_NEW_WINDOW = 'pnwn',
	MSG_PANEL_NEW_PRIVATE = 'pnpw',
	MSG_OPEN_LOCATION	= 'oloc',
	MSG_ZOOM_IN			= 'zmin',
	MSG_ZOOM_OUT		= 'zmou',
	MSG_ZOOM_RESET		= 'zmrz',
	MSG_DOWNLOADS		= 'dlst',
	MSG_DOWNLOAD_OPEN	= 'dlop',
	MSG_SUGGEST_ACCEPTED = 'sgac',
	// Suggestion popup's "Search with" row; "engine" int32 index
	// into the UrlInput engine list.
	MSG_SUGGEST_SEARCH_WITH = 'sgsw',
	MSG_INSTALL_APP		= 'inpa',
	MSG_INSTALL_CONFIRM = 'incf',
	MSG_ICON_FETCHED	= 'icfl',
	MSG_ICON_FETCH_JS	= 'icjs',
	// Image documents: EvaluateJavaScript reply, "widthxheight"
	// string in the result field.
	MSG_IMAGE_FIT_JS	= 'imgf',
	// Extensions window and per-site toggles.
	MSG_SHOW_EXTENSIONS = 'xtrw',
	// The registry changed; re-apply to the view and refresh the
	// extensions window if it is open.
	MSG_EXTENSIONS_CHANGED = 'xtrc',
	MSG_EXTENSION_TOGGLE = 'xttg',
	MSG_EXTENSION_REMOVE = 'xtrm',
	MSG_EXTENSION_INSTALL = 'xtin',
	MSG_INSTALL_PANEL_DONE = 'xtpd',
	// Per-site exception: "id" string; flips the disabled-on-this-
	// site state for the window's current host.
	MSG_SITE_EXT_TOGGLE = 'xtst',
	// Reader mode: run the reader extension's toggle on the page.
	MSG_READER_TOGGLE	= 'rdrm',
	// Escape twice: drop focus to the page.
	MSG_FOCUS_PAGE		= 'fpgs',
	// Ctrl+K: focus the bar in search mode.
	MSG_URL_SEARCH_MODE	= 'ubsm',
	// Bar context menu: paste the clipboard and go.
	MSG_PASTE_AND_GO	= 'pngs',
	// Identity button; "anchor" BPoint in screen coords.
	MSG_SHOW_SITE_INFO	= 'sinf',
	// Identity menu: drop this site's stored data.
	MSG_SITE_CLEAR_DATA	= 'scld',
	// Identity menu; "permission" string.
	MSG_SITE_REVOKE_PERM = 'srpm',
	// Suggestion row; "url" string.
	MSG_HISTORY_REMOVE	= 'hsrm',
	// Suggestion row; "url" string.
	MSG_SWITCH_TO_WINDOW = 'swwn'
};


#endif // NET_PLUS_MESSAGES_H
