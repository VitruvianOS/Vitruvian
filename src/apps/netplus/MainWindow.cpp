/*
 * Copyright 2026, VitruvianOS Project.
 * Distributed under the terms of the LGPL License.
 */


#include "DownloadsWindow.h"
#include "DeskbarEntry.h"
#include "ExtensionsWindow.h"
#include "MainWindow.h"
#include "NetPlusApp.h"
#include "NetPlusMessages.h"
#include "SettingsWindow.h"
#include "PanelMenu.h"
#include "PanelMenuModel.h"
#include "StatusBarView.h"
#include "ToolbarView.h"
#include "UrlBarView.h"
#include "UrlInput.h"

#include <Catalog.h>
#include <WebDefs.h>
#include <WebExtensions.h>
#include <WebView.h>
#include <private/web/WebPermissions.h>
#include <private/web/WebProfile.h>
#include <private/web/WebSecurity.h>
#include <private/web/WebSiteData.h>
#include <WebBookmarks.h>
#include <WebSettings.h>
#include <UrlNormalize.h>

#include <Alert.h>
#include <Application.h>
#include <Bitmap.h>
#include <BitmapStream.h>
#include <Button.h>
#include <Clipboard.h>
#include <DataIO.h>
#include <Entry.h>
#include <Invoker.h>
#include <LayoutBuilder.h>
#include <MenuItem.h>
#include <Messenger.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <Rect.h>
#include <Roster.h>
#include <Screen.h>
#include <String.h>
#include <TextView.h>
#include <TranslatorFormats.h>
#include <TranslatorRoster.h>
#include <View.h>
#include <Window.h>

#include <algorithm>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <string>
#include <vector>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "MainWindow"

// Built-in start page until the homepage becomes a setting.
static const char* kHomePage = "vos-about:";

// The handler name the install script posts to.
static const char* kInstallHandler = "netplus";

// Discovers <link rel="manifest"> after each document loads, fetches
// the manifest and posts it back; also exposes the icon fetch used
// at install time.
// Engine-side fetch keeps cookies and the proxy.
static const char* kInstallScript = (
	"(function() {"
	" var post = function(obj) {"
	"  try {"
	"   window.webkit.messageHandlers.netplus.postMessage("
	"    JSON.stringify(obj));"
	"  } catch (e) {}"
	" };"
	" var report = function() {"
	"  var link = document.querySelector('link[rel=\"manifest\"]');"
	"  if (link == null || !link.href)"
	"   return;"
	"  fetch(link.href, { credentials: 'include' })"
	"   .then(function(r) { return r.text(); })"
	"   .then(function(t) {"
	"    post({ handler: 'netplus-manifest', url: link.href,"
	"     page: location.href, text: t });"
	"   }).catch(function() {});"
	" };"
	" window.__netplusFetchIcon = function(url, kind) {"
	"  fetch(url, { credentials: 'include' })"
	"   .then(function(r) { return r.arrayBuffer(); })"
	"   .then(function(b) {"
	"    var bytes = new Uint8Array(b);"
	"    var s = '';"
	"    for (var i = 0; i < bytes.length; i++)"
	"     s += String.fromCharCode(bytes[i]);"
	"    post({ handler: 'netplus-icon', url: url,"
	"     kind: kind || 'page', data: btoa(s) });"
	"   }).catch(function() {"
	"    post({ handler: 'netplus-icon', url: url,"
	"     kind: kind || 'page', data: '' });"
	"   });"
	"  return true;"
	" };"
	" if (document.readyState === 'loading')"
	"  document.addEventListener('DOMContentLoaded', report);"
	" else"
	"  report();"
	"})();"
);

// Image documents only: the reply carries "widthxheight" so the
// window can fit itself, and the leftover space gets a neutral
// look while we are at it. Runs in the page's world: declare no
// globals, a page may own the names.
static const char* kImageFitScript = (
	"(function() {"
	" var type = document.contentType || '';"
	" if (type.indexOf('image/') !== 0)"
	"  return '';"
	" var img = document.querySelector('img');"
	" if (img == null || !img.naturalWidth)"
	"  return '';"
	" if (document.getElementById('netplus-image-fit') == null) {"
	"  var style = document.createElement('style');"
	"  style.id = 'netplus-image-fit';"
	"  style.textContent = 'html,body{height:100%;margin:0;}'"
	"   + 'body{background:#2b2b2b;display:flex;align-items:center;'"
	"   + 'justify-content:center;}'"
	"   + 'img{max-width:100%;max-height:100%;}';"
	"  (document.head || document.documentElement).appendChild(style);"
	" }"
	" return img.naturalWidth + 'x' + img.naturalHeight;"
	"})()"
);

// The image fit keeps this much screen edge around the window and
// never hands the page less room than this.
static const float kImageFitMargin = 40;
static const float kImageFitMinWidth = 400;
static const float kImageFitMinHeight = 300;


static std::string
_HostFromURL(const char* url)
{
	if (url == NULL)
		return std::string();
	std::string value(url);
	size_t schemeEnd = value.find("://");
	if (schemeEnd == std::string::npos)
		return std::string();
	size_t authStart = schemeEnd + 3;
	size_t pathStart = value.find('/', authStart);
	std::string authority = pathStart == std::string::npos
		? value.substr(authStart)
		: value.substr(authStart, pathStart - authStart);
	size_t at = authority.rfind('@');
	if (at != std::string::npos)
		authority = authority.substr(at + 1);
	size_t colon = authority.rfind(':');
	if (colon != std::string::npos)
		authority = authority.substr(0, colon);
	return authority;
}


// State for the field's identity slot.
static uint8
_SecurityStateFor(const char* url, const BPrivate::WebTLSInfo& tls,
	bool mixedContent)
{
	if (url != NULL) {
		if (strncmp(url, "http://", 7) == 0)
			return kUrlSecurityHttp;
		if (strncmp(url, "https://", 8) == 0) {
			if (tls.tlsError)
				return kUrlSecurityCertError;
			if (mixedContent)
				return kUrlSecurityMixed;
			return kUrlSecurityHttps;
		}
	}
	return kUrlSecurityLocal;
}


// Labels of the granted permission bits (bit 0 = notifications).
static std::vector<std::string>
_PermissionLabels(uint32_t bits)
{
	std::vector<std::string> labels;
	if ((bits & 1) != 0)
		labels.push_back(B_TRANSLATE("Notifications"));
	return labels;
}


// Image bytes decoded through the translation kit; NULL on failure.
static BBitmap*
_BitmapFromBytes(const std::vector<uint8_t>& bytes)
{
	BMemoryIO io(bytes.data(), bytes.size());
	BBitmapStream stream;
	if (BTranslatorRoster::Default()->Translate(&io, NULL, NULL, &stream,
		B_TRANSLATOR_BITMAP) != B_OK) {
		return NULL;
	}
	BBitmap* bitmap = NULL;
	stream.DetachBitmap(&bitmap);
	return bitmap;
}


static std::string
_SelfPath()
{
	char buffer[1024];
	ssize_t length = readlink("/proc/self/exe", buffer,
		sizeof(buffer) - 1);
	if (length <= 0)
		return std::string();
	buffer[length] = '\0';
	return std::string(buffer);
}


static BRect
_PwaFrame(const PwaLaunchInfo* pwa, BRect fallback)
{
	if (pwa == NULL || !pwa->installed || ManifestDisplayModeFor(
			pwa->display) != kManifestDisplayFullscreen)
		return fallback;

	BScreen screen(B_MAIN_SCREEN_ID);
	return screen.Frame();
}


static std::string
_PwaTitle(const PwaLaunchInfo* pwa)
{
	if (pwa != NULL && pwa->installed && !pwa->name.empty())
		return pwa->name;
	return std::string(B_TRANSLATE_SYSTEM_NAME("NetPlus"));
}


MainWindow::MainWindow(BRect frame, const char* url, bool privateWindow,
	const PwaLaunchInfo* pwa)
	:
	BWindow(_PwaFrame(pwa, frame), _PwaTitle(pwa).c_str(),
		B_TITLED_WINDOW, 0),
	fWebView(nullptr),
	fToolbar(nullptr),
	fStatusBar(nullptr),
	fPrivateWindow(privateWindow),
	fFullScreen(false),
	fSavedFrame(frame),
	fAppMenu(nullptr),
	fLastOrigin(frame.LeftTop()),
	fPwaMode(pwa != NULL && pwa->installed),
	fPwaDisplay(kManifestDisplayStandalone),
	fInstallPending(false),
	fStore(nullptr),
	fMixedContent(false)
{
	if (fPwaMode) {
		fPwa = *pwa;
		fPwaDisplay = ManifestDisplayModeFor(pwa->display);
		if (fPwaDisplay == kManifestDisplayFullscreen)
			SetLook(B_NO_BORDER_WINDOW_LOOK);
	}

	BRect viewRect(0, 0, Bounds().Width(), Bounds().Height());

	// The image fit backs off once the frame leaves this size.
	fExpectedSize = Bounds().Size();

	fWebView   = new BWebView(viewRect, "webview");
	fWebView->SetTarget(BMessenger(this));
	fWebView->AddUserScript(kInstallScript, false);
	fWebView->AddScriptMessageHandler(kInstallHandler);
	fWebView->SetExtensions(NetPlusApp::Extensions());

	// SetSession() must run before attach; the bridge refuses a later swap.
	BWebSettings* settings = NetPlusApp::Settings();
	fWebView->SetSession(NULL,
		fPrivateWindow || settings->PrivateBrowsing());
	const char* startup = (url != NULL && url[0] != '\0')
		? url : settings->Homepage();
	BPrivate::SetWebViewInitialURL(fWebView, startup);

	// The app decides and records every permission request; a
	// recorded grant is replayed without asking again.
	BPrivate::SetWebViewPermissionHandler(fWebView,
		[this](const char* origin, const char* type) -> bool {
			std::string host = _HostFromURL(origin);
			uint32_t bits = 0;
			std::map<std::string, uint32_t>::iterator it
				= fSitePermissions.find(host);
			if (it != fSitePermissions.end())
				bits = it->second;
			if ((bits & 1) != 0)
				return true;
			BString text(B_TRANSLATE("Allow notifications from %host%?"));
			text.ReplaceFirst("%host%", host.c_str());
			BAlert* alert = new BAlert(B_TRANSLATE("Notifications"),
				text.String(), B_TRANSLATE("Deny"), B_TRANSLATE("Allow"));
			bool allow = alert->Go() == 1;
			if (allow)
				fSitePermissions[host] = bits | 1;
			return allow;
		});

	if (!fPwaMode) {
		_AddShortcuts();

		fToolbar   = new ToolbarView(viewRect, &fHistory,
			NetPlusApp::Bookmarks());
		fStatusBar = new StatusBarView();

		BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
			.Add(fToolbar)
			.Add(fWebView, 1.0f);
		fWebView->AddChild(fStatusBar);
	} else if (fPwaDisplay == kManifestDisplayMinimalUi) {
		// minimal-ui keeps a back/reload strip and nothing else.
		BView* chrome = new BView(viewRect, "pwachrome", B_FOLLOW_NONE, 0);
		BButton* back = new BButton(B_TRANSLATE("Back"), new BMessage(MSG_NAV_BACK));
		BButton* reload
			= new BButton(B_TRANSLATE("Reload"), new BMessage(MSG_NAV_RELOAD));
		BLayoutBuilder::Group<>(chrome, B_HORIZONTAL, B_USE_SMALL_SPACING)
			.Add(back)
			.Add(reload)
			.AddGlue();
		BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
			.Add(chrome)
			.Add(fWebView, 1.0f);
	} else
		BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
			.Add(fWebView, 1.0f);

	_ApplySettings();

	fWebView->LoadURL(startup);
}


MainWindow::~MainWindow()
{
	if (fAppMenu != NULL) {
		fAppMenu->Quit();
		fAppMenu = nullptr;
	}
	delete fStore;
	fStore = nullptr;
}


InstalledAppStore&
MainWindow::_Store()
{
	if (fStore == NULL) {
		BPath root;
		// A failed path leaves the store root empty: Add() fails
		// cleanly instead of scattering records.
		DeskbarEntry::WebAppStorePath(&root);
		fStore = new InstalledAppStore(root.Path());
	}
	return *fStore;
}


void
MainWindow::_ApplySettings()
{
	BWebSettings* settings = NetPlusApp::Settings();

	if (fToolbar != NULL)
		fToolbar->SetSearchTemplate(_SearchTemplate());
	fWebView->SetJavaScriptEnabled(settings->JavaScriptEnabled());
	fWebView->SetImagesEnabled(settings->ImagesEnabled());

	const char* suffix = settings->UserAgentSuffix();
	fWebView->SetUserAgentSuffix(suffix != NULL ? suffix : "");

	const char* blocked = settings->BlockedDomains();
	fWebView->SetBlockedDomains(blocked != NULL ? blocked : "");

	fWebView->SetZoomLevel((float)settings->ZoomDefault());
	fWebView->SetAutoplayPolicy(
		(web_autoplay_policy)settings->AutoplayPolicy());

	const char* dir = settings->DownloadDir();
	fWebView->SetDownloadDirectory(dir);
	fWebView->SetAskDownloadLocation(settings->AskDownloadLocation());

	// The start page search box follows the configured engine. The
	// prefixed name keeps third-party pages clear of it.
	BString script("window.__netplusSearchTemplate = '");
	const char* templateURL = _SearchTemplate();
	for (const char* c = templateURL; *c != '\0'; c++) {
		// Control characters would end the JS string token early.
		if ((unsigned char)*c < 0x20 || *c == 0x7f)
			continue;
		if (*c == '\'' || *c == '\\')
			script << '\\';
		script << *c;
	}
	script << "';";
	fWebView->AddUserScript(script.String(), true);
}


const char*
MainWindow::_SearchTemplate() const
{
	BWebSettings* settings = NetPlusApp::Settings();
	const char* builtin
		= NetPlusApp::SearchTemplateFor(settings->SearchEngine());
	if (builtin != NULL)
		return builtin;
	return settings->SearchURLTemplate();
}


void
MainWindow::_OpenURL(const char* text)
{
	if (text == NULL || text[0] == '\0')
		return;

	std::string url = web_url_for_user_input(text, _SearchTemplate());
	if (url.empty())
		return;

	fWebView->LoadURL(url.c_str());
	if (fToolbar != NULL)
		fToolbar->SetLoading(true);
}


void
MainWindow::_UpdateNavState()
{
	if (fWebView == NULL)
		return;

	bool canBack = fWebView->CanGoBack();
	bool canForward = fWebView->CanGoForward();
	bool loading = fWebView->IsLoading();

	if (fToolbar != NULL) {
		fToolbar->SetCanGoBack(canBack);
		fToolbar->SetCanGoForward(canForward);
		fToolbar->SetLoading(loading);
	}
}


const char*
MainWindow::CurrentURL() const
{
	return fWebView != NULL ? fWebView->CurrentURL() : "";
}


const char*
MainWindow::CurrentTitle() const
{
	return fWebView != NULL ? fWebView->Title() : "";
}


void
MainWindow::_UpdateSiteState()
{
	if (fWebView == NULL)
		return;

	BPrivate::WebTLSInfo tls;
	BPrivate::GetWebViewTLSInfo(fWebView, &tls);

	const char* url = fWebView->CurrentURL();
	std::string host = _HostFromURL(url);
	uint32_t bits = 0;
	std::map<std::string, uint32_t>::const_iterator it
		= fSitePermissions.find(host);
	if (it != fSitePermissions.end())
		bits = it->second;

	if (fToolbar != NULL) {
		fToolbar->SetSecurityState(
			_SecurityStateFor(url, tls, fMixedContent));
		fToolbar->SetBookmarked(
			NetPlusApp::Bookmarks()->Contains(url));
		fToolbar->SetPermissionLabels(_PermissionLabels(bits));
	}
}


void
MainWindow::_AddShortcuts()
{
	AddShortcut('L', B_COMMAND_KEY, new BMessage(MSG_OPEN_LOCATION));
	AddShortcut('K', B_COMMAND_KEY, new BMessage(MSG_URL_SEARCH_MODE));
	AddShortcut('D', B_OPTION_KEY, new BMessage(MSG_OPEN_LOCATION));
	AddShortcut(B_F6_KEY, 0, new BMessage(MSG_OPEN_LOCATION));
	AddShortcut('N', B_COMMAND_KEY, new BMessage(MSG_OPEN_WINDOW));
	BMessage* privateWindow = new BMessage(MSG_OPEN_WINDOW);
	privateWindow->AddBool("private", true);
	AddShortcut('N', B_COMMAND_KEY | B_SHIFT_KEY, privateWindow);

	// No 'Q' here: a registered Ctrl+Q disables the kit's built-in quit.

	// Option+Q must target this window; cross-looper messages are not delivered.
	AddShortcut('Q', B_OPTION_KEY, new BMessage(B_QUIT_REQUESTED));

	AddShortcut(B_LEFT_ARROW, B_COMMAND_KEY, new BMessage(MSG_NAV_BACK));
	AddShortcut(B_RIGHT_ARROW, B_COMMAND_KEY, new BMessage(MSG_NAV_FORWARD));
	AddShortcut('R', B_COMMAND_KEY, new BMessage(MSG_NAV_RELOAD));
	AddShortcut('H', B_COMMAND_KEY, new BMessage(MSG_NAV_HOME));
	AddShortcut('D', B_COMMAND_KEY, new BMessage(MSG_BOOKMARK_ADD));
	AddShortcut('J', B_COMMAND_KEY, new BMessage(MSG_SHOW_DOWNLOADS));

	AddShortcut('X', B_COMMAND_KEY, new BMessage(B_WEB_EDIT_CUT));
	AddShortcut('C', B_COMMAND_KEY, new BMessage(B_WEB_EDIT_COPY));
	AddShortcut('V', B_COMMAND_KEY, new BMessage(B_WEB_EDIT_PASTE));
	AddShortcut('A', B_COMMAND_KEY, new BMessage(B_WEB_EDIT_SELECT_ALL));
}


void
MainWindow::_SetFullScreen(bool enter)
{
	if (enter == fFullScreen) {
		fWebView->NotifyFullScreen(enter);
		return;
	}

	if (enter) {
		fSavedFrame = Frame();
		fSavedLook = Look();
		GetSizeLimits(&fSavedLimits[0], &fSavedLimits[1], &fSavedLimits[2],
			&fSavedLimits[3]);
		if (fToolbar != NULL)
			fToolbar->Hide();
		if (fStatusBar != NULL)
			fStatusBar->SetStatusText(NULL);

		BRect screen = BScreen(this).Frame();
		SetLook(B_NO_BORDER_WINDOW_LOOK);
		SetSizeLimits(fSavedLimits[0], std::max(fSavedLimits[1],
			screen.Width()), fSavedLimits[2], std::max(fSavedLimits[3],
			screen.Height()));
		MoveTo(screen.left, screen.top);
		ResizeTo(screen.Width(), screen.Height());
	} else {
		SetLook(fSavedLook);
		SetSizeLimits(fSavedLimits[0], fSavedLimits[1], fSavedLimits[2],
			fSavedLimits[3]);
		MoveTo(fSavedFrame.left, fSavedFrame.top);
		ResizeTo(fSavedFrame.Width(), fSavedFrame.Height());
		if (fToolbar != NULL)
			fToolbar->Show();
	}
	fFullScreen = enter;

	// WebKit is told only once the view has its final size.
	Layout(true);
	Sync();
	fWebView->NotifyFullScreen(enter);
}


void
MainWindow::_FitWindowToImage(const char* size)
{
	// One document per window: the fit belongs to that single tab,
	// and only while the frame still sits at the size it opened
	// with. A hand on the resize handle ends it for good.
	if (fWebView == nullptr || fFullScreen
		|| Bounds().Size() != fExpectedSize)
		return;

	float imageWidth = 0;
	float imageHeight = 0;
	if (sscanf(size, "%fx%f", &imageWidth, &imageHeight) != 2
		|| imageWidth <= 0 || imageHeight <= 0)
		return;

	BRect screen = BScreen(this).Frame();
	BRect bounds = Bounds();
	BRect view = fWebView->Frame();

	// What the window holds but the page is chrome; the page gets
	// the image at the zoom it is laid out with, at least the
	// minimum room, at most the screen.
	float zoom = fWebView->ZoomLevel();
	float width = std::max(imageWidth * zoom, kImageFitMinWidth)
		+ bounds.Width() - view.Width();
	float height = std::max(imageHeight * zoom, kImageFitMinHeight)
		+ bounds.Height() - view.Height();
	width = std::min(width, screen.Width() - kImageFitMargin);
	height = std::min(height, screen.Height() - kImageFitMargin);

	// It grows down and right: pull the frame back onto the screen.
	BPoint origin = Frame().LeftTop();
	origin.x = std::min(std::max(origin.x, screen.left),
		screen.right - width);
	origin.y = std::min(std::max(origin.y, screen.top),
		screen.bottom - height);

	ResizeTo(width, height);
	MoveTo(origin);
	Layout(true);
	fExpectedSize = Bounds().Size();
}


bool
MainWindow::QuitRequested()
{
	// The downloads window may hold our view for cancel; clear it
	// before the view dies with the window.
	DownloadsWindow::DetachWebView(fWebView);

	BWebSettings* settings = NetPlusApp::Settings();
	if (settings->RestoreSession() && fWebView != NULL
		&& !fPrivateWindow && !settings->PrivateBrowsing()) {
		settings->SetValue("last_session_url", fWebView->CurrentURL());
		settings->Save();
	}

	static_cast<NetPlusApp*>(be_app)->WindowClosed(this);
	return true;
}


void
MainWindow::_AddHistory(const char* url)
{
	fHistory.Add(url);
}


void
MainWindow::FrameMoved(BPoint where)
{
	BWindow::FrameMoved(where);

	if (fToolbar)
		fToolbar->HideSuggestions();

	// Open panels stay anchored to their toolbar button.
	const BPoint delta = where - fLastOrigin;
	fLastOrigin = where;
	// Messengers, not the pointers: a closing panel may already be gone.
	BMessenger* panels[] = { &fAppMenuWindow };
	for (BMessenger* panel : panels) {
		BLooper* looper = NULL;
		if (panel->LockTargetWithTimeout(0) == B_OK
			&& panel->Target(&looper) != NULL) {
			BWindow* window = dynamic_cast<BWindow*>(looper);
			if (window != NULL)
				window->MoveBy(delta.x, delta.y);
			looper->Unlock();
		}
	}
}



void
MainWindow::WindowActivated(bool active)
{
	BWindow::WindowActivated(active);
	if (!active && fToolbar != NULL)
		fToolbar->HideSuggestions();
}


void
MainWindow::DispatchMessage(BMessage* message, BHandler* handler)
{
	if (message->what == B_MOUSE_DOWN && fToolbar != NULL)
		fToolbar->HideSuggestionsUnless(dynamic_cast<BView*>(handler));
	BWindow::DispatchMessage(message, handler);
}


void
MainWindow::_ShowDownloadsMenu(BPoint anchor, const BRect& toggle)
{
	if (fAppMenu != nullptr) {
		fAppMenu->PostMessage(B_QUIT_REQUESTED);
		return;
	}

	PanelMenuModel model;
	int32_t root = model.AddPage(B_TRANSLATE("Downloads"));
	int32 count = fDownloadsModel.Count();
	if (count == 0)
		model.AddActionRow(root, B_TRANSLATE("No downloads"),
			0, NULL, NULL, -1, false);
	// Newest first, the last five.
	for (int32 i = count - 1; i >= 0 && i >= count - 5; i--) {
		const DownloadRecord& item = fDownloadsModel.ItemAt(i);
		BString label(item.filename.c_str());
		switch (item.state) {
			case kDownloadStateActive:
				if (item.totalBytes > 0) {
					label << " (" << (int32)(item.receivedBytes * 100
						/ item.totalBytes) << "%)";
				} else
					label << " " << B_TRANSLATE("(downloading)");
				break;
			case kDownloadStateFailed:
				label << " " << B_TRANSLATE("(failed)");
				break;
			case kDownloadStateCancelled:
				label << " " << B_TRANSLATE("(cancelled)");
				break;
			default:
				break;
		}
		bool done = item.state == kDownloadStateFinished;
		model.AddActionRow(root, label.String(), MSG_DOWNLOAD_OPEN, NULL,
			item.destination.c_str(), -1, done);
	}
	model.AddSeparatorRow(root);
	model.AddActionRow(root, B_TRANSLATE("Show All Downloads"),
		MSG_SHOW_DOWNLOADS,
		"Ctrl+J");

	fAppMenu = new PanelMenu(model, BMessenger(this));
	fAppMenuWindow = BMessenger(fAppMenu);
	fAppMenu->Go(anchor, toggle);
}


void
MainWindow::_ShowAppMenu(BPoint anchor, const BRect& toggle)
{
	if (fAppMenu != nullptr) {
		fAppMenu->PostMessage(B_QUIT_REQUESTED);
		return;
	}

	// Firefox/Chrome panel layout: window actions on top, page
	// actions with zoom next, History drills into a sub-page, the
	// application entries sit at the bottom. The groups are told
	// apart by rules alone, and a page that would hold no row is
	// never offered.
	PanelMenuModel model;
	int32_t root = model.AddPage(B_TRANSLATE("Main menu"));

	model.AddActionRow(root, B_TRANSLATE("New Window"), MSG_PANEL_NEW_WINDOW,
		"Ctrl+N");
	model.AddActionRow(root, B_TRANSLATE("Open Location" B_UTF8_ELLIPSIS),
		MSG_OPEN_LOCATION, "Ctrl+L");
	model.AddActionRow(root, B_TRANSLATE("New Private Window"),
		MSG_PANEL_NEW_PRIVATE,
		"Ctrl+Shift+N");
	model.AddSeparatorRow(root);

	// Back and Forward only claim to act when the view can go
	// there; the model carries the disabled state.
	model.AddActionRow(root, B_TRANSLATE("Back"),
		MSG_NAV_BACK, "Ctrl+Left", NULL,
		-1, fWebView != NULL && fWebView->CanGoBack());
	model.AddActionRow(root, B_TRANSLATE("Forward"),
		MSG_NAV_FORWARD, "Ctrl+Right",
		NULL, -1, fWebView != NULL && fWebView->CanGoForward());
	model.AddActionRow(root, B_TRANSLATE("Reload"), MSG_NAV_RELOAD, "Ctrl+R");
	model.AddActionRow(root, B_TRANSLATE("Stop"), MSG_NAV_STOP);
	model.AddActionRow(root, B_TRANSLATE("Home"), MSG_NAV_HOME, "Ctrl+H");
	model.AddActionRow(root, B_TRANSLATE("Reader Mode"), MSG_READER_TOGGLE);
	model.AddSeparatorRow(root);

	model.AddActionRow(root, B_TRANSLATE("Zoom In"), MSG_ZOOM_IN, "Ctrl++");
	model.AddActionRow(root, B_TRANSLATE("Zoom Out"), MSG_ZOOM_OUT, "Ctrl+-");
	model.AddActionRow(root, B_TRANSLATE("Reset Zoom"),
		MSG_ZOOM_RESET, "Ctrl+0");
	model.AddSeparatorRow(root);


	// Nothing to drill into without history: drop the sub-page row
	// rather than show a page of nothing, and keep the rule above
	// doing the separating for the next group.
	const std::vector<std::string>& entries = fHistory.Entries();
	if (!entries.empty()) {
		int32_t history = model.AddPage(B_TRANSLATE("History"));
		model.AddSubPageRow(root, B_TRANSLATE("History"), history);
		for (size_t i = 0; i < entries.size(); i++) {
			model.AddActionRow(history, entries[i].c_str(),
				MSG_OPEN_URL, nullptr, entries[i].c_str());
		}
		model.AddSeparatorRow(root);
	}

	BWebBookmarks* bookmarks = NetPlusApp::Bookmarks();
	int32_t bookmarkPage = model.AddPage(B_TRANSLATE("Bookmarks"));
	model.AddSubPageRow(root, B_TRANSLATE("Bookmarks"), bookmarkPage);
	model.AddActionRow(bookmarkPage, B_TRANSLATE("Add Bookmark"),
		MSG_BOOKMARK_ADD,
		"Ctrl+D");
	if (bookmarks->Count() > 0) {
		// Same rule as History: the remove page only exists while
		// there is a bookmark to remove.
		int32_t removePage = model.AddPage(B_TRANSLATE("Remove Bookmark"));
		model.AddSubPageRow(bookmarkPage, B_TRANSLATE("Remove Bookmark"),
			removePage);
		model.AddSeparatorRow(bookmarkPage);
		for (int32 i = 0; i < bookmarks->Count(); i++) {
			model.AddActionRow(bookmarkPage, bookmarks->TitleAt(i),
				MSG_BOOKMARK_GO, NULL, bookmarks->URLAt(i));
			model.AddActionRow(removePage, bookmarks->TitleAt(i),
				MSG_BOOKMARK_REMOVE, NULL, bookmarks->URLAt(i));
		}
	}
	model.AddSeparatorRow(root);

	if (fManifest.IsValid()) {
		model.AddActionRow(root, B_TRANSLATE("Install as app"),
			MSG_INSTALL_APP);
		model.AddSeparatorRow(root);
	}

	// Extensions for the current site: each row flips the
	// disabled-on-this-site exception for that extension. Without a
	// single row the rule goes too, so no two groups end up touching.
	BWebExtensions* extensions = NetPlusApp::Extensions();
	std::string siteHost = _HostFromURL(fWebView != NULL
		? fWebView->CurrentURL() : NULL);
	if (extensions != NULL && !siteHost.empty()) {
		int32 rows = 0;
		std::vector<WebExtensionInfo> list = extensions->List();
		for (const auto& info : list) {
			if (!info.enabled || !info.available)
				continue;
			bool offHere = extensions->IsDisabledOnSite(
				info.id.c_str(), siteHost.c_str());
			BString label(info.name.c_str());
			label << " " << (offHere ? B_TRANSLATE("(off on this site)")
				: B_TRANSLATE("(on for this site)"));
			model.AddActionRow(root, label.String(),
				MSG_SITE_EXT_TOGGLE, NULL, info.id.c_str());
			rows++;
		}
		if (rows > 0)
			model.AddSeparatorRow(root);
	}

	model.AddActionRow(root, B_TRANSLATE("Downloads"),
		MSG_SHOW_DOWNLOADS, "Ctrl+J");
	model.AddActionRow(root, B_TRANSLATE("Extensions" B_UTF8_ELLIPSIS),
		MSG_SHOW_EXTENSIONS);
	model.AddActionRow(root, B_TRANSLATE("Settings" B_UTF8_ELLIPSIS),
		MSG_SHOW_SETTINGS);
	model.AddActionRow(root, B_TRANSLATE("About NetPlus"), B_ABOUT_REQUESTED);
	model.AddActionRow(root, B_TRANSLATE("Quit NetPlus"),
		B_QUIT_REQUESTED, "Ctrl+Q");

	fAppMenu = new PanelMenu(model, BMessenger(this));
	fAppMenuWindow = BMessenger(fAppMenu);
	fAppMenu->Go(anchor, toggle);
}


void
MainWindow::_HandleDownloadMessage(BMessage* message)
{
	uint64 id = 0;
	message->FindUInt64(B_WEB_DOWNLOAD_ID, &id);

	const char* name = "";
	const char* url = "";
	const char* destination = "";
	uint64 received = 0;
	uint64 total = 0;
	message->FindString(B_WEB_DOWNLOAD_FILENAME, &name);
	message->FindString(B_WEB_DOWNLOAD_URL, &url);
	message->FindString(B_WEB_DOWNLOAD_DESTINATION, &destination);
	message->FindUInt64(B_WEB_DOWNLOAD_RECEIVED, &received);
	message->FindUInt64(B_WEB_DOWNLOAD_TOTAL, &total);

	switch (message->what) {
		case B_WEB_DOWNLOAD_STARTED:
			fDownloadsModel.AddOrUpdate(id, name, url, destination,
				received, total);
			fDownloadsModel.MarkState(id, kDownloadStateActive);
			break;

		case B_WEB_DOWNLOAD_PROGRESS:
			fDownloadsModel.SetProgress(id, received, total);
			break;

		case B_WEB_DOWNLOAD_FINISHED:
		{
			int32 index = fDownloadsModel.IndexOf(id);
			uint64 size = index >= 0
				? fDownloadsModel.ItemAt(index).totalBytes : 0;
			fDownloadsModel.AddOrUpdate(id, name, url, destination,
				size, size);
			fDownloadsModel.MarkState(id, kDownloadStateFinished);
			break;
		}

		case B_WEB_DOWNLOAD_FAILED:
		{
			bool cancelled = false;
			message->FindBool(B_WEB_DOWNLOAD_CANCELLED, &cancelled);
			int32 index = fDownloadsModel.IndexOf(id);
			if (index < 0)
				fDownloadsModel.AddOrUpdate(id, name, url, "", 0, 0);
			fDownloadsModel.MarkState(id, cancelled
				? kDownloadStateCancelled : kDownloadStateFailed);
			break;
		}
	}

	_RefreshDownloadUI();
}


void
MainWindow::_RefreshDownloadUI()
{
	if (fToolbar != nullptr)
		fToolbar->SetDownloadsActive(fDownloadsModel.ActiveCount());
}


void
MainWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case B_ABOUT_REQUESTED:
		{
			BAlert* alert = new BAlert(B_TRANSLATE("About NetPlus"),
				B_TRANSLATE("NetPlus Browser 0.7\n"
				"WPE WebKit + V\\OS\n"
				"\nCopyright (c) Dario Casalinuovo"),
				B_TRANSLATE("OK"));
			alert->Go(nullptr);
			break;
		}

		case MSG_NAV_BACK:
			if (fWebView) fWebView->GoBack();
			break;

		case MSG_NAV_FORWARD:
			if (fWebView) fWebView->GoForward();
			break;

		case MSG_NAV_RELOAD:
			if (fWebView) fWebView->Reload();
			break;

		case MSG_NAV_STOP:
			if (fWebView) fWebView->Stop();
			break;

		case MSG_NAV_HOME:
			if (fWebView) {
				fWebView->LoadURL(NetPlusApp::Settings()->Homepage());
				if (fToolbar) fToolbar->SetLoading(true);
			}
			break;

		case MSG_OPEN_LOCATION:
			if (fToolbar) fToolbar->FocusURL();
			break;

		case MSG_URL_SEARCH_MODE:
			if (fToolbar) fToolbar->FocusURLSearch();
			break;

		case MSG_FOCUS_PAGE:
			if (fWebView) fWebView->MakeFocus(true);
			break;

		case MSG_HISTORY_REMOVE:
		{
			const char* url = nullptr;
			if (message->FindString("url", &url) == B_OK && url != nullptr)
				fHistory.Remove(url);
			break;
		}

		case MSG_OPEN_URL:
		{
			// The URL bar and the history rows both pass the final
			// URL in "url".
			const char* url = nullptr;
			if (message->FindString("url", &url) == B_OK)
				_OpenURL(url);
			break;
		}

		case MSG_OPEN_WINDOW:
		{
			const char* url = nullptr;
			bool priv = false;
			message->FindString("url", &url);
			message->FindBool("private", &priv);
			static_cast<NetPlusApp*>(be_app)->OpenWindow(url, priv);
			break;
		}

		case MSG_SWITCH_TO_WINDOW:
		{
			const char* url = nullptr;
			if (message->FindString("url", &url) != B_OK || url == nullptr)
				break;
			for (int32 i = 0; i < be_app->CountWindows(); i++) {
				BWindow* window = be_app->WindowAt(i);
				MainWindow* main = dynamic_cast<MainWindow*>(window);
				if (main != NULL && strcmp(main->CurrentURL(), url) == 0) {
					main->Activate(true);
					break;
				}
			}
			break;
		}

		case MSG_SHOW_SITE_INFO:
		{
			BPoint anchor;
			message->FindPoint("anchor", &anchor);

			BPrivate::WebTLSInfo tls;
			BPrivate::GetWebViewTLSInfo(fWebView, &tls);
			const char* url
				= fWebView != NULL ? fWebView->CurrentURL() : "";
			uint8 state = _SecurityStateFor(url, tls, fMixedContent);

			BString host;
			if (state == kUrlSecurityLocal)
				host = url;
			else
				host << _HostFromURL(url).c_str();

			BPopUpMenu menu("site info");
			BMenuItem* item = new BMenuItem(host.String(), NULL);
			item->SetEnabled(false);
			menu.AddItem(item);

			const char* connection = B_TRANSLATE("Local page");
			if (state == kUrlSecurityHttp)
				connection = B_TRANSLATE("Not encrypted (HTTP)");
			else if (state == kUrlSecurityHttps)
				connection = B_TRANSLATE("Encrypted (HTTPS)");
			else if (state == kUrlSecurityMixed)
				connection = B_TRANSLATE("Encrypted, with mixed content");
			else if (state == kUrlSecurityCertError)
				connection = B_TRANSLATE("Certificate problem");
			item = new BMenuItem(connection, NULL);
			item->SetEnabled(false);
			menu.AddItem(item);

			if (tls.hasCertificate) {
				BString issuer(B_TRANSLATE("Issuer: %issuer%"));
				issuer.ReplaceFirst("%issuer%", tls.issuerName.c_str());
				item = new BMenuItem(issuer.String(), NULL);
				item->SetEnabled(false);
				menu.AddItem(item);

				BString valid(B_TRANSLATE("Valid: %from% to %until%"));
				valid.ReplaceFirst("%from%", tls.validFrom.c_str());
				valid.ReplaceFirst("%until%", tls.validUntil.c_str());
				item = new BMenuItem(valid.String(), NULL);
				item->SetEnabled(false);
				menu.AddItem(item);
			}

			std::string pageHost = _HostFromURL(url);
			uint32_t bits = 0;
			std::map<std::string, uint32_t>::const_iterator it
				= fSitePermissions.find(pageHost);
			if (it != fSitePermissions.end())
				bits = it->second;

			std::vector<std::string> labels = _PermissionLabels(bits);
			for (size_t i = 0; i < labels.size(); i++) {
				BString label(B_TRANSLATE("Revoke %permission%"));
				label.ReplaceFirst("%permission%", labels[i].c_str());
				BMessage* revoke = new BMessage(MSG_SITE_REVOKE_PERM);
				revoke->AddString("permission", labels[i].c_str());
				menu.AddItem(new BMenuItem(label.String(), revoke));
			}

			menu.AddItem(new BMenuItem(B_TRANSLATE("Clear site data"),
				new BMessage(MSG_SITE_CLEAR_DATA)));
			menu.Go(anchor);
			break;
		}

		case MSG_SITE_REVOKE_PERM:
		{
			std::string host = _HostFromURL(
				fWebView != NULL ? fWebView->CurrentURL() : "");
			std::map<std::string, uint32_t>::iterator it
				= fSitePermissions.find(host);
			if (it != fSitePermissions.end()) {
				it->second &= ~(uint32_t)1;
				if (it->second == 0)
					fSitePermissions.erase(it);
			}
			_UpdateSiteState();
			break;
		}

		case MSG_SITE_CLEAR_DATA:
		{
			std::string host = _HostFromURL(
				fWebView != NULL ? fWebView->CurrentURL() : "");
			BPrivate::ClearWebViewWebsiteData(fWebView, host.c_str());
			fSitePermissions.erase(host);
			if (fWebView != NULL)
				fWebView->Reload();
			break;
		}

		case MSG_SETTINGS_CHANGED:
			// New windows pick the session policy up themselves;
			// the open view keeps its session but re-reads the
			// rest.
			_ApplySettings();
			break;

		case MSG_SHOW_DOWNLOADS:
			DownloadsWindow::ShowWindow(fWebView);
			break;

		case MSG_SHOW_SETTINGS:
			SettingsWindow::ShowWindow(Frame());
			break;

		case MSG_SHOW_EXTENSIONS:
			ExtensionsWindow::ShowWindow(Frame());
			break;

		case MSG_EXTENSIONS_CHANGED:
			// Same pointer, new contents: re-apply to the view.
			if (fWebView != NULL)
				fWebView->SetExtensions(NetPlusApp::Extensions());
			break;

		case MSG_SITE_EXT_TOGGLE:
		{
			// The panel carries the id in "url", the name every
			// other sender of this message uses.
			const char* id = NULL;
			BWebExtensions* extensions = NetPlusApp::Extensions();
			if (extensions == NULL || fWebView == NULL
				|| (message->FindString("url", &id) != B_OK
					&& message->FindString("id", &id) != B_OK))
				break;
			std::string host = _HostFromURL(fWebView->CurrentURL());
			if (host.empty())
				break;
			extensions->SetDisabledOnSite(id, host.c_str(),
				!extensions->IsDisabledOnSite(id, host.c_str()));
			break;
		}

		case MSG_READER_TOGGLE:
			// The reader userscript installs the toggle; a page
			// without it just ignores the call.
			if (fWebView != NULL)
				fWebView->EvaluateJavaScript(
					"if (typeof window.__netplusReader"
					"==='function')"
					" window.__netplusReader();",
					BMessenger(), 0);
			break;

		case MSG_BOOKMARK_ADD:
		{
			BWebBookmarks* bookmarks = NetPlusApp::Bookmarks();
			const char* url = fWebView ? fWebView->CurrentURL() : NULL;
			if (url == NULL || url[0] == '\0')
				break;
			const char* title = fWebView->Title();
			if (title == NULL || title[0] == '\0')
				title = url;
			bookmarks->Add(title, url);
			bookmarks->Save();
			static_cast<NetPlusApp*>(be_app)->BroadcastBookmarksChanged();
			break;
		}

		case MSG_BOOKMARK_GO:
		{
			const char* url = nullptr;
			if (message->FindString("url", &url) == B_OK && fWebView)
				_OpenURL(url);
			break;
		}

		case MSG_BOOKMARKS_CHANGED:
			_UpdateSiteState();
			break;

		case MSG_BOOKMARK_REMOVE:
		{
			const char* url = nullptr;
			if (message->FindString("url", &url) == B_OK) {
				BWebBookmarks* bookmarks = NetPlusApp::Bookmarks();
				bookmarks->Remove(url);
				bookmarks->Save();
				static_cast<NetPlusApp*>(be_app)
					->BroadcastBookmarksChanged();
			}
			break;
		}

		case B_WEB_EDIT_CUT:
		{
			BTextView* text = dynamic_cast<BTextView*>(CurrentFocus());
			if (text != NULL)
				text->Cut(be_clipboard);
			else if (fWebView)
				fWebView->Cut();
			break;
		}

		case B_WEB_EDIT_COPY:
		{
			BTextView* text = dynamic_cast<BTextView*>(CurrentFocus());
			if (text != NULL)
				text->Copy(be_clipboard);
			else if (fWebView)
				fWebView->Copy();
			break;
		}

		case B_WEB_EDIT_PASTE:
		{
			BTextView* text = dynamic_cast<BTextView*>(CurrentFocus());
			if (text != NULL)
				text->Paste(be_clipboard);
			else if (fWebView)
				fWebView->Paste();
			break;
		}

		case B_WEB_EDIT_SELECT_ALL:
		{
			BTextView* text = dynamic_cast<BTextView*>(CurrentFocus());
			if (text != NULL)
				text->SelectAll();
			else if (fWebView)
				fWebView->SelectAll();
			break;
		}

		case MSG_APP_MENU:
		{
			BPoint anchor;
			if (message->FindPoint("anchor", &anchor) != B_OK)
				break;
			// Absent from older senders; an empty rect simply never
			// matches a press and the panel tracks outside clicks
			// the way it always did.
			BRect toggle(0, 0, -1, -1);
			message->FindRect("toggle", &toggle);
			_ShowAppMenu(anchor, toggle);
			break;
		}

		case MSG_PANEL_CLOSED:
			fAppMenu = nullptr;
				// the panel deletes itself on quit
			break;

		case MSG_DOWNLOADS:
		{
			BPoint anchor;
			if (message->FindPoint("anchor", &anchor) != B_OK) {
				DownloadsWindow::ShowWindow(fWebView);
				break;
			}
			BRect toggle(0, 0, -1, -1);
			message->FindRect("toggle", &toggle);
			_ShowDownloadsMenu(anchor, toggle);
			break;
		}

		case MSG_DOWNLOAD_OPEN:
		{
			const char* path;
			entry_ref ref;
			if (message->FindString("url", &path) == B_OK
				&& get_ref_for_path(path, &ref) == B_OK)
				be_roster->Launch(&ref);
			break;
		}

		case MSG_PANEL_NEW_WINDOW:
		{
			const char* url = fWebView != nullptr
				? fWebView->CurrentURL() : nullptr;
			static_cast<NetPlusApp*>(be_app)->OpenWindow(
				(url != nullptr && url[0] != '\0') ? url : kHomePage,
				fPrivateWindow);
			break;
		}

		case MSG_PANEL_NEW_PRIVATE:
			static_cast<NetPlusApp*>(be_app)->OpenWindow(NULL, true);
			break;

		case MSG_ZOOM_IN:
		case MSG_ZOOM_OUT:
		case MSG_ZOOM_RESET:
		{
			if (fWebView == nullptr)
				break;
			float zoom = fWebView->ZoomLevel();
			if (message->what == MSG_ZOOM_RESET)
				zoom = 1.0f;
			else if (message->what == MSG_ZOOM_IN)
				zoom = std::min(zoom * 1.25f, 5.0f);
			else
				zoom = std::max(zoom / 1.25f, 0.2f);
			fWebView->SetZoomLevel(zoom);
			break;
		}

		case B_WEB_PAGE_TITLE_CHANGED:
		{
			const char* title = nullptr;
			if (message->FindString(B_WEB_TITLE_FIELD, &title) == B_OK
				&& title != nullptr && title[0] != '\0') {
				// Installed apps keep the manifest name in the title bar.
				if (!fPwaMode) {
					BString windowTitle(B_TRANSLATE("NetPlus - %title%"));
					windowTitle.ReplaceFirst("%title%", title);
					SetTitle(windowTitle.String());
				}
				fHistory.SetTitle(fWebView->CurrentURL(), title);
			}
			break;
		}

		case B_WEB_PAGE_URL_CHANGED:
		{
			const char* url = nullptr;
			if (message->FindString(B_WEB_URL_FIELD, &url) == B_OK
				&& url != nullptr) {
				if (fToolbar)    fToolbar->SetURL(url);
				_AddHistory(url);
			}
			_UpdateNavState();
			_UpdateSiteState();
			break;
		}

		case B_WEB_PAGE_PROGRESS_CHANGED:
		{
			double p = 0;
			if (message->FindDouble(B_WEB_PROGRESS_FIELD, &p) == B_OK) {
				if (fToolbar)  fToolbar->SetLoadProgress(p);
			}
			break;
		}

		case B_WEB_PAGE_LOAD_FINISHED:
			_UpdateNavState();
			_UpdateSiteState();
			if (fToolbar)  fToolbar->SetLoadProgress(-1);
			// The page's own icon, when it declares one. Runs in the page's
			// world: declare no globals, a page may own the names.
			fWebView->EvaluateJavaScript(
				"(function(){var e=document.querySelector("
				"'link[rel~=\"icon\"]');"
				"if(e&&typeof window.__netplusFetchIcon==='function')"
				"window.__netplusFetchIcon(e.href);})()", BMessenger(), 0);
			// An image document reports its size back; the reply
			// fits the window and carries the stylesheet.
			fWebView->EvaluateJavaScript(kImageFitScript,
				BMessenger(this), MSG_IMAGE_FIT_JS);
			break;

		case B_WEB_PAGE_LOAD_FAILED:
		{
			const char* err = nullptr;
			if (message->FindString(B_WEB_ERROR_FIELD, &err) == B_OK
				&& fStatusBar && err != nullptr)
				fStatusBar->SetStatusText(err);
			_UpdateNavState();
			if (fToolbar) fToolbar->SetLoadProgress(-1);
			break;
		}

		case B_WEB_PAGE_HOVER_CHANGED:
		{
			const char* link = nullptr;
			message->FindString(B_WEB_URL_FIELD, &link);
			if (fStatusBar != NULL) {
				if (link != nullptr && link[0] != '\0')
					fStatusBar->SetStatusText(link);
				else
					fStatusBar->SetStatusText(NULL);
			}
			break;
		}

		case B_WEB_PAGE_PROCESS_CRASHED:
			if (fStatusBar != NULL)
				fStatusBar->SetStatusText(
					B_TRANSLATE("The page crashed. Use Reload to try again."));
			_UpdateNavState();
			break;

		case B_WEB_PAGE_NEW_WINDOW:
		{
			const char* url = nullptr;
			if (message->FindString(B_WEB_URL_FIELD, &url) == B_OK)
				static_cast<NetPlusApp*>(be_app)->OpenWindow(url,
					false);
			break;
		}

		case B_WEB_PAGE_FULLSCREEN:
		{
			bool entered = false;
			message->FindBool(B_WEB_FULLSCREEN_FIELD, &entered);
			_SetFullScreen(entered);
			break;
		}

		case B_WEB_OPEN_LOCATION:
		{
			const char* url = nullptr;
			bool newWindow = false;
			message->FindString(B_WEB_URL_FIELD, &url);
			message->FindBool("new_window", &newWindow);
			if (url == nullptr || url[0] == '\0')
				break;
			if (newWindow)
				static_cast<NetPlusApp*>(be_app)->OpenWindow(url,
					false);
			else
				_OpenURL(url);
			break;
		}

		case B_WEB_DOWNLOAD_STARTED:
		case B_WEB_DOWNLOAD_PROGRESS:
		case B_WEB_DOWNLOAD_FINISHED:
		case B_WEB_DOWNLOAD_FAILED:
			DownloadsWindow::HandleDownloadMessage(message, fWebView);
			_HandleDownloadMessage(message);
			break;

		case B_WEB_SCRIPT_MESSAGE:
		{
			// B_WEB_HANDLER_FIELD carries the registered name
			// "netplus"; the posts name themselves in the body.
			const char* body = nullptr;
			if (message->FindString(B_WEB_BODY_FIELD, &body) != B_OK
				|| body == nullptr)
				break;
			size_t length = strlen(body);
			std::string handler;
			if (!ExtractJsonString(body, length, "handler", &handler))
				break;
			if (handler == "netplus-manifest")
				_HandleManifestMessage(message);
			else if (handler == "netplus-icon")
				_HandleIconMessage(message);
			break;
		}

		case MSG_INSTALL_APP:
			_StartInstall();
			break;

		case MSG_INSTALL_CONFIRM:
		{
			int32 which = -1;
			message->FindInt32("which", &which);
			if (which != 0 || fWebView == nullptr)
				break;

			// From here the confirmed manifest is frozen and the
			// icon reply may complete the install; a page cannot
			// install one on its own.
			fInstallPending = true;

			// Icon goes through the page's own fetch so cookies
			// and the proxy apply; the reply lands as a handler
			// message with the bytes in base64.
			const ManifestIcon* icon
				= PickBestIcon(fManifest, 512 * 512);
			if (icon == nullptr) {
				_FinishInstall(std::string());
				break;
			}
			std::string iconUrl = ResolveUrl(
				fManifestUrl.empty() ? fManifestPage : fManifestUrl,
				icon->src);
			if (iconUrl.empty()) {
				_FinishInstall(std::string());
				break;
			}
			std::string script =
				"if (typeof window.__netplusFetchIcon"
				"==='function')window.__netplusFetchIcon('";
			for (size_t i = 0; i < iconUrl.size(); i++) {
				char c = iconUrl[i];
				// Control characters would end the JS string
				// token early; the URL never legitimately has
				// them.
				if ((unsigned char)c < 0x20 || c == 0x7f)
					continue;
				if (c == '\'' || c == '\\')
					script.push_back('\\');
				script.push_back(c);
			}
			script.append("', 'install')");
			fWebView->EvaluateJavaScript(script.c_str(),
				BMessenger(this), MSG_ICON_FETCH_JS);
			break;
		}

		case MSG_ICON_FETCH_JS:
			// Trigger only; the bytes arrive via the handler.
			break;

		case MSG_IMAGE_FIT_JS:
		{
			const char* size = nullptr;
			if (message->FindString(B_WEB_SCRIPT_RESULT_FIELD,
					&size) == B_OK && size != nullptr)
				_FitWindowToImage(size);
			break;
		}

		default:
			BWindow::MessageReceived(message);
			break;
	}
}


void
MainWindow::_HandleManifestMessage(BMessage* message)
{
	const char* body = nullptr;
	if (message->FindString(B_WEB_BODY_FIELD, &body) != B_OK
		|| body == nullptr)
		return;

	size_t length = strlen(body);
	std::string url;
	std::string page;
	std::string text;
	if (!ExtractJsonString(body, length, "url", &url)
		|| !ExtractJsonString(body, length, "page", &page)
		|| !ExtractJsonString(body, length, "text", &text))
		return;

	WebAppManifest manifest;
	if (!manifest.Parse(text.c_str(), text.size()))
		return;
	// Nothing to install without a start_url to relaunch at.
	if (manifest.startUrl.empty())
		return;

	// A confirmed install keeps the manifest the user saw.
	if (fInstallPending)
		return;

	fManifest = manifest;
	fManifestUrl = url;
	fManifestPage = page;
}


void
MainWindow::_HandleIconMessage(BMessage* message)
{
	const char* body = nullptr;
	if (message->FindString(B_WEB_BODY_FIELD, &body) != B_OK
		|| body == nullptr)
		return;

	size_t length = strlen(body);
	std::string kind;
	ExtractJsonString(body, length, "kind", &kind);

	if (kind == "page") {
		// The page's own icon for the field.
		std::string data;
		if (ExtractJsonString(body, length, "data", &data) && !data.empty()) {
			std::vector<uint8_t> bytes;
			if (Base64Decode(data.c_str(), data.size(), &bytes)) {
				BBitmap* bitmap = _BitmapFromBytes(bytes);
				if (bitmap != NULL && fToolbar != NULL)
					fToolbar->SetPageIcon(bitmap);
			}
		}
		return;
	}

	// Install path: only the reply to a confirmed install's icon
	// fetch completes one; the page cannot start an install by
	// posting here.
	if (!fInstallPending)
		return;

	std::string data;
	if (!ExtractJsonString(body, length, "data", &data) || data.empty()) {
		// No icon this time; install still works, the entry just
		// carries NetPlus's icon.
		_FinishInstall(std::string());
		return;
	}

	std::vector<uint8_t> bytes;
	if (!Base64Decode(data.c_str(), data.size(), &bytes)
		|| bytes.empty()) {
		_FinishInstall(std::string());
		return;
	}

	// Cache the raw bytes as PNG: the Deskbar entry stamps the node
	// icon from this file, the record points at it afterwards.
	InstalledAppStore& store = _Store();
	if (store.Root().empty()) {
		_FinishInstall(std::string());
		return;
	}

	std::string id = InstalledAppStore::IDFromName(
		(fManifest.name.empty() ? fManifest.shortName : fManifest.name)
			.c_str());
	if (id.empty())
		id = "app";
	std::string iconPath = store.IconsDirectory() + "/" + id + ".png";
	FILE* file = fopen(iconPath.c_str(), "wb");
	if (file == NULL) {
		_FinishInstall(std::string());
		return;
	}
	fwrite(bytes.data(), 1, bytes.size(), file);
	fclose(file);
	_FinishInstall(iconPath);
}


void
MainWindow::_StartInstall()
{
	if (!fManifest.IsValid() || fManifest.startUrl.empty())
		return;

	std::string startUrl = ResolveUrl(
		fManifestUrl.empty() ? fManifestPage : fManifestUrl,
		fManifest.startUrl);
	std::string name = fManifest.name.empty() ? fManifest.shortName
		: fManifest.name;
	if (name.empty() || startUrl.empty())
		return;

	BString text(B_TRANSLATE("Install %name% as an app?\n\nStarts at: %url%"));
	text.ReplaceFirst("%name%", name.c_str());
	text.ReplaceFirst("%url%", startUrl.c_str());

	BAlert* alert = new BAlert(B_TRANSLATE("Install app"), text.String(),
		B_TRANSLATE("Install"), B_TRANSLATE("Cancel"), NULL, B_WIDTH_AS_USUAL,
		B_INFO_ALERT);
	alert->Go(new BInvoker(new BMessage(MSG_INSTALL_CONFIRM),
		BMessenger(this)));
}


void
MainWindow::_FinishInstall(const std::string& iconPath)
{
	// Terminal step of one install round.
	fInstallPending = false;

	std::string name = fManifest.name.empty() ? fManifest.shortName
		: fManifest.name;
	std::string startUrl = ResolveUrl(
		fManifestUrl.empty() ? fManifestPage : fManifestUrl,
		fManifest.startUrl);
	// The entry relaunches at this URL: web pages only.
	if (startUrl.rfind("http://", 0) != 0
		&& startUrl.rfind("https://", 0) != 0)
		return;
	if (name.empty() || startUrl.empty())
		return;

	InstalledApp record;
	record.id = InstalledAppStore::IDFromName(name.c_str());
	record.name = name;
	record.startUrl = startUrl;
	record.display = fManifest.display;
	record.manifestUrl = fManifestUrl;
	record.iconPath = iconPath;

	InstalledAppStore& store = _Store();
	if (!store.Add(record)) {
		fprintf(stderr, "NetPlus: could not write the app record\n");
		return;
	}

	// The id the store kept is the one the entry has to hand back.
	InstalledApp stored = record;
	int32_t storedIndex = store.IndexOfEntryName(name.c_str());
	if (storedIndex >= 0)
		stored = store.At(storedIndex);

	std::string self = _SelfPath();
	if (self.empty()) {
		fprintf(stderr, "NetPlus: could not resolve own path\n");
		return;
	}

	status_t error = DeskbarEntry::Create(name.c_str(),
		stored.id.c_str(), self.c_str(),
		iconPath.empty() ? NULL : iconPath.c_str());
	if (error != B_OK) {
		fprintf(stderr, "NetPlus: Deskbar entry failed: %ld\n",
			(long)error);
		return;
	}

	BString done(B_TRANSLATE("Installed %name%"));
	done.ReplaceFirst("%name%", name.c_str());
	BAlert* alert = new BAlert(B_TRANSLATE("Install app"), done.String(),
		B_TRANSLATE("OK"), NULL,
		NULL, B_WIDTH_AS_USUAL, B_INFO_ALERT);
	alert->Go();
}
