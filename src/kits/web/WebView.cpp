/*
 * Copyright 2026, Dario Casalinuovo <b.vitruvio@gmail.com>.
 * Distributed under the terms of the LGPL License.
 *
 * BWebView: BView wrapper for the WPE WebKit2 compositor bridge.
 */

#include <web/WebView.h>
#include <web/WebDefs.h>
#include <web/WebExtensions.h>
#include <private/web/WebProfile.h>
#include <private/web/WebNavigation.h>
#include <private/web/WebPermissions.h>
#include <private/web/WebSecurity.h>
#include <private/web/WebSiteData.h>

#include <Alert.h>
#include <Application.h>
#include <Bitmap.h>
#include <Clipboard.h>
#include <Cursor.h>
#include <Entry.h>
#include <FilePanel.h>
#include <LayoutBuilder.h>
#include <Menu.h>
#include <MenuItem.h>
#include <Message.h>
#include <MessageRunner.h>
#include <Messenger.h>
#include <Path.h>
#include <Region.h>
#include <PopUpMenu.h>
#include <String.h>
#include <TextControl.h>
#include <Window.h>

#include <cstdio>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <Entry.h>
#include <Node.h>


// Used from the stub MessageReceived too, so keep it outside HAS_WPE.
static const uint32 kMsgFrameReady = 'wfrm';
static const uint32 kMsgResizeSettled = 'wrsz';
static const bigtime_t kResizeSettleDelay = 150000;

#ifdef HAS_WPE
#include "clipboard_dragdrop.h"
#include "notifications_bridge.h"
#include "compositor_adapter.h"
#ifdef HAS_WPE_PLATFORM
#include "DmabufPresenter.h"
#endif
#include "download_handler.h"
#include "event_adapter.h"
#include "frame_notifier.h"
#include "key_tables.h"
#include "session_adapter.h"
#include "url_scheme_adapter.h"
#include "webkit_bridge.h"
#include "process_manager.h"
#include "WebEngine.h"


// Private messages: view thread only, not part of WebDefs.
static const uint32 kMsgCursorChanged = '_wcu';
static const uint32 kMsgShowContextMenu = '_wcm';
static const uint32 kMsgFullScreen = '_wfs';
static const uint32 kMsgDialogReply = '_wdr';
static const uint32 kMsgFileChooserDone = '_wfd';
static const uint32 kMsgAskDownload = '_wad';

// State shared between the GLib thread (which waits) and the window
// thread (which runs the dialog); std primitives only.
struct DialogState {
	std::mutex				mutex;
	std::condition_variable	cond;
	bool					done = false;
	bool					accepted = false;
	std::string				text;
};

struct FileChooserState {
	WebKitFileChooserRequest*	request;
	bool						multiple;
	std::vector<std::string>	paths;
	bool						cancelled;
	BFilePanel*					panel;
};

// Profile per view, set before the view is attached.
static std::mutex sProfileMutex;
static std::map<const BWebView*, int> sProfiles;
static std::map<const BWebView*, std::string> sInitialURLs;

static int
profile_of(const BWebView* view)
{
	std::lock_guard<std::mutex> lock(sProfileMutex);
	auto it = sProfiles.find(view);
	return it != sProfiles.end() ? it->second : 0;
}


static std::string
initial_url_of(const BWebView* view)
{
	std::lock_guard<std::mutex> lock(sProfileMutex);
	auto it = sInitialURLs.find(view);
	return it != sInitialURLs.end() ? it->second : std::string();
}


void
BPrivate::SetWebViewInitialURL(BWebView* view, const char* url)
{
	std::lock_guard<std::mutex> lock(sProfileMutex);
	if (url != NULL && url[0] != '\0')
		sInitialURLs[view] = url;
	else
		sInitialURLs.erase(view);
}


void
BPrivate::SetWebViewProfile(BWebView* view, web_profile profile)
{
	std::lock_guard<std::mutex> lock(sProfileMutex);
	sProfiles[view] = (int)profile;
}


// Navigation veto per view, set before the view is attached.
static std::map<const BWebView*, BPrivate::web_navigation_filter>
sNavFilters;


static BPrivate::web_navigation_filter
navigation_filter_of(const BWebView* view)
{
	std::lock_guard<std::mutex> lock(sProfileMutex);
	auto it = sNavFilters.find(view);
	return it != sNavFilters.end() ? it->second : nullptr;
}


void
BPrivate::SetWebViewNavigationFilter(BWebView* view,
	web_navigation_filter filter)
{
	std::lock_guard<std::mutex> lock(sProfileMutex);
	if (filter != nullptr)
		sNavFilters[view] = filter;
	else
		sNavFilters.erase(view);
}


// Permission handler per view; the app decides and records.
static std::map<const BWebView*, BPrivate::web_permission_handler>
sPermissionHandlers;


static BPrivate::web_permission_handler
permission_handler_of(const BWebView* view)
{
	std::lock_guard<std::mutex> lock(sProfileMutex);
	auto it = sPermissionHandlers.find(view);
	return it != sPermissionHandlers.end() ? it->second : nullptr;
}


void
BPrivate::SetWebViewPermissionHandler(BWebView* view,
	web_permission_handler handler)
{
	std::lock_guard<std::mutex> lock(sProfileMutex);
	if (handler != nullptr)
		sPermissionHandlers[view] = handler;
	else
		sPermissionHandlers.erase(view);
}


// Bridges per view, for the security and site-data hooks.
static std::map<const BWebView*, WebKitBridge*> sBridges;


static WebKitBridge*
bridge_of(const BWebView* view)
{
	std::lock_guard<std::mutex> lock(sProfileMutex);
	auto it = sBridges.find(view);
	return it != sBridges.end() ? it->second : nullptr;
}


void
BPrivate::GetWebViewTLSInfo(BWebView* view, WebTLSInfo* info)
{
	if (info == NULL)
		return;
	*info = WebTLSInfo();
	WebKitBridge* bridge = bridge_of(view);
	if (bridge != NULL)
		bridge->GetTLSInfo(info);
}


void
BPrivate::ClearWebViewWebsiteData(BWebView* view, const char* origin)
{
	WebKitBridge* bridge = bridge_of(view);
	if (bridge != NULL)
		bridge->ClearWebsiteData(origin != NULL ? origin : "");
}


static SessionAdapter* sDefaultSession = NULL;
static std::string sDefaultProfileDir;
// One app-level download sink: the default session is shared by every
// window, so its events must not fan out once per view.
static BMessenger sDownloadTarget;

// GM.* shim for userscripts: every call answers through its extension's
// netplusGM.<id> script message handler's reply promise.
static const char* kGMPreludeSource =
	"window.__netplusGM = (function () {\n"
	"	function post(ext, method, args) {\n"
	"		var handler\n"
	"			= window.webkit.messageHandlers['netplusGM.' + ext];\n"
	"		if (!handler)\n"
	"			return Promise.resolve(\n"
	"				{ ok: false, error: 'not allowed' });\n"
	"		var payload = { ext: ext, method: method };\n"
	"		for (var k in (args || {}))\n"
	"			if (k !== 'ext' && k !== 'method') payload[k] = args[k];\n"
	"		return handler\n"
	"			.postMessage(JSON.stringify(payload))\n"
	"			.then(function (text) {\n"
	"				try { return JSON.parse(text); }\n"
	"				catch (e) { return { ok: false }; }\n"
	"			});\n"
	"	}\n"
	"	function addStyle(css) {\n"
	"		var style = document.createElement('style');\n"
	"		style.textContent = css;\n"
	"		(document.head || document.documentElement)\n"
	"			.appendChild(style);\n"
	"		return style;\n"
	"	}\n"
	"	function wrap(ext) {\n"
	"		var api = {\n"
	"			getValue: function (key, fallback) {\n"
	"				return post(ext, 'getValue',\n"
	"					{ key: String(key) }).then(function (r) {\n"
	"					return (r && r.ok) ? r.value : fallback;\n"
	"				});\n"
	"			},\n"
	"			setValue: function (key, value) {\n"
	"				return post(ext, 'setValue',\n"
	"					{ key: String(key), value: String(value) });\n"
	"			},\n"
	"			xmlHttpRequest: function (params) {\n"
	"				params = params || {};\n"
	"				return post(ext, 'xmlHttpRequest', { url: params.url,\n"
	"					httpMethod: params.method, data: params.data });\n"
	"			},\n"
	"			addStyle: addStyle\n"
	"		};\n"
	"		api.GM_getValue = api.getValue;\n"
	"		api.GM_setValue = api.setValue;\n"
	"		api.GM_xmlhttpRequest = api.xmlHttpRequest;\n"
	"		api.GM_addStyle = api.addStyle;\n"
	"		return api;\n"
	"	}\n"
	"	return {\n"
	"		getValue: function (ext, key) {\n"
	"			return post(ext, 'getValue', { key: String(key) });\n"
	"		},\n"
	"		setValue: function (ext, key, value) {\n"
	"			return post(ext, 'setValue',\n"
	"				{ key: String(key), value: String(value) });\n"
	"		},\n"
	"		xmlHttpRequest: function (ext, params) {\n"
	"			return post(ext, 'xmlHttpRequest', params || {});\n"
	"		},\n"
	"		addStyle: addStyle,\n"
	"		wrap: wrap\n"
	"	};\n"
	"})();\n";
static std::mutex sDownloadTargetMutex;
static bool sDownloadListenerAttached = false;
static const char sDownloadListenerKey = 0;


static void
_PostDownloadEvent(uint32 what, const DownloadEntry& entry)
{
	BMessenger target;
	{
		std::lock_guard<std::mutex> lock(sDownloadTargetMutex);
		target = sDownloadTarget;
	}
	if (!target.IsValid())
		return;

	BMessage msg(what);
	msg.AddUInt64(B_WEB_DOWNLOAD_ID, entry.id);
	msg.AddString(B_WEB_DOWNLOAD_FILENAME, entry.filename.c_str());
	if (what == B_WEB_DOWNLOAD_STARTED) {
		msg.AddString(B_WEB_DOWNLOAD_URL, entry.url.c_str());
		msg.AddString(B_WEB_DOWNLOAD_DESTINATION, entry.destination.c_str());
		msg.AddUInt64(B_WEB_DOWNLOAD_RECEIVED, entry.receivedBytes);
		msg.AddUInt64(B_WEB_DOWNLOAD_TOTAL, entry.totalBytes);
	} else if (what == B_WEB_DOWNLOAD_PROGRESS) {
		msg.AddUInt64(B_WEB_DOWNLOAD_RECEIVED, entry.receivedBytes);
		msg.AddUInt64(B_WEB_DOWNLOAD_TOTAL, entry.totalBytes);
	} else if (what == B_WEB_DOWNLOAD_FINISHED) {
		msg.AddString(B_WEB_DOWNLOAD_URL, entry.url.c_str());
		msg.AddString(B_WEB_DOWNLOAD_DESTINATION, entry.destination.c_str());
	} else if (what == B_WEB_DOWNLOAD_FAILED) {
		msg.AddString(B_WEB_DOWNLOAD_URL, entry.url.c_str());
		msg.AddBool(B_WEB_DOWNLOAD_CANCELLED, entry.cancelled);
	}
	target.SendMessage(&msg);
}


static void
_AttachDefaultDownloadListener(SessionAdapter* session)
{
	std::lock_guard<std::mutex> lock(sDownloadTargetMutex);
	if (sDownloadListenerAttached || session == NULL)
		return;
	DownloadHandler* handler
		= DownloadHandler::ForSession(session->NetworkSession());
	DownloadHandler::Listener listener;
	listener.onStarted = [](const DownloadEntry& e) {
		_PostDownloadEvent(B_WEB_DOWNLOAD_STARTED, e);
	};
	listener.onProgress = [](const DownloadEntry& e) {
		_PostDownloadEvent(B_WEB_DOWNLOAD_PROGRESS, e);
	};
	listener.onFinished = [](const DownloadEntry& e) {
		_PostDownloadEvent(B_WEB_DOWNLOAD_FINISHED, e);
	};
	listener.onFailed = [](const DownloadEntry& e) {
		_PostDownloadEvent(B_WEB_DOWNLOAD_FAILED, e);
	};
	handler->AddListener(&sDownloadListenerKey, listener);
	sDownloadListenerAttached = true;
}


static void
waitForDialog(DialogState* state)
{
	std::unique_lock<std::mutex> lock(state->mutex);
	state->cond.wait(lock, [state]() { return state->done; });
}


static void
finishDialog(DialogState* state, bool accepted, const std::string& text)
{
	{
		std::lock_guard<std::mutex> lock(state->mutex);
		state->accepted = accepted;
		state->text = text;
		state->done = true;
	}
	state->cond.notify_all();
}


static std::string
escapeHtml(const std::string& in)
{
	std::string out;
	for (char c : in) {
		switch (c) {
			case '&': out += "&amp;"; break;
			case '<': out += "&lt;"; break;
			case '>': out += "&gt;"; break;
			case '"': out += "&quot;"; break;
			case '\'': out += "&#39;"; break;
			default: out += c; break;
		}
	}
	return out;
}


// One shared session per named profile directory, so views on the same
// directory keep their cookies and different directories stay apart.
struct PersistentSession {
	SessionAdapter*	session;
	int				refCount;
};

static std::mutex sPersistentMutex;
static std::map<std::string, PersistentSession*> sPersistentSessions;


static SessionAdapter*
acquirePersistentSession(const std::string& dir)
{
	std::lock_guard<std::mutex> lock(sPersistentMutex);
	PersistentSession* entry = sPersistentSessions[dir];
	if (entry == NULL) {
		SessionAdapter* session = NULL;
		ProcessManager::Instance().InvokeOnGLibThreadSync([&]() {
			session = new SessionAdapter(dir, false);
		});
		entry = new PersistentSession{session, 0};
		sPersistentSessions[dir] = entry;
	}
	entry->refCount++;
	return entry->session;
}


static void
releasePersistentSession(SessionAdapter* session)
{
	SessionAdapter* doomed = NULL;
	{
		std::lock_guard<std::mutex> lock(sPersistentMutex);
		for (auto it = sPersistentSessions.begin();
			it != sPersistentSessions.end(); it++) {
			if (it->second->session != session)
				continue;
			if (--it->second->refCount > 0)
				return;
			doomed = it->second->session;
			delete it->second;
			sPersistentSessions.erase(it);
			break;
		}
	}
	if (doomed != NULL) {
		ProcessManager::Instance().InvokeOnGLibThreadSync([&]() {
			delete doomed;
		});
	}
}
#endif


struct BWebView::WebViewImpl {
	BString		fCurrentURL;
	BString		fTitle;
	double		fProgress;
	bool		fLoading;
	BView*		fHostView;

	// Queued until the bridge exists at attach time.
	std::vector<std::string>					fScriptMessageHandlers;

	// App-owned extension registry; applied per navigation.
	BWebExtensions*								fExtensions;

#ifdef HAS_WPE
	CompositorAdapter*	fCompositor;
#ifdef HAS_WPE_PLATFORM
	// Swap chain for dma-buf frames; outlives the bridge that borrows it.
	DmabufPresenter*	fPresenter;
#endif
	EventAdapter*		fEventAdapter;
	WebKitBridge*		fBridge;
	int					fPixelWidth;
	rgb_color			fBackColor;
	int					fPixelHeight;
	int32				fResizeGeneration;
	ClipboardDragDrop*	fClipboard;
	SessionAdapter*		fSession;
	bool				fOwnsSession;
	bool				fOwnsPersistent;
	BMessenger			fSelfMessenger;
	BPoint				fLastMouse;
	// Hover strings are written on the GLib thread and read on the
	// window thread; the atomics carry cursor and full-screen state.
	std::mutex			fHoverMutex;
	std::string			fHoverLink;
	std::string			fHoverImage;
	std::atomic<int32>	fCursorId;
	std::atomic<bool>	fFullScreen;
	bool				fDragPending;
	BPoint				fDragStart;
	std::string			fDragLink;
	// DialogStates whose kMsgDialogReply may still be queued; the GLib
	// thread owns each state and deletes it after the wait returns.
	std::mutex			fDialogMutex;
	std::set<DialogState*>	fDialogs;
	std::mutex			fChooserMutex;
	FileChooserState*	fPendingFileChooser;
	BFilePanel*			fPendingAskPanel;
	BFilePanel*			fPendingSavePanel;
	float				fZoom;
	web_autoplay_policy	fAutoplay;
	bool				fJsEnabled;
	bool				fImagesEnabled;
	std::string			fUserAgentSuffix;
	std::string			fBlockedDomains;
	std::vector<std::pair<std::string, bool> > fUserScripts;
#endif

	WebViewImpl()
		:
		fProgress(0.0),
		fLoading(false),
		fHostView(NULL),
		fExtensions(NULL)
#ifdef HAS_WPE
		,
		fCompositor(NULL),
#ifdef HAS_WPE_PLATFORM
		fPresenter(NULL),
#endif
		fEventAdapter(NULL),
		fBridge(NULL),
		fPixelWidth(0),
		fBackColor(ui_color(B_PANEL_BACKGROUND_COLOR)),
		fPixelHeight(0),
		fResizeGeneration(0),
		fClipboard(NULL),
		fSession(NULL),
		fOwnsSession(false),
		fOwnsPersistent(false),
		fCursorId(B_CURSOR_ID_SYSTEM_DEFAULT),
		fFullScreen(false),
		fDragPending(false),
		fDragStart(BPoint(0, 0)),
		fPendingFileChooser(NULL),
		fPendingAskPanel(NULL),
		fPendingSavePanel(NULL),
		fZoom(1.0),
		fAutoplay(B_WEB_AUTOPLAY_ALLOW),
		fJsEnabled(true),
		fImagesEnabled(true)
#endif
	{
	}

#ifdef HAS_WPE
	// The GLib thread registers its state before the send and deletes it
	// after the wait; the window thread only finishes states still in
	// the set, so a reply queued behind a closing window is ignored.
	void			RegisterDialog(DialogState* state)
	{
		std::lock_guard<std::mutex> lock(fDialogMutex);
		fDialogs.insert(state);
	}

	bool			HasDialog(DialogState* state)
	{
		std::lock_guard<std::mutex> lock(fDialogMutex);
		return fDialogs.find(state) != fDialogs.end();
	}

	void			AbandonDialog(DialogState* state)
	{
		{
			std::lock_guard<std::mutex> lock(fDialogMutex);
			fDialogs.erase(state);
		}
		delete state;
	}

	void			DrainDialogs()
	{
		std::set<DialogState*> pending;
		{
			std::lock_guard<std::mutex> lock(fDialogMutex);
			pending = fDialogs;
		}
		for (DialogState* state : pending)
			finishDialog(state, false, "");
	}

	// GLib thread (navigation handler) or window thread (settings
	// change): sync the extension payloads for one URL.
	void			ApplyExtensionsForURL(const std::string& url)
	{
		if (fBridge == NULL || fExtensions == NULL)
			return;
		std::vector<WebExtensionScript> scripts
			= fExtensions->ScriptsForURL(url.c_str());
		// The prelude rides in front of each GM script: each one has
		// its own world, so each world needs its own copy.
		for (auto& script : scripts) {
			if (script.isolated)
				script.source = std::string(kGMPreludeSource)
					+ script.source;
		}
		std::vector<WebExtensionStyle> styles
			= fExtensions->StylesForURL(url.c_str());
		std::vector<WebExtensionFilter> filters
			= fExtensions->FiltersForURL(url.c_str());
		fBridge->SetPageExtensions(scripts, styles, filters);
	}
#endif
};


#ifdef HAS_WPE
// One definition of the view size in integer pixels.
static void
view_pixel_size(const BView* view, int* width, int* height)
{
	BRect bounds = view->Bounds();
	*width = std::max(1, (int)bounds.Width() + 1);
	*height = std::max(1, (int)bounds.Height() + 1);
}


// Pushes the current view size to WebKit and the pointer clamp; no-op
// when unchanged.
template<class Impl>
static void
sync_view_size(const BView* view, Impl* impl)
{
	if (impl->fBridge == NULL || !impl->fBridge->IsValid())
		return;

	int w, h;
	view_pixel_size(view, &w, &h);
	if (w <= 1 || h <= 1)
		return;
	if (w == impl->fPixelWidth && h == impl->fPixelHeight)
		return;

	impl->fPixelWidth = w;
	impl->fPixelHeight = h;
	if (impl->fEventAdapter != NULL)
		impl->fEventAdapter->SetViewSize(w, h);
#ifdef HAS_WPE_PLATFORM
	if (impl->fPresenter != NULL)
		impl->fPresenter->Resize(w, h);
#endif
	impl->fBridge->Resize(w, h);
}
#endif


#ifdef HAS_WPE
// True when the target took the message and will report back through
// NotifyFullScreen() once its window resized.
static bool
send_fullscreen(const BMessenger& target, bool entered)
{
	if (!target.IsValid())
		return false;

	BMessage msg(B_WEB_PAGE_FULLSCREEN);
	msg.AddBool(B_WEB_FULLSCREEN_FIELD, entered);
	return target.SendMessage(&msg) == B_OK;
}
#endif


BWebView::BWebView(BRect frame, const char* name)
	:
	BView(frame, name, B_FOLLOW_LEFT_RIGHT | B_FOLLOW_TOP,
		B_WILL_DRAW | B_FRAME_EVENTS | B_FULL_UPDATE_ON_RESIZE),
	fImpl(new WebViewImpl())
{
	// Otherwise the minimum is the current size: after full screen a
	// layout could never shrink the view again.
	SetExplicitMinSize(BSize(50, 50));
}


BWebView::~BWebView()
{
#ifdef HAS_WPE
	{
		std::lock_guard<std::mutex> lock(sProfileMutex);
		sProfiles.erase(this);
		sInitialURLs.erase(this);
		sBridges.erase(this);
		sPermissionHandlers.erase(this);
	}
	if (fImpl->fOwnsSession) {
		SessionAdapter* session = fImpl->fSession;
		ProcessManager::Instance().InvokeOnGLibThreadSync([&]() {
			delete session;
		});
	} else if (fImpl->fOwnsPersistent && fImpl->fSession != NULL)
		releasePersistentSession(fImpl->fSession);
	delete fImpl->fBridge;
	delete fImpl->fEventAdapter;
	delete fImpl->fClipboard;
#ifdef HAS_WPE_PLATFORM
	delete fImpl->fPresenter;
#endif
#endif
	delete fImpl;
}


#ifdef HAS_WPE
void
BWebView::SetDefaultProfileDir(const char* path)
{
	sDefaultProfileDir = path != NULL ? path : "";
}


void
BWebView::SetDownloadTarget(const BMessenger& target)
{
	{
		std::lock_guard<std::mutex> lock(sDownloadTargetMutex);
		sDownloadTarget = target;
	}
	_AttachDefaultDownloadListener(sDefaultSession);
}


void
BWebView::SetSession(const char* profileDir, bool ephemeral)
{
	if (fImpl->fBridge != NULL)
		return;	// too late: the view is already attached

	// The session is created on the GLib thread: make sure the
	// loop is running before the first marshalled call.
	ProcessManager::Instance().StartGLibLoop();

	// The network process limits depend on the profile and must be set
	// before the first session exists.
	int profile = profile_of(this);
	ProcessManager::Instance().InvokeOnGLibThreadSync([profile]() {
		WebEngineInit(profile);
	});

	// WebKit objects live and die on the GLib thread.
	if (fImpl->fOwnsSession) {
		SessionAdapter* old = fImpl->fSession;
		ProcessManager::Instance().InvokeOnGLibThreadSync([&]() {
			delete old;
		});
	} else if (fImpl->fOwnsPersistent && fImpl->fSession != NULL)
		releasePersistentSession(fImpl->fSession);
	fImpl->fSession = NULL;
	fImpl->fOwnsSession = false;
	fImpl->fOwnsPersistent = false;

	if (ephemeral) {
		SessionAdapter* session = NULL;
		ProcessManager::Instance().InvokeOnGLibThreadSync([&]() {
			session = new SessionAdapter("", true);
		});
		fImpl->fSession = session;
		fImpl->fOwnsSession = true;
		return;
	}

	// A named directory gets its own persistent session.
	if (profileDir != NULL && profileDir[0] != '\0') {
		fImpl->fSession = acquirePersistentSession(profileDir);
		fImpl->fOwnsPersistent = true;
		return;
	}

	// The default profile is shared: cookies and logins must survive
	// across windows.
	if (sDefaultSession == NULL) {
		std::string dir = profileDir != NULL && profileDir[0] != '\0'
			? profileDir : sDefaultProfileDir;
		if (dir.empty()) {
			const char* home = getenv("HOME");
			dir = home != NULL
				? std::string(home) + "/config/settings/NetPlus/profile"
				: "/tmp/netplus-profile";
		}
		ProcessManager::Instance().InvokeOnGLibThreadSync([&]() {
			sDefaultSession = new SessionAdapter(dir, false);
			_AttachDefaultDownloadListener(sDefaultSession);
		});
	}
	fImpl->fSession = sDefaultSession;
	fImpl->fOwnsSession = false;
}


void
BWebView::ClearDefaultProfileData()
{
	// WebKit calls stay on the GLib thread; the settings window waits so
	// its confirmation is truthful.
	SessionAdapter* session = sDefaultSession;
	if (session != NULL) {
		ProcessManager::Instance().InvokeOnGLibThreadSync([&]() {
			session->ClearCookies();
			session->ClearCache();
			session->ClearHistory();
		});
	}
}
#endif


void
BWebView::AttachedToWindow()
{
	BView::AttachedToWindow();
	fImpl->fHostView = this;

#ifdef HAS_WPE
	// The server must not erase the view before each Draw.
	rgb_color color = ViewColor();
	if (color != B_TRANSPARENT_COLOR)
		fImpl->fBackColor = color;
	SetViewColor(B_TRANSPARENT_COLOR);

	// Start the GLib event loop if not already running.
	ProcessManager::Instance().StartGLibLoop();

	// No session chosen: use the shared default profile, so cookies,
	// storage and downloads persist instead of landing in WebKit's own.
	if (fImpl->fSession == NULL)
		SetSession(NULL, false);

	int w, h;
	view_pixel_size(this, &w, &h);
	// WebKit grown from 0x0 leaves its first tile unpainted until input.
	if ((w <= 1 || h <= 1) && Window() != NULL) {
		BRect frame = Window()->Bounds();
		w = std::max(w, (int)frame.Width() + 1);
		h = std::max(h, (int)frame.Height() + 1);
	}
	fImpl->fPixelWidth = w;
	fImpl->fPixelHeight = h;

	DmabufPresenter* presenter = NULL;
#ifdef HAS_WPE_PLATFORM
	// The chain is the window thread's: made here, before WebKit asks
	// the display which buffers it may render into.
	if (fImpl->fPresenter == NULL)
		fImpl->fPresenter = new DmabufPresenter;
	fImpl->fPresenter->Attach(this, w, h);
	presenter = fImpl->fPresenter;
#endif
	std::string initialURL = initial_url_of(this);
	fImpl->fBridge = new WebKitBridge(w, h, fImpl->fSession,
		(int)fImpl->fAutoplay, presenter, profile_of(this),
		initialURL.c_str());
	if (!fImpl->fBridge->IsValid()) {
		delete fImpl->fBridge;
		fImpl->fBridge = NULL;
		return;
	}
	{
		std::lock_guard<std::mutex> lock(sProfileMutex);
		sBridges[this] = fImpl->fBridge;
	}

	fImpl->fCompositor = fImpl->fBridge->compositor.get();
#ifdef HAS_WPE_PLATFORM
	fImpl->fEventAdapter = new EventAdapter(fImpl->fBridge->wpeView);
#else
	fImpl->fEventAdapter = new EventAdapter(fImpl->fBridge->backend);
#endif
	fImpl->fEventAdapter->SetViewSize(w, h);
	{
		rgb_color c = fImpl->fBackColor;
		fImpl->fCompositor->SetFillColor(0xFF000000 | (c.red << 16)
			| (c.green << 8) | c.blue);
	}
	fImpl->fClipboard = new ClipboardDragDrop();
	fImpl->fClipboard->Attach(fImpl->fBridge->webView);
	// Frames arrive on the GLib thread: the notifier pipe coalesces
	// bursts and the first pending frame asks the window thread to
	// redraw, instead of taking the window lock from here.
	BMessenger self(this);
	FrameNotifier* notifier = fImpl->fBridge->notifier.get();
	fImpl->fBridge->compositor->onFrameReady = [self, notifier]() {
		if (notifier->Notify())
			self.SendMessage(kMsgFrameReady);
	};

	// Wire bridge callbacks to BWebView target messenger.
	fImpl->fBridge->onTitleChanged = [this](const std::string& t) {
		fImpl->fTitle.SetTo(t.c_str());
		if (fTarget.IsValid()) {
			BMessage msg(B_WEB_PAGE_TITLE_CHANGED);
			msg.AddString(B_WEB_TITLE_FIELD, t.c_str());
			fTarget.SendMessage(&msg);
		}
	};

	fImpl->fBridge->onURLChanged = [this](const std::string& u) {
		fImpl->fCurrentURL.SetTo(u.c_str());
		if (fTarget.IsValid()) {
			BMessage msg(B_WEB_PAGE_URL_CHANGED);
			msg.AddString(B_WEB_URL_FIELD, u.c_str());
			fTarget.SendMessage(&msg);
		}
	};

	fImpl->fBridge->onProgressChanged = [this](double p) {
		fImpl->fProgress = p;
		if (fTarget.IsValid()) {
			BMessage msg(B_WEB_PAGE_PROGRESS_CHANGED);
			msg.AddDouble(B_WEB_PROGRESS_FIELD, p);
			fTarget.SendMessage(&msg);
		}
	};

	fImpl->fBridge->onLoadFinished = [this]() {
		fImpl->fLoading = false;
		fImpl->fProgress = 1.0;
		if (fImpl->fSession != NULL && !fImpl->fSession->IsEphemeral()) {
			std::string url = fImpl->fBridge->CurrentURL();
			if (!url.empty()) {
				fImpl->fSession->RecordVisit(url,
					fImpl->fBridge->Title());
			}
		}
		if (fTarget.IsValid()) {
			BMessage msg(B_WEB_PAGE_LOAD_FINISHED);
			msg.AddBool("web:can_go_back", fImpl->fBridge->CanGoBack());
			msg.AddBool("web:can_go_forward",
				fImpl->fBridge->CanGoForward());
			fTarget.SendMessage(&msg);
		}
	};

	fImpl->fBridge->onLoadFailed = [this](const std::string& e) {
		fImpl->fLoading = false;
		if (fTarget.IsValid()) {
			BMessage msg(B_WEB_PAGE_LOAD_FAILED);
			msg.AddString(B_WEB_ERROR_FIELD, e.c_str());
			fTarget.SendMessage(&msg);
		}
	};

	fImpl->fBridge->onHoverChanged = [this](const std::string& link,
		const std::string& image) {
		{
			std::lock_guard<std::mutex> lock(fImpl->fHoverMutex);
			fImpl->fHoverLink = link;
			fImpl->fHoverImage = image;
		}
		if (fTarget.IsValid()) {
			BMessage msg(B_WEB_PAGE_HOVER_CHANGED);
			msg.AddString(B_WEB_URL_FIELD, link.c_str());
			msg.AddString(B_WEB_IMAGE_FIELD, image.c_str());
			fTarget.SendMessage(&msg);
		}
	};

	fImpl->fBridge->onCursorChanged = [this](int32 cursorId) {
		if (cursorId == fImpl->fCursorId.load())
			return;
		fImpl->fCursorId.store(cursorId);
		BMessage msg(kMsgCursorChanged);
		msg.AddInt32("cursor", cursorId);
		fImpl->fSelfMessenger.SendMessage(&msg);
	};

#ifdef HAS_WPE_PLATFORM
	// WPEPlatform names the shape the page asked for; the hit-test
	// path only tells link/editable/scrollbar apart.
	fImpl->fBridge->onCursorNameChanged = [this](const std::string& name) {
		int32 cursorId = B_CURSOR_ID_SYSTEM_DEFAULT;
		if (name == "text" || name == "ibeam")
			cursorId = B_CURSOR_ID_I_BEAM;
		else if (name == "pointer" || name == "hand" || name == "link")
			cursorId = B_CURSOR_ID_FOLLOW_LINK;
		else if (name == "grab")
			cursorId = B_CURSOR_ID_GRAB;
		else if (name == "grabbing")
			cursorId = B_CURSOR_ID_GRABBING;
		else if (name == "move")
			cursorId = B_CURSOR_ID_MOVE;
		else if (name == "crosshair")
			cursorId = B_CURSOR_ID_CROSS_HAIR;
		else if (name == "wait" || name == "busy" || name == "progress")
			cursorId = B_CURSOR_ID_PROGRESS;
		else if (name == "not-allowed" || name == "no-drop")
			cursorId = B_CURSOR_ID_NOT_ALLOWED;
		else if (name == "col-resize" || name == "ew-resize"
			|| name == "horizontal")
			cursorId = B_CURSOR_ID_RESIZE_EAST_WEST;
		else if (name == "row-resize" || name == "ns-resize"
			|| name == "vertical")
			cursorId = B_CURSOR_ID_RESIZE_NORTH_SOUTH;
		if (cursorId == fImpl->fCursorId.load())
			return;
		fImpl->fCursorId.store(cursorId);
		BMessage msg(kMsgCursorChanged);
		msg.AddInt32("cursor", cursorId);
		fImpl->fSelfMessenger.SendMessage(&msg);
	};
#endif

	fImpl->fBridge->onContextMenu = [this](const std::string& link,
		const std::string& image, int32 /*x*/, int32 /*y*/) {
		BMessage msg(kMsgShowContextMenu);
		msg.AddString(B_WEB_URL_FIELD, link.c_str());
		msg.AddString(B_WEB_IMAGE_FIELD, image.c_str());
		fImpl->fSelfMessenger.SendMessage(&msg);
	};

	fImpl->fBridge->onNewWindowRequested = [this](const std::string& url) {
		if (fTarget.IsValid()) {
			BMessage msg(B_WEB_PAGE_NEW_WINDOW);
			msg.AddString(B_WEB_URL_FIELD, url.c_str());
			fTarget.SendMessage(&msg);
		}
	};

	fImpl->fBridge->onWebProcessCrashed = [this]() {
		// Show an error page with a Reload link instead of a dead
		// view: the next load restarts the web process.
		std::string url = escapeHtml(fImpl->fBridge->CurrentURL());
		std::string html =
			"<!DOCTYPE html><html><head><title>Page crashed</title></head>"
			"<body style='font-family:sans-serif;text-align:center;"
			"padding:3em'>"
			"<h1 style='color:#c00'>The page crashed</h1>"
			"<p>The web process for this page stopped unexpectedly.</p>"
			"<p><a href='" + url + "'>Reload the page</a></p>"
			"</body></html>";
		fImpl->fBridge->LoadHTML(html, "vos-error://crash");
		if (fTarget.IsValid()) {
			BMessage msg(B_WEB_PAGE_PROCESS_CRASHED);
			fTarget.SendMessage(&msg);
		}
	};

	fImpl->fBridge->onFullscreenChanged = [this](bool entered) {
		fImpl->fFullScreen.store(entered);
		BMessage msg(kMsgFullScreen);
		msg.AddBool(B_WEB_FULLSCREEN_FIELD, entered);
		fImpl->fSelfMessenger.SendMessage(&msg);
	};

	// Script dialogs block the GLib thread until the window thread
	// answered through the DialogState.
	fImpl->fBridge->onAlert = [this](const std::string& message) {
		DialogState* state = new DialogState;
		fImpl->RegisterDialog(state);
		BMessage msg(kMsgDialogReply);
		msg.AddInt32("what", B_WEB_SCRIPT_ALERT);
		msg.AddString(B_WEB_MESSAGE_FIELD, message.c_str());
		msg.AddPointer("state", state);
		if (!fImpl->fSelfMessenger.SendMessage(&msg)) {
			fImpl->AbandonDialog(state);
			return;
		}
		waitForDialog(state);
		fImpl->AbandonDialog(state);
	};

	fImpl->fBridge->onConfirm = [this](const std::string& message) {
		DialogState* state = new DialogState;
		fImpl->RegisterDialog(state);
		BMessage msg(kMsgDialogReply);
		msg.AddInt32("what", B_WEB_SCRIPT_CONFIRM);
		msg.AddString(B_WEB_MESSAGE_FIELD, message.c_str());
		msg.AddPointer("state", state);
		if (!fImpl->fSelfMessenger.SendMessage(&msg)) {
			fImpl->AbandonDialog(state);
			return false;
		}
		waitForDialog(state);
		bool accepted = state->accepted;
		fImpl->AbandonDialog(state);
		return accepted;
	};

	fImpl->fBridge->onPrompt = [this](const std::string& message,
		const std::string& initial) {
		DialogState* state = new DialogState;
		fImpl->RegisterDialog(state);
		BMessage msg(kMsgDialogReply);
		msg.AddInt32("what", B_WEB_SCRIPT_PROMPT);
		msg.AddString(B_WEB_MESSAGE_FIELD, message.c_str());
		msg.AddString(B_WEB_DIALOG_TEXT, initial.c_str());
		msg.AddPointer("state", state);
		if (!fImpl->fSelfMessenger.SendMessage(&msg)) {
			fImpl->AbandonDialog(state);
			return std::string();
		}
		waitForDialog(state);
		std::string text = state->text;
		fImpl->AbandonDialog(state);
		return text;
	};

	// The file chooser answers asynchronously: the ref-held request
	// rides to the window thread, which shows a BFilePanel.
	fImpl->fBridge->onRunFileChooser
		= [this](WebKitFileChooserRequest* request) {
		FileChooserState* state = new FileChooserState;
		state->request = request;
		state->multiple = webkit_file_chooser_request_get_select_multiple(
			request);
		state->cancelled = true;
		state->panel = NULL;
		{
			std::lock_guard<std::mutex> lock(fImpl->fChooserMutex);
			if (fImpl->fPendingFileChooser != NULL) {
				// One chooser at a time: a second request is
				// cancelled instead of overwriting the first.
				delete state;
				return false;
			}
			fImpl->fPendingFileChooser = state;
		}

		BMessage msg(kMsgFileChooserDone);
		fImpl->fSelfMessenger.SendMessage(&msg);
		return true;
	};

	fImpl->fBridge->onShowNotification = [this](const std::string& title,
		const std::string& body) {
		fImpl->fBridge->notifications->Show(title, body);
		if (fTarget.IsValid()) {
			BMessage msg(B_WEB_NOTIFICATION_SHOW);
			msg.AddString(B_WEB_TITLE_FIELD, title.c_str());
			msg.AddString(B_WEB_MESSAGE_FIELD, body.c_str());
			fTarget.SendMessage(&msg);
		}
	};

	fImpl->fBridge->SetNotificationPermissionHandler(
		[this](const std::string& site) -> bool {
		DialogState* state = new DialogState;
		fImpl->RegisterDialog(state);
		BMessage msg(kMsgDialogReply);
		msg.AddInt32("what", B_WEB_NOTIFICATION_ASK);
		msg.AddString(B_WEB_URL_FIELD, site.c_str());
		msg.AddPointer("state", state);
		if (!fImpl->fSelfMessenger.SendMessage(&msg)) {
			fImpl->AbandonDialog(state);
			return false;
		}
		waitForDialog(state);
		bool accepted = state->accepted;
		fImpl->AbandonDialog(state);
		return accepted;
	});

	// Download events: an ephemeral (private) view has its own session
	// and forwards its own events; views on the shared profile stay
	// silent because the app-level target already receives them once.
	if (fImpl->fBridge->downloadHandler != NULL && fImpl->fOwnsSession) {
		DownloadHandler::Listener listener;
		listener.onStarted = [this](const DownloadEntry& e) {
			if (!fTarget.IsValid())
				return;
			BMessage msg(B_WEB_DOWNLOAD_STARTED);
			msg.AddUInt64(B_WEB_DOWNLOAD_ID, e.id);
			msg.AddString(B_WEB_DOWNLOAD_URL, e.url.c_str());
			msg.AddString(B_WEB_DOWNLOAD_FILENAME, e.filename.c_str());
			msg.AddString(B_WEB_DOWNLOAD_DESTINATION,
				e.destination.c_str());
			msg.AddUInt64(B_WEB_DOWNLOAD_RECEIVED, e.receivedBytes);
			msg.AddUInt64(B_WEB_DOWNLOAD_TOTAL, e.totalBytes);
			fTarget.SendMessage(&msg);
		};
		listener.onProgress = [this](const DownloadEntry& e) {
			if (!fTarget.IsValid())
				return;
			BMessage msg(B_WEB_DOWNLOAD_PROGRESS);
			msg.AddUInt64(B_WEB_DOWNLOAD_ID, e.id);
			msg.AddString(B_WEB_DOWNLOAD_FILENAME, e.filename.c_str());
			msg.AddUInt64(B_WEB_DOWNLOAD_RECEIVED, e.receivedBytes);
			msg.AddUInt64(B_WEB_DOWNLOAD_TOTAL, e.totalBytes);
			fTarget.SendMessage(&msg);
		};
		listener.onFinished = [this](const DownloadEntry& e) {
			if (!fTarget.IsValid())
				return;
			BMessage msg(B_WEB_DOWNLOAD_FINISHED);
			msg.AddString(B_WEB_DOWNLOAD_URL, e.url.c_str());
			msg.AddUInt64(B_WEB_DOWNLOAD_ID, e.id);
			msg.AddString(B_WEB_DOWNLOAD_FILENAME, e.filename.c_str());
			msg.AddString(B_WEB_DOWNLOAD_DESTINATION,
				e.destination.c_str());
			fTarget.SendMessage(&msg);
		};
		listener.onFailed = [this](const DownloadEntry& e) {
			if (!fTarget.IsValid())
				return;
			BMessage msg(B_WEB_DOWNLOAD_FAILED);
			msg.AddString(B_WEB_DOWNLOAD_URL, e.url.c_str());
			msg.AddBool(B_WEB_DOWNLOAD_CANCELLED, e.cancelled);
			msg.AddUInt64(B_WEB_DOWNLOAD_ID, e.id);
			msg.AddString(B_WEB_DOWNLOAD_FILENAME, e.filename.c_str());
			fTarget.SendMessage(&msg);
		};
		fImpl->fBridge->downloadHandler->AddListener(this, listener);
	}

	// "Ask where to save" answers through a save panel on the
	// window thread; the GLib thread waits on the DialogState.
	if (fImpl->fBridge->downloadHandler != NULL) {
		fImpl->fBridge->downloadHandler->SetAskHandler(this,
			[this, self](const std::string& suggested,
				const std::string& /*url*/) -> std::string {
			DialogState* state = new DialogState;
			fImpl->RegisterDialog(state);
			BMessage msg(kMsgAskDownload);
			msg.AddPointer("state", state);
			msg.AddString(B_WEB_SUGGESTED_NAME, suggested.c_str());
			if (!self.SendMessage(&msg)) {
				fImpl->AbandonDialog(state);
				return "";
			}
			waitForDialog(state);
			std::string text = state->text;
			fImpl->AbandonDialog(state);
			return text;
		});
	}

	// Preferences set before the bridge existed take effect now.
	fImpl->fBridge->SetJavaScriptEnabled(fImpl->fJsEnabled);
	fImpl->fBridge->SetImagesEnabled(fImpl->fImagesEnabled);
	fImpl->fBridge->SetUserAgentSuffix(fImpl->fUserAgentSuffix);
	fImpl->fBridge->SetZoomLevel(fImpl->fZoom);
	SetBlockedDomains(fImpl->fBlockedDomains.c_str());
	for (const auto& script : fImpl->fUserScripts)
		fImpl->fBridge->AddUserScript(script.first, script.second);

	fImpl->fSelfMessenger = BMessenger(this);

	// The layout may have changed the size since construction.
	sync_view_size(this, fImpl);

	for (size_t i = 0; i < fImpl->fScriptMessageHandlers.size(); i++) {
		std::string name = fImpl->fScriptMessageHandlers[i];
		fImpl->fBridge->RegisterScriptMessageHandler(name,
			[this, name](const std::string& body) {
				if (!fTarget.IsValid())
					return;
				BMessage msg(B_WEB_SCRIPT_MESSAGE);
				msg.AddString(B_WEB_HANDLER_FIELD, name.c_str());
				msg.AddString(B_WEB_BODY_FIELD, body.c_str());
				fTarget.SendMessage(&msg);
			});
	}

	// App navigation veto, a pre-attach property like the profile.
	BPrivate::web_navigation_filter navFilter
		= navigation_filter_of(this);
	if (navFilter != nullptr) {
		fImpl->fBridge->onDecideNavigation
			= [navFilter](const std::string& url) {
				return navFilter(url.c_str());
			};
	}

	// Extensions: the registry is app-owned; the bridge re-applies
	// the matching payloads at each navigation decision.
	if (fImpl->fExtensions != NULL) {
		fImpl->fBridge->SetGMExtensions(fImpl->fExtensions);
		fImpl->fBridge->SetNavigationStartingHandler(
			[this](const std::string& url) {
				fImpl->ApplyExtensionsForURL(url);
			});
		fImpl->fBridge->onBlockedCountChanged = [this](int32_t count) {
			if (!fTarget.IsValid())
				return;
			BMessage msg(B_WEB_PAGE_BLOCKED_COUNT);
			msg.AddInt32(B_WEB_BLOCKED_COUNT_FIELD, count);
			fTarget.SendMessage(&msg);
		};
		fImpl->fBridge->PreloadContentFilters(
			fImpl->fExtensions->AllFilters());
		fImpl->ApplyExtensionsForURL(fImpl->fCurrentURL.String());
	}
#endif
}


void
BWebView::DetachedFromWindow()
{
#ifdef HAS_WPE
	// Unblock every dialog waiter before tearing the bridge down: the
	// window is going away and nobody will answer.
	fImpl->DrainDialogs();

	// Panels aimed at this view will never get their reply.
	delete fImpl->fPendingAskPanel;
	fImpl->fPendingAskPanel = NULL;
	delete fImpl->fPendingSavePanel;
	fImpl->fPendingSavePanel = NULL;

	FileChooserState* chooser = NULL;
	{
		std::lock_guard<std::mutex> lock(fImpl->fChooserMutex);
		chooser = fImpl->fPendingFileChooser;
		fImpl->fPendingFileChooser = NULL;
	}
	if (chooser != NULL) {
		delete chooser->panel;
		if (chooser->request != NULL) {
			WebKitFileChooserRequest* request = chooser->request;
			ProcessManager::Instance().InvokeOnGLibThread(
				[](void* d) -> gboolean {
					webkit_file_chooser_request_select_files(
						static_cast<WebKitFileChooserRequest*>(d),
						NULL);
					g_object_unref(d);
					return G_SOURCE_REMOVE;
				}, request);
		}
		delete chooser;
	}

	if (fImpl->fBridge != NULL && fImpl->fBridge->downloadHandler != NULL) {
		fImpl->fBridge->downloadHandler->SetAskHandler(this, nullptr);
		fImpl->fBridge->downloadHandler->RemoveListener(this);
	}

	// Destroy bridge objects; order matters.
	delete fImpl->fEventAdapter;
	fImpl->fEventAdapter = NULL;
	{
		std::lock_guard<std::mutex> lock(sProfileMutex);
		sBridges.erase(this);
	}
	delete fImpl->fBridge;
	fImpl->fBridge = NULL;
	fImpl->fCompositor = NULL;
#ifdef HAS_WPE_PLATFORM
	// The window is still locked here, which the chain needs to go.
	delete fImpl->fPresenter;
	fImpl->fPresenter = NULL;
#endif
	fImpl->fSelfMessenger = BMessenger();
#endif

	fImpl->fHostView = NULL;
	BView::DetachedFromWindow();
}


void
BWebView::FrameResized(float width, float height)
{
	BView::FrameResized(width, height);

#ifdef HAS_WPE
	// Every size WebKit sees can make a page re-pick its video resolution
	// and rebuild the pipeline, so pass on only the size a drag settles
	// at; until then Draw shows the last frame.
	BMessage settled(kMsgResizeSettled);
	settled.AddInt32("generation", ++fImpl->fResizeGeneration);
	BMessageRunner::StartSending(BMessenger(this), &settled, kResizeSettleDelay, 1);
#endif
}


void
BWebView::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgResizeSettled:
		{
#ifdef HAS_WPE
			int32 generation;
			if (message->FindInt32("generation", &generation) == B_OK
				&& generation == fImpl->fResizeGeneration)
				sync_view_size(this, fImpl);
#endif
			break;
		}

		case kMsgFrameReady:
#ifdef HAS_WPE
			// Drain the coalescing pipe before redrawing so the
			// next burst posts a fresh message.
			if (fImpl->fBridge != NULL && fImpl->fBridge->notifier != NULL)
				fImpl->fBridge->notifier->Drain();
#endif
			Invalidate();
			break;
#ifdef HAS_WPE
		case B_MOUSE_WHEEL_CHANGED:
			if (fImpl->fEventAdapter != NULL) {
				BMessage wheel(*message);
				wheel.RemoveName("where");
				wheel.AddPoint("where", fImpl->fLastMouse);
				fImpl->fEventAdapter->TranslateMouseWheel(&wheel);
			}
			break;

		case kMsgCursorChanged:
		{
			static BCursor* sCursors[32] = { NULL };
			int32 id = B_CURSOR_ID_SYSTEM_DEFAULT;
			message->FindInt32("cursor", &id);
			if (id >= 0 && id < 32) {
				if (sCursors[id] == NULL)
					sCursors[id] = new BCursor((BCursorID)id);
				SetViewCursor(sCursors[id], true);
			}
			break;
		}

		case kMsgShowContextMenu:
		{
			const char* link = NULL;
			const char* image = NULL;
			message->FindString(B_WEB_URL_FIELD, &link);
			message->FindString(B_WEB_IMAGE_FIELD, &image);

			BPopUpMenu* menu = new BPopUpMenu("context", false, false);
			BMenuItem* backItem = new BMenuItem("Back",
				new BMessage(B_WEB_NAV_BACK), B_LEFT_ARROW);
			BMenuItem* forwardItem = new BMenuItem("Forward",
				new BMessage(B_WEB_NAV_FORWARD), B_RIGHT_ARROW);
			BMenuItem* reloadItem = new BMenuItem("Reload",
				new BMessage(B_WEB_NAV_RELOAD));
			menu->AddItem(backItem);
			menu->AddItem(forwardItem);
			menu->AddItem(reloadItem);
			menu->AddSeparatorItem();

			BMenuItem* openNewItem = NULL;
			BMenuItem* saveLinkItem = NULL;
			BMenuItem* copyLinkItem = NULL;
			if (link != NULL && link[0] != '\0') {
				BMessage* openMsg = new BMessage(B_WEB_OPEN_LOCATION);
				openMsg->AddString(B_WEB_URL_FIELD, link);
				openMsg->AddBool("new_window", true);
				openNewItem = new BMenuItem("Open link in new window",
					openMsg);
				menu->AddItem(openNewItem);

				saveLinkItem = new BMenuItem("Save link as...",
					new BMessage(B_WEB_SAVE_LINK_AS));
				saveLinkItem->Message()->AddString(B_WEB_URL_FIELD, link);
				menu->AddItem(saveLinkItem);

				copyLinkItem = new BMenuItem("Copy link",
					new BMessage(B_WEB_COPY_LINK));
				copyLinkItem->Message()->AddString(B_WEB_URL_FIELD, link);
				menu->AddItem(copyLinkItem);
				menu->AddSeparatorItem();
			}

			BMenuItem* cutItem = new BMenuItem("Cut",
				new BMessage(B_WEB_EDIT_CUT));
			BMenuItem* copyItem = new BMenuItem("Copy",
				new BMessage(B_WEB_EDIT_COPY));
			BMenuItem* pasteItem = new BMenuItem("Paste",
				new BMessage(B_WEB_EDIT_PASTE));
			BMenuItem* selectAllItem = new BMenuItem("Select all",
				new BMessage(B_WEB_EDIT_SELECT_ALL));
			menu->AddItem(cutItem);
			menu->AddItem(copyItem);
			menu->AddItem(pasteItem);
			menu->AddItem(selectAllItem);

			BMenuItem* saveImageItem = NULL;
			if (image != NULL && image[0] != '\0') {
				menu->AddSeparatorItem();
				saveImageItem = new BMenuItem("Save image as...",
					new BMessage(B_WEB_SAVE_IMAGE_AS));
				saveImageItem->Message()->AddString(B_WEB_URL_FIELD, image);
				menu->AddItem(saveImageItem);
			}

			backItem->SetEnabled(CanGoBack());
			forwardItem->SetEnabled(CanGoForward());

			// Go() wants screen coordinates, not view coordinates.
			BMenuItem* selected
				= menu->Go(ConvertToScreen(fImpl->fLastMouse), true);
			if (selected != NULL) {
				uint32 what = selected->Message()->what;
				switch (what) {
					case B_WEB_NAV_BACK:
						GoBack();
						break;
					case B_WEB_NAV_FORWARD:
						GoForward();
						break;
					case B_WEB_NAV_RELOAD:
						Reload();
						break;
					case B_WEB_EDIT_CUT:
						Cut();
						break;
					case B_WEB_EDIT_COPY:
						Copy();
						break;
					case B_WEB_EDIT_PASTE:
						Paste();
						break;
					case B_WEB_EDIT_SELECT_ALL:
						SelectAll();
						break;
					default:
						// Open-in-new-window goes to the window;
						// link and image actions belong to the view.
						{
							BMessage copy(*selected->Message());
							if (what == B_WEB_OPEN_LOCATION
								&& Window() != NULL)
								Window()->PostMessage(&copy);
							else
								BMessenger(this).SendMessage(&copy);
						}
						break;
				}
			}
			delete menu;
			break;
		}

		case kMsgFullScreen:
		{
			bool entered = false;
			message->FindBool(B_WEB_FULLSCREEN_FIELD, &entered);
			// The window thread resizes the window itself (there is
			// no SetFullScreen); then WebKit is told the transition
			// is done so the page lays out for the new size.
			// A target that handles the message calls NotifyFullScreen()
			// once its window has the new size; without one, WebKit is
			// told right away.
			if (!send_fullscreen(fTarget, entered))
				NotifyFullScreen(entered);
			break;
		}

		case kMsgDialogReply:
		{
			int32 what = 0;
			message->FindInt32("what", &what);
			DialogState* state = NULL;
			message->FindPointer("state", (void**)&state);
			if (state == NULL || !fImpl->HasDialog(state))
				break;

			const char* text = NULL;
			message->FindString(B_WEB_MESSAGE_FIELD, &text);
			const char* site = NULL;
			message->FindString(B_WEB_URL_FIELD, &site);

			switch (what) {
				case B_WEB_SCRIPT_ALERT:
				{
					BAlert* alert = new BAlert("Alert",
						text != NULL ? text : "", "OK");
					alert->Go(NULL);
					finishDialog(state, true, "");
					break;
				}
				case B_WEB_SCRIPT_CONFIRM:
				{
					BAlert* alert = new BAlert("Confirm",
						text != NULL ? text : "", "Cancel", "OK");
					int32 result = alert->Go();
					finishDialog(state, result == 1, "");
					break;
				}
				case B_WEB_SCRIPT_PROMPT:
				{
					const char* initial = NULL;
					message->FindString(B_WEB_DIALOG_TEXT, &initial);
					BAlert* alert = new BAlert("Prompt",
						text != NULL ? text : "", "Cancel", "OK");
					BTextControl* field = new BTextControl("input", "",
						initial != NULL ? initial : "", NULL);
					field->SetExplicitMaxSize(
						BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
					alert->GetLayout()->AddView(field);
					field->MakeFocus(true);
					int32 result = alert->Go();
					finishDialog(state, result == 1,
						result == 1 ? field->Text() : "");
					break;
				}
				case B_WEB_NOTIFICATION_ASK:
				{
					// The app decides and records when it
					// routes the request.
					BPrivate::web_permission_handler handler
						= permission_handler_of(this);
					if (handler != nullptr) {
						finishDialog(state, handler(
							site != NULL ? site : "",
							"notifications"), "");
						break;
					}
					BString message2("Allow notifications from ");
					message2 << (site != NULL && site[0] != '\0'
						? site : "this site") << "?";
					BAlert* alert = new BAlert("Notifications",
						message2.String(), "Deny", "Allow");
					int32 result = alert->Go();
					finishDialog(state, result == 1, "");
					break;
				}
				default:
					finishDialog(state, false, "");
					break;
			}
			break;
		}

		case kMsgFileChooserDone:
		{
			FileChooserState* state = NULL;
			{
				std::lock_guard<std::mutex> lock(fImpl->fChooserMutex);
				state = fImpl->fPendingFileChooser;
			}
			if (state == NULL || Window() == NULL)
				break;

			BMessage panelMessage(B_WEB_FILE_PANEL_DONE);
			panelMessage.AddPointer("chooser", state);
			state->panel = new BFilePanel(B_OPEN_PANEL,
				new BMessenger(this), NULL, 0, state->multiple,
				&panelMessage);
			state->panel->Show();
			break;
		}

		case B_WEB_FILE_PANEL_DONE:
		{
			FileChooserState* state = NULL;
			message->FindPointer("chooser", (void**)&state);
			if (state == NULL)
				break;
			{
				std::lock_guard<std::mutex> lock(fImpl->fChooserMutex);
				if (fImpl->fPendingFileChooser == state)
					fImpl->fPendingFileChooser = NULL;
			}

			state->paths.clear();
			entry_ref ref;
			for (int32 i = 0;
				message->FindRef("refs", i, &ref) == B_OK; i++) {
				BPath path(&ref);
				if (path.InitCheck() == B_OK)
					state->paths.push_back(path.Path());
			}

			WebKitFileChooserRequest* request = state->request;
			if (request != NULL) {
				struct Args {
					WebKitFileChooserRequest* request;
					std::vector<std::string> paths;
				};
				Args* args = new Args{request, state->paths};
				ProcessManager::Instance().InvokeOnGLibThread(
					[](void* d) -> gboolean {
						Args* a = static_cast<Args*>(d);
						if (a->paths.empty()) {
							webkit_file_chooser_request_select_files(
								a->request, NULL);
						} else {
							std::vector<const gchar*> files;
							for (const auto& p : a->paths)
								files.push_back(p.c_str());
							files.push_back(NULL);
							webkit_file_chooser_request_select_files(
								a->request, files.data());
						}
						g_object_unref(a->request);
						delete a;
						return G_SOURCE_REMOVE;
					}, args);
			}
			delete state->panel;
			delete state;
			break;
		}

		case B_WEB_EDIT_CUT:
			Cut();
			break;

		case B_WEB_EDIT_COPY:
			Copy();
			break;

		case B_WEB_EDIT_PASTE:
			Paste();
			break;

		case B_WEB_EDIT_SELECT_ALL:
			SelectAll();
			break;

		case B_WEB_COPY_LINK:
		{
			const char* url = NULL;
			message->FindString(B_WEB_URL_FIELD, &url);
			if (url != NULL && fImpl->fClipboard != NULL)
				fImpl->fClipboard->SetClipboardText(url);
			break;
		}

		case B_WEB_SAVE_IMAGE_AS:
		case B_WEB_SAVE_LINK_AS:
		{
			const char* url = NULL;
			message->FindString("url", &url);
			if (url == NULL || fImpl->fBridge == NULL)
				break;
			if (fImpl->fPendingSavePanel != NULL)
				delete fImpl->fPendingSavePanel;
			BMessage panelMessage(B_WEB_SAVE_PANEL_DONE);
			panelMessage.AddString("url", url);
			fImpl->fPendingSavePanel = new BFilePanel(B_SAVE_PANEL,
				new BMessenger(this), NULL, 0, false, &panelMessage);
			if (Window() != NULL)
				fImpl->fPendingSavePanel->Show();
			break;
		}

		case kMsgAskDownload:
		{
			DialogState* state = NULL;
			message->FindPointer("state", (void**)&state);
			if (state == NULL || !fImpl->HasDialog(state))
				break;
			if (Window() == NULL) {
				// Nobody can show a panel any more; cancel the save.
				finishDialog(state, false, "");
				break;
			}

			const char* suggested = NULL;
			message->FindString(B_WEB_SUGGESTED_NAME, &suggested);

			BMessage panelMessage(B_WEB_SAVE_PANEL_DONE);
			panelMessage.AddPointer("state", state);
			fImpl->fPendingAskPanel = new BFilePanel(B_SAVE_PANEL,
				new BMessenger(this), NULL, 0, false, &panelMessage);
			fImpl->fPendingAskPanel->SetSaveText(
				suggested != NULL && suggested[0] != '\0'
					? suggested : "download");
			fImpl->fPendingAskPanel->Show();
			break;
		}

		case B_WEB_SAVE_PANEL_DONE:
		{
			// The ask-where-to-save panel rides its DialogState in
			// the reply; the Save link as flow pins a URL instead.
			DialogState* state = NULL;
			message->FindPointer("state", (void**)&state);
			if (state != NULL && fImpl->HasDialog(state)) {
				delete fImpl->fPendingAskPanel;
				fImpl->fPendingAskPanel = NULL;

				std::string path;
				entry_ref ref;
				if (message->FindRef("refs", &ref) == B_OK) {
					BPath savePath(&ref);
					if (savePath.InitCheck() == B_OK)
						path = savePath.Path();
				}
				finishDialog(state, !path.empty(), path);
				break;
			}

			delete fImpl->fPendingSavePanel;
			fImpl->fPendingSavePanel = NULL;

			const char* url = NULL;
			message->FindString("url", &url);
			entry_ref ref;
			if (url != NULL && message->FindRef("refs", &ref) == B_OK) {
				BPath path(&ref);
				if (path.InitCheck() == B_OK)
					fImpl->fBridge->DownloadURI(url, path.Path());
			}
			break;
		}
#endif
		default:
			BView::MessageReceived(message);
			break;
	}
}


void
BWebView::MakeFocus(bool focused)
{
	BView::MakeFocus(focused);
#ifdef HAS_WPE
	// Keys held when focus moves away (a game's arrow keys, Ctrl held
	// into the URL bar) would stay pressed in the page forever.
	if (!focused && fImpl->fEventAdapter != NULL)
		fImpl->fEventAdapter->ReleaseAllKeys();

	// WebKit only routes keys to page fields while the view is focused.
	if (fImpl->fBridge != NULL)
		fImpl->fBridge->HandleFocusChange(focused);
#endif
}


void
BWebView::Draw(BRect updateRect)
{
	BView::Draw(updateRect);

#ifdef HAS_WPE
	// A dma-buf frame is shown by the server under the view: nothing to add.
	if (fImpl->fCompositor && fImpl->fCompositor->DmabufActive())
		return;

	if (fImpl->fCompositor) {
		BBitmap* front = fImpl->fCompositor->AcquireFront();
		if (front && front->IsValid()) {
			// 1:1 at the top-left: stretching would disagree with the
			// pointer coordinates until WebKit's new-size frame arrives.
			BRect src = front->Bounds();
			BRect dst = src & Bounds();
			if (dst.IsValid()) {
				src.right = src.left + dst.Width();
				src.bottom = src.top + dst.Height();
				DrawBitmap(front, src, dst);
			}
			SetLowColor(fImpl->fBackColor);
			BRegion rest(Bounds());
			if (dst.IsValid())
				rest.Exclude(dst);
			FillRegion(&rest, B_SOLID_LOW);
		} else {
			SetLowColor(fImpl->fBackColor);
			FillRect(updateRect, B_SOLID_LOW);
		}
		fImpl->fCompositor->ReleaseFront();
		Flush();
		fImpl->fCompositor->NotifyPresented();
		return;
	}
#endif

	// Stub fallback when WPE is not linked.
	SetHighColor(255, 255, 255);
	FillRect(updateRect);
	SetHighColor(0, 0, 0);
	MovePenTo(BPoint(10, 30));
	DrawString("NetPlus web view (stub: WPE not linked)");
}


void
BWebView::MouseDown(BPoint where)
{
	BView::MouseDown(where);
	if (!IsFocus())
		MakeFocus(true);

#ifdef HAS_WPE
	fImpl->fLastMouse = where;

	// Keep the drag (text selection) flowing outside the view.
	SetMouseEventMask(B_POINTER_EVENTS, B_NO_POINTER_HISTORY);

	std::string hoverLink;
	std::string hoverImage;
	{
		std::lock_guard<std::mutex> lock(fImpl->fHoverMutex);
		hoverLink = fImpl->fHoverLink;
		hoverImage = fImpl->fHoverImage;
	}

	// Middle click opens the link under the pointer in a new window.
	if (fImpl->fBridge != NULL && fImpl->fBridge->IsValid()) {
		int32 buttons = 0;
		if (Window() != NULL && Window()->CurrentMessage() != NULL)
			Window()->CurrentMessage()->FindInt32("buttons", &buttons);
#ifndef HAS_WPE_PLATFORM
		// The FDO input path never makes WebKit emit "context-menu":
		// the secondary button shows our menu for what is under the
		// pointer. WPEPlatform delivers the click with a press count
		// and WebKit raises the signal itself, so the right button
		// must reach the page there.
		if ((buttons & B_SECONDARY_MOUSE_BUTTON) != 0) {
			BMessage menu(kMsgShowContextMenu);
			menu.AddString(B_WEB_URL_FIELD, hoverLink.c_str());
			menu.AddString(B_WEB_IMAGE_FIELD, hoverImage.c_str());
			fImpl->fSelfMessenger.SendMessage(&menu);
			return;
		}
#endif

		if ((buttons & B_TERTIARY_MOUSE_BUTTON) != 0
			&& !hoverLink.empty() && fTarget.IsValid()) {
			BMessage msg(B_WEB_PAGE_NEW_WINDOW);
			msg.AddString(B_WEB_URL_FIELD, hoverLink.c_str());
			fTarget.SendMessage(&msg);
			return;
		}

		// A drag starts over a link: remember it until the pointer
		// moves far enough to hand the URL to DragMessage.
		fImpl->fDragPending = !hoverLink.empty();
		fImpl->fDragStart = where;
		fImpl->fDragLink = hoverLink;

		// Forward the window's own message (buttons, clicks, modifiers)
		// with the position in view coordinates.
		BMessage msg(B_MOUSE_DOWN);
		if (Window() != NULL && Window()->CurrentMessage() != NULL)
			msg = *Window()->CurrentMessage();
		msg.RemoveName("where");
		msg.AddPoint("where", where);
		fImpl->fEventAdapter->TranslateMouseDown(&msg);
	}
#endif
}


void
BWebView::MouseUp(BPoint where)
{
	BView::MouseUp(where);

#ifdef HAS_WPE
	fImpl->fDragPending = false;

	if (fImpl->fEventAdapter && fImpl->fBridge
		&& fImpl->fBridge->IsValid()) {
		// Forward the window's own message (buttons, clicks, modifiers)
		// with the position in view coordinates.
		BMessage msg(B_MOUSE_UP);
		if (Window() != NULL && Window()->CurrentMessage() != NULL)
			msg = *Window()->CurrentMessage();
		msg.RemoveName("where");
		msg.AddPoint("where", where);
		fImpl->fEventAdapter->TranslateMouseUp(&msg);
	}
#endif
}


void
BWebView::MouseMoved(BPoint where, uint32 transit,
	const BMessage* message)
{
	BView::MouseMoved(where, transit, message);

#ifdef HAS_WPE
	if (fImpl->fEventAdapter && fImpl->fBridge
		&& fImpl->fBridge->IsValid()) {
		// Dragging a link out of the page hands the URL to the
		// drag-and-drop system.
		if (fImpl->fDragPending && message == NULL) {
			float dx = where.x - fImpl->fDragStart.x;
			float dy = where.y - fImpl->fDragStart.y;
			if (dx * dx + dy * dy > 64.0f && !fImpl->fDragLink.empty()) {
				BMessage drag(B_SIMPLE_DATA);
				drag.AddString("url", fImpl->fDragLink.c_str());
				drag.AddString("text/plain", fImpl->fDragLink.c_str());
				DragMessage(&drag, BRect(fImpl->fDragStart,
					fImpl->fDragStart + BPoint(8, 8)), this);
				fImpl->fDragPending = false;
				return;
			}
		}

		// Forward the window's own message (buttons, clicks, modifiers)
		// with the position in view coordinates.
		BMessage msg(B_MOUSE_MOVED);
		if (Window() != NULL && Window()->CurrentMessage() != NULL)
			msg = *Window()->CurrentMessage();
		msg.RemoveName("where");
		msg.AddPoint("where", where);
		msg.AddInt32("be:transit", transit);
		fImpl->fLastMouse = where;
		fImpl->fEventAdapter->TranslateMouseMoved(&msg);
	}
#endif
}


void
BWebView::KeyDown(const char* bytes, int32 numBytes)
{
	BView::KeyDown(bytes, numBytes);

#ifdef HAS_WPE
	// Escape leaves full-screen video even while the page keeps
	// focus; WebKit leaves first, then tells us.
	if (fImpl->fFullScreen.load() && bytes != NULL && numBytes > 0
		&& bytes[0] == B_ESCAPE) {
		fImpl->fBridge->RequestExitFullscreen();
		return;
	}

	if (fImpl->fEventAdapter && fImpl->fBridge
		&& fImpl->fBridge->IsValid()) {
		// The window message carries "bytes", "key", "raw_char" and
		// "modifiers", which the adapter needs to build the WPE event.
		BMessage msg(B_KEY_DOWN);
		if (Window() != NULL && Window()->CurrentMessage() != NULL)
			msg = *Window()->CurrentMessage();
		else
			msg.AddString("bytes", BString(bytes, numBytes));
		fImpl->fEventAdapter->TranslateKeyDown(&msg);
	}
#endif
}


void
BWebView::KeyUp(const char* bytes, int32 numBytes)
{
	BView::KeyUp(bytes, numBytes);

#ifdef HAS_WPE
	if (fImpl->fEventAdapter && fImpl->fBridge
		&& fImpl->fBridge->IsValid()) {
		// The window message carries "bytes", "key", "raw_char" and
		// "modifiers", which the adapter needs to build the WPE event.
		BMessage msg(B_KEY_UP);
		if (Window() != NULL && Window()->CurrentMessage() != NULL)
			msg = *Window()->CurrentMessage();
		else
			msg.AddString("bytes", BString(bytes, numBytes));
		fImpl->fEventAdapter->TranslateKeyUp(&msg);
	}
#endif
}


void
BWebView::LoadURL(const char* url)
{
	if (!url)
		return;

#ifdef HAS_WPE
	if (fImpl->fBridge && fImpl->fBridge->IsValid()) {
		fImpl->fLoading = true;
		fImpl->fProgress = 0.0;
		fImpl->fBridge->LoadURL(std::string(url));
		return;
	}
#endif

	// Stub path: simulate load-finished.
	fImpl->fCurrentURL.SetTo(url);
	fImpl->fLoading = true;
	fImpl->fProgress = 0.0;

	if (fTarget.IsValid()) {
		BMessage msg(B_WEB_PAGE_URL_CHANGED);
		msg.AddString(B_WEB_URL_FIELD, url);
		fTarget.SendMessage(&msg);
	}

	fprintf(stderr, "BWebView::LoadURL(\"%s\") - stub\n", url);

	fImpl->fLoading = false;
	fImpl->fProgress = 1.0;
	fImpl->fTitle.SetTo(url);

	if (fTarget.IsValid()) {
		BMessage titleMsg(B_WEB_PAGE_TITLE_CHANGED);
		titleMsg.AddString(B_WEB_TITLE_FIELD, fImpl->fTitle.String());
		fTarget.SendMessage(&titleMsg);

		BMessage progressMsg(B_WEB_PAGE_PROGRESS_CHANGED);
		progressMsg.AddDouble(B_WEB_PROGRESS_FIELD, fImpl->fProgress);
		fTarget.SendMessage(&progressMsg);

		BMessage finishedMsg(B_WEB_PAGE_LOAD_FINISHED);
		fTarget.SendMessage(&finishedMsg);
	}
}


void
BWebView::LoadHTML(const char* html, const char* baseURL)
{
#ifdef HAS_WPE
	if (fImpl->fBridge && fImpl->fBridge->IsValid()) {
		fImpl->fBridge->LoadHTML(
			std::string(html ? html : ""),
			std::string(baseURL ? baseURL : ""));
		return;
	}
#endif

	fprintf(stderr, "BWebView::LoadHTML - stub\n");
}


void
BWebView::GoBack()
{
#ifdef HAS_WPE
	if (fImpl->fBridge && fImpl->fBridge->IsValid()) {
		fImpl->fBridge->GoBack();
		return;
	}
#endif

	fprintf(stderr, "BWebView::GoBack - stub\n");
}


void
BWebView::GoForward()
{
#ifdef HAS_WPE
	if (fImpl->fBridge && fImpl->fBridge->IsValid()) {
		fImpl->fBridge->GoForward();
		return;
	}
#endif

	fprintf(stderr, "BWebView::GoForward - stub\n");
}


void
BWebView::Reload()
{
#ifdef HAS_WPE
	if (fImpl->fBridge && fImpl->fBridge->IsValid()) {
		fImpl->fBridge->Reload(false);
		return;
	}
#endif

	fprintf(stderr, "BWebView::Reload - stub\n");
}


void
BWebView::Stop()
{
	fImpl->fLoading = false;

#ifdef HAS_WPE
	if (fImpl->fBridge && fImpl->fBridge->IsValid()) {
		fImpl->fBridge->Stop();
		return;
	}
#endif

	fprintf(stderr, "BWebView::Stop - stub\n");
}


bool
BWebView::CanGoBack() const
{
#ifdef HAS_WPE
	if (fImpl->fBridge && fImpl->fBridge->IsValid())
		return fImpl->fBridge->CanGoBack();
#endif

	return false;
}


bool
BWebView::CanGoForward() const
{
#ifdef HAS_WPE
	if (fImpl->fBridge && fImpl->fBridge->IsValid())
		return fImpl->fBridge->CanGoForward();
#endif

	return false;
}


const char*
BWebView::CurrentURL() const
{
#ifdef HAS_WPE
	if (fImpl->fBridge && fImpl->fBridge->IsValid()) {
		std::string url = fImpl->fBridge->CurrentURL();
		const_cast<BWebView*>(this)->fImpl->fCurrentURL.SetTo(
			url.c_str());
	}
#endif

	return fImpl->fCurrentURL.String();
}


const char*
BWebView::Title() const
{
#ifdef HAS_WPE
	if (fImpl->fBridge && fImpl->fBridge->IsValid()) {
		std::string title = fImpl->fBridge->Title();
		const_cast<BWebView*>(this)->fImpl->fTitle.SetTo(
			title.c_str());
	}
#endif

	return fImpl->fTitle.String();
}


double
BWebView::LoadProgress() const
{
#ifdef HAS_WPE
	if (fImpl->fBridge && fImpl->fBridge->IsValid())
		return fImpl->fBridge->LoadProgress();
#endif

	return fImpl->fProgress;
}


bool
BWebView::IsLoading() const
{
#ifdef HAS_WPE
	if (fImpl->fBridge && fImpl->fBridge->IsValid())
		return fImpl->fBridge->IsLoading();
#endif

	return fImpl->fLoading;
}


void
BWebView::SetTarget(const BMessenger& target)
{
	fTarget = target;
}


#ifdef HAS_WPE
void
BWebView::SetBlockedDomains(const char* commaSeparated)
{
	fImpl->fBlockedDomains = commaSeparated != NULL ? commaSeparated : "";
	if (fImpl->fBridge == NULL)
		return;

	std::vector<std::string> domains;
	const std::string& input = fImpl->fBlockedDomains;
	size_t start = 0;
	while (start <= input.size()) {
		size_t comma = input.find(',', start);
		std::string entry = input.substr(start,
			comma == std::string::npos ? std::string::npos : comma - start);
		// Trim spaces.
		while (!entry.empty() && entry.front() == ' ')
			entry.erase(entry.begin());
		while (!entry.empty() && entry.back() == ' ')
			entry.pop_back();
		if (!entry.empty())
			domains.push_back(entry);
		if (comma == std::string::npos)
			break;
		start = comma + 1;
	}
	fImpl->fBridge->SetBlockedDomains(domains);
}


void
BWebView::SetJavaScriptEnabled(bool enabled)
{
	fImpl->fJsEnabled = enabled;
	if (fImpl->fBridge != NULL)
		fImpl->fBridge->SetJavaScriptEnabled(enabled);
}


void
BWebView::SetImagesEnabled(bool enabled)
{
	fImpl->fImagesEnabled = enabled;
	if (fImpl->fBridge != NULL)
		fImpl->fBridge->SetImagesEnabled(enabled);
}


void
BWebView::SetUserAgentSuffix(const char* suffix)
{
	fImpl->fUserAgentSuffix = suffix != NULL ? suffix : "";
	if (fImpl->fBridge != NULL)
		fImpl->fBridge->SetUserAgentSuffix(fImpl->fUserAgentSuffix);
}


void
BWebView::SetZoomLevel(float zoom)
{
	fImpl->fZoom = zoom;
	if (fImpl->fBridge != NULL)
		fImpl->fBridge->SetZoomLevel(zoom);
}


void
BWebView::SetAutoplayPolicy(web_autoplay_policy policy)
{
	fImpl->fAutoplay = policy;
}


void
BWebView::SetDownloadDirectory(const char* path)
{
#ifdef HAS_WPE
	if (fImpl->fSession == NULL
		|| fImpl->fSession->NetworkSession() == NULL)
		return;

	DownloadHandler* handler = DownloadHandler::ForSession(
		fImpl->fSession->NetworkSession());
	handler->SetDownloadDir(path != NULL ? path : "");
#endif
}


void
BWebView::SetAskDownloadLocation(bool ask)
{
#ifdef HAS_WPE
	if (fImpl->fSession == NULL
		|| fImpl->fSession->NetworkSession() == NULL)
		return;

	DownloadHandler* handler = DownloadHandler::ForSession(
		fImpl->fSession->NetworkSession());
	handler->SetAskLocation(ask);
#endif
}


void
BWebView::CancelDownload(uint64 id)
{
#ifdef HAS_WPE
	if (fImpl->fSession == NULL
		|| fImpl->fSession->NetworkSession() == NULL)
		return;

	DownloadHandler* handler = DownloadHandler::ForSession(
		fImpl->fSession->NetworkSession());
	handler->Cancel(id);
#endif
}


float
BWebView::ZoomLevel() const
{
	return fImpl->fZoom;
}


void
BWebView::Cut()
{
	if (fImpl->fBridge == NULL)
		return;

	// Mirror the selection into BClipboard before WebKit deletes
	// it: WPE WebKit never touches the system clipboard. The
	// callback runs on the GLib thread, ahead of the queued Cut.
	WebKitBridge* bridge = fImpl->fBridge;
	ClipboardDragDrop* clipboard = fImpl->fClipboard;
	bridge->GetSelectedText([bridge, clipboard](const std::string& text) {
		if (clipboard != NULL && !text.empty())
			clipboard->SetClipboardText(text);
		bridge->Cut();
	});
}


void
BWebView::Copy()
{
	if (fImpl->fBridge == NULL)
		return;

	WebKitBridge* bridge = fImpl->fBridge;
	ClipboardDragDrop* clipboard = fImpl->fClipboard;
	bridge->GetSelectedText([bridge, clipboard](const std::string& text) {
		if (clipboard != NULL && !text.empty())
			clipboard->SetClipboardText(text);
		bridge->Copy();
	});
}


void
BWebView::Paste()
{
	if (fImpl->fBridge == NULL)
		return;

	// BClipboard is the source of truth: hand its text to the
	// caret. An empty clipboard falls back to WebKit's own paste.
	std::string text;
	if (fImpl->fClipboard != NULL)
		text = fImpl->fClipboard->GetClipboardText();
	if (text.empty())
		fImpl->fBridge->Paste();
	else
		fImpl->fBridge->PasteText(text);
}


void
BWebView::SelectAll()
{
	if (fImpl->fBridge == NULL)
		return;
	fImpl->fBridge->SelectAll();
}


void
BWebView::DownloadURI(const char* uri, const char* destination)
{
	if (fImpl->fBridge == NULL || uri == NULL)
		return;
	fImpl->fBridge->DownloadURI(uri,
		destination != NULL ? destination : "");
}


void
BWebView::AddUserScript(const char* javascript, bool atDocumentStart)
{
#ifdef HAS_WPE
	if (javascript == NULL)
		return;

	// One entry per script content: re-applying settings re-adds the
	// same search template and it must not pile up.
	bool found = false;
	for (auto& script : fImpl->fUserScripts) {
		if (script.first == javascript) {
			script.second = atDocumentStart;
			found = true;
			break;
		}
	}
	if (!found) {
		fImpl->fUserScripts.push_back(
			std::make_pair(std::string(javascript), atDocumentStart));
	}
	if (fImpl->fBridge == NULL)
		return;
	fImpl->fBridge->AddUserScript(javascript, atDocumentStart);
#endif
}


void
BWebView::AddUserStyleSheet(const char* css)
{
#ifdef HAS_WPE
	if (fImpl->fBridge == NULL || css == NULL)
		return;
	fImpl->fBridge->AddUserStyleSheet(css);
#endif
}


void
BWebView::SetLocalSchemeDirectory(const char* scheme, const char* path)
{
#ifdef HAS_WPE
	SetUriSchemeDirectory(scheme, path);
#endif
}


void
BWebView::SetExtensions(BWebExtensions* extensions)
{
	fImpl->fExtensions = extensions;
#ifdef HAS_WPE
	if (fImpl->fBridge != NULL && extensions != NULL) {
		fImpl->fBridge->SetGMExtensions(extensions);
		fImpl->ApplyExtensionsForURL(fImpl->fCurrentURL.String());
	}
#endif
}


int32
BWebView::BlockedRequestCount() const
{
#ifdef HAS_WPE
	if (fImpl->fBridge != NULL)
		return fImpl->fBridge->BlockedCount();
#endif
	return 0;
}


void
BWebView::NotifyFullScreen(bool entered)
{
	if (fImpl->fBridge == NULL)
		return;

	// The size must reach WebKit before the transition is reported; a
	// pending settle timer would only repeat it.
	fImpl->fResizeGeneration++;
	sync_view_size(this, fImpl);
	if (entered)
		fImpl->fBridge->NotifyDidEnterFullscreen();
	else
		fImpl->fBridge->NotifyDidExitFullscreen();
}
#else // !HAS_WPE
void
BPrivate::SetWebViewProfile(BWebView*, web_profile) {}
void
BPrivate::SetWebViewNavigationFilter(BWebView*, web_navigation_filter) {}
// NetPlus calls these regardless of the backend; the stub has no bridge
// to record against, so keep the calls linkable and answer like a view
// with no document: empty initial URL, default TLS state, no-op clear.
void
BPrivate::SetWebViewInitialURL(BWebView*, const char*) {}
void
BPrivate::SetWebViewPermissionHandler(BWebView*, web_permission_handler) {}
void
BPrivate::GetWebViewTLSInfo(BWebView*, WebTLSInfo* info)
{
	if (info != NULL)
		*info = WebTLSInfo();
}
void
BPrivate::ClearWebViewWebsiteData(BWebView*, const char*) {}
void
BWebView::SetDefaultProfileDir(const char*) {}
void
BWebView::SetDownloadTarget(const BMessenger&) {}
void
BWebView::SetSession(const char*, bool) {}
void
BWebView::ClearDefaultProfileData() {}
void
BWebView::SetBlockedDomains(const char*) {}
void
BWebView::SetExtensions(BWebExtensions*) {}
int32
BWebView::BlockedRequestCount() const { return 0; }
void
BWebView::SetJavaScriptEnabled(bool) {}
void
BWebView::SetImagesEnabled(bool) {}
void
BWebView::SetUserAgentSuffix(const char*) {}
void
BWebView::SetZoomLevel(float) {}
void
BWebView::SetAutoplayPolicy(web_autoplay_policy) {}
void
BWebView::SetDownloadDirectory(const char*) {}
void
BWebView::SetAskDownloadLocation(bool) {}
void
BWebView::CancelDownload(uint64) {}
float
BWebView::ZoomLevel() const { return 1.0f; }
void
BWebView::Cut() {}
void
BWebView::Copy() {}
void
BWebView::Paste() {}
void
BWebView::SelectAll() {}
void
BWebView::DownloadURI(const char*, const char*) {}
void
BWebView::AddUserScript(const char*, bool) {}
void
BWebView::AddUserStyleSheet(const char*) {}
void
BWebView::NotifyFullScreen(bool) {}
#endif


void
BWebView::AddScriptMessageHandler(const char* name)
{
	if (name == NULL || name[0] == '\0')
		return;

	fImpl->fScriptMessageHandlers.push_back(std::string(name));

#ifdef HAS_WPE
	if (fImpl->fBridge != NULL && fImpl->fBridge->IsValid()) {
		std::string handlerName(name);
		fImpl->fBridge->RegisterScriptMessageHandler(handlerName,
			[this, handlerName](const std::string& body) {
				if (!fTarget.IsValid())
					return;
				BMessage msg(B_WEB_SCRIPT_MESSAGE);
				msg.AddString(B_WEB_HANDLER_FIELD,
					handlerName.c_str());
				msg.AddString(B_WEB_BODY_FIELD, body.c_str());
				fTarget.SendMessage(&msg);
			});
	}
#endif
}


void
BWebView::EvaluateJavaScript(const char* javascript,
	const BMessenger& replyTarget, uint32 replyWhat)
{
	if (javascript == NULL)
		return;

#ifdef HAS_WPE
	if (fImpl->fBridge != NULL && fImpl->fBridge->IsValid()) {
		fImpl->fBridge->EvaluateJS(std::string(javascript),
			[replyTarget, replyWhat](const std::string& result,
				bool /*failed*/) {
				if (!replyTarget.IsValid())
					return;
				BMessage msg(replyWhat);
				msg.AddString(B_WEB_SCRIPT_RESULT_FIELD,
					result.c_str());
				replyTarget.SendMessage(&msg);
			});
		return;
	}
#endif

	if (replyTarget.IsValid()) {
		BMessage msg(replyWhat);
		msg.AddString(B_WEB_SCRIPT_RESULT_FIELD, "");
		replyTarget.SendMessage(&msg);
	}
}
