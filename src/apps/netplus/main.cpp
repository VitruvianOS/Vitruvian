/*
 * Copyright 2026, VitruvianOS Project.
 * Distributed under the terms of the LGPL License.
 */


#include "DeskbarEntry.h"
#include "InstalledAppStore.h"
#include "DownloadsWindow.h"
#include "MainWindow.h"
#include "NetPlusApp.h"
#include "NetPlusMessages.h"

#include <Alert.h>
#include <Entry.h>
#include <Messenger.h>
#include <Path.h>
#include <Screen.h>
#include <String.h>

#include <web/UrlNormalize.h>
#include <web/WebDefs.h>
#include <web/WebExtensions.h>
#include <web/WebView.h>
#include <web/WebBookmarks.h>
#include <web/WebSettings.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>


static const float kWindowWidth = 1000;
static const float kWindowHeight = 700;
static const float kCascadeX = 60;
static const float kCascadeY = 45;
#include <unistd.h>


static const char* kSettingsFileName = "settings";
static const char* kBookmarksFileName = "bookmarks.html";
static const char* kLastURLKey = "last_session_url";
static const char* kPackagedExtensionsDir = "/system/data/netplus/extensions";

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


static std::string
_BaseName(const std::string& path)
{
	size_t slash = path.rfind('/');
	if (slash == std::string::npos)
		return path;
	return path.substr(slash + 1);
}


static bool
_LookupInstalled(const char* entryName, InstalledApp* into)
{
	BPath root;
	DeskbarEntry::WebAppStorePath(&root);
	InstalledAppStore store(root.Path());
	int32_t index = store.IndexOfEntryName(entryName);
	if (index < 0)
		return false;
	*into = store.At(index);
	return true;
}


NetPlusApp::NetPlusApp()
	:
	BApplication("application/x-vnd.vos-NetPlus"),
	fSettings(new BWebSettings()),
	fBookmarks(new BWebBookmarks()),
	fExtensions(new BWebExtensions()),
	fWindowCount(0)
{
}


NetPlusApp::~NetPlusApp()
{
	delete fExtensions;
	delete fBookmarks;
	delete fSettings;
}


/* static */
BWebExtensions*
NetPlusApp::Extensions()
{
	return static_cast<NetPlusApp*>(be_app)->fExtensions;
}


/* static */
BWebSettings*
NetPlusApp::Settings()
{
	return static_cast<NetPlusApp*>(be_app)->fSettings;
}


/* static */
BWebBookmarks*
NetPlusApp::Bookmarks()
{
	return static_cast<NetPlusApp*>(be_app)->fBookmarks;
}


/* static */
const char*
NetPlusApp::SettingsDir()
{
	static BString dir;
	if (dir.IsEmpty()) {
		const char* home = getenv("HOME");
		dir << (home != NULL ? home : "/tmp")
			<< "/config/settings/NetPlus";
	}
	return dir.String();
}


/* static */
const char*
NetPlusApp::SearchTemplateFor(const char* engine)
{
	if (engine == NULL)
		return kWebSearchDuckDuckGo;
	if (strcmp(engine, "Startpage") == 0)
		return kWebSearchStartpage;
	if (strcmp(engine, "Brave Search") == 0)
		return kWebSearchBrave;
	if (strcmp(engine, "Google") == 0)
		return kWebSearchGoogle;
	if (strcmp(engine, "Bing") == 0)
		return kWebSearchBing;
	if (strcmp(engine, "Wikipedia") == 0)
		return kWebSearchWikipedia;
	// Custom and unknown engines use the stored template.
	return NULL;
}


void
NetPlusApp::_CreateDirs()
{
	namespace fs = std::filesystem;
	std::error_code ec;
	fs::create_directories(std::string(SettingsDir()) + "/profile", ec);
	fs::create_directories(std::string(SettingsDir()) + "/extensions", ec);
}


void
NetPlusApp::_LoadSettings()
{
	BString path(SettingsDir());
	path << "/" << kSettingsFileName;
	fSettings->Load(path.String());

	BWebView::SetDefaultProfileDir(
		(std::string(SettingsDir()) + "/profile").c_str());
}


void
NetPlusApp::_LoadBookmarks()
{
	BString path(SettingsDir());
	path << "/" << kBookmarksFileName;
	fBookmarks->Load(path.String());
}


void
NetPlusApp::ArgvReceived(int32 argc, char** argv)
{
	for (int32 i = 1; i < argc; i++) {
		if (strncmp(argv[i], "--pwa=", 6) == 0) {
			InstalledApp app;
			if (_LookupInstalled(argv[i] + 6, &app)) {
				fPwa.installed = true;
				fPwa.id = app.id;
				fPwa.name = app.name;
				fPwa.startUrl = app.startUrl;
				fPwa.display = app.display;
				fPwa.iconPath = app.iconPath;
			}
			continue;
		}
		if (argv[i][0] == '-')
			continue;
		// A link opened while running (e.g. /bin/open) gets a window.
		if (fReady)
			OpenWindow(argv[i], fSettings->PrivateBrowsing());
		else
			fStartupURLs.Add(argv[i]);
	}
}


void
NetPlusApp::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case B_WEB_DOWNLOAD_STARTED:
		case B_WEB_DOWNLOAD_PROGRESS:
		case B_WEB_DOWNLOAD_FINISHED:
		case B_WEB_DOWNLOAD_FAILED:
			DownloadsWindow::HandleDownloadMessage(message, NULL);
			break;

		case B_WEB_EXTENSIONS_CHANGED:
			BroadcastExtensionsChanged();
			break;

		default:
			BApplication::MessageReceived(message);
			break;
	}
}


void
NetPlusApp::RefsReceived(BMessage* message)
{
	// The Deskbar entry launches by refs: the symlink's name is the
	// installed app's name.
	entry_ref ref;
	if (message->FindRef("refs", &ref) != B_OK)
		return;

	InstalledApp app;
	if (!_LookupInstalled(ref.name, &app)) {
		// A document (an .html file): open it as a file URL. Resolve a
		// link so the page's relative resources load from its real folder.
		BEntry entry(&ref, true);
		BPath path(&entry);
		if (path.InitCheck() != B_OK)
			return;
		BString url("file://");
		url << path.Path();
		if (fReady)
			OpenWindow(url.String(), fSettings->PrivateBrowsing());
		else
			fStartupURLs.Add(url);
		return;
	}

	fPwa.installed = true;
	fPwa.id = app.id;
	fPwa.name = app.name;
	fPwa.startUrl = app.startUrl;
	fPwa.display = app.display;
	fPwa.iconPath = app.iconPath;

	// Launch refs land before ReadyToRun; only a second launch while
	// running needs its own window here.
	if (fReady)
		OpenWindow(fPwa.startUrl.c_str(), false, &fPwa);
}


void
NetPlusApp::ReadyToRun()
{
	_CreateDirs();
	_LoadSettings();
	_LoadBookmarks();

	// Packaged extensions first, then the user's own; the state file
	// next to them keeps the enable and per-site settings.
	BString extensionsDir(SettingsDir());
	extensionsDir << "/extensions";
	BString extensionsState(SettingsDir());
	extensionsState << "/extensions.state";
	fExtensions->Load(kPackagedExtensionsDir, extensionsDir.String(),
		extensionsState.String());
	fExtensions->SetTarget(BMessenger(this));

	// Every window shares one profile session: route its download
	// events through the app so they arrive once, not once per window.
	BWebView::SetDownloadTarget(BMessenger(this));

	if (!fPwa.installed) {
		// A menu symlink launch delivers argv[0] as the link path.
		InstalledApp app;
		std::string base = _BaseName(_SelfPath());
		if (!base.empty() && _LookupInstalled(base.c_str(), &app)) {
			fPwa.installed = true;
			fPwa.id = app.id;
			fPwa.name = app.name;
			fPwa.startUrl = app.startUrl;
			fPwa.display = app.display;
			fPwa.iconPath = app.iconPath;
		}
	}

	fReady = true;
	if (fPwa.installed) {
		OpenWindow(fPwa.startUrl.c_str(), false, &fPwa);
		return;
	}

	int32 count = fStartupURLs.CountStrings();
	if (count > 0) {
		// Several URLs cascade as one group centred on screen, the last
		// one in front; tabs and toolbars of the others stay visible.
		BRect screen = BScreen().Frame();
		float width = kWindowWidth + (count - 1) * kCascadeX;
		float height = kWindowHeight + (count - 1) * kCascadeY;
		BPoint where(std::max(screen.left + 8, screen.left
				+ (screen.Width() - width) / 2),
			std::max(screen.top + 32, screen.top
				+ (screen.Height() - height) / 2));
		for (int32 i = 0; i < count; i++) {
			OpenWindow(fStartupURLs.StringAt(i).String(),
				fSettings->PrivateBrowsing(), NULL, count > 1 ? &where : NULL);
			where += BPoint(kCascadeX, kCascadeY);
		}
		return;
	}

	const char* url = "";
	BString restoreURL;
	if (url[0] == '\0' && fSettings->RestoreSession()) {
		auto it = fSettings->Values().find(kLastURLKey);
		if (it != fSettings->Values().end() && !it->second.empty())
			restoreURL = it->second.c_str();
		url = restoreURL.String();
	}

	OpenWindow(url, fSettings->PrivateBrowsing());
}


void
NetPlusApp::OpenWindow(const char* url, bool privateWindow,
	const PwaLaunchInfo* pwa, const BPoint* where)
{
	BRect frame(0, 0, kWindowWidth, kWindowHeight);
	if (where != NULL)
		frame.OffsetTo(*where);
	else {
		int32 step = fWindowCount % 8;
		frame.OffsetTo(100 + step * kCascadeX, 100 + step * kCascadeY);
	}
	MainWindow* window = new MainWindow(frame, url, privateWindow, pwa);
	if (fWindowCount == 0 && pwa == NULL && where == NULL)
		window->CenterOnScreen();
	fWindowCount++;
	window->Show();
}


void
NetPlusApp::WindowClosed(MainWindow* window)
{
	(void)window;
	fWindowCount--;
	if (fWindowCount <= 0)
		be_app->PostMessage(B_QUIT_REQUESTED);
}


int32_t
NetPlusApp::CountBrowserWindows() const
{
	int32_t count = 0;
	for (int32 i = 0; i < CountWindows(); i++) {
		BWindow* window = WindowAt(i);
		if (window != NULL && dynamic_cast<MainWindow*>(window) != NULL)
			count++;
	}
	return count;
}


const char*
NetPlusApp::BrowserWindowURLAt(int32_t index) const
{
	int32_t current = 0;
	for (int32 i = 0; i < CountWindows(); i++) {
		BWindow* window = WindowAt(i);
		if (window == NULL)
			continue;
		MainWindow* main = dynamic_cast<MainWindow*>(window);
		if (main == NULL || current++ != index)
			continue;
		return main->CurrentURL();
	}
	return "";
}


const char*
NetPlusApp::BrowserWindowTitleAt(int32_t index) const
{
	int32_t current = 0;
	for (int32 i = 0; i < CountWindows(); i++) {
		BWindow* window = WindowAt(i);
		if (window == NULL)
			continue;
		MainWindow* main = dynamic_cast<MainWindow*>(window);
		if (main == NULL || current++ != index)
			continue;
		return main->CurrentTitle();
	}
	return "";
}


void
NetPlusApp::BroadcastSettingsChanged()
{
	for (int32 i = 0; i < CountWindows(); i++) {
		BWindow* window = WindowAt(i);
		if (window != NULL)
			window->PostMessage(MSG_SETTINGS_CHANGED);
	}
}


void
NetPlusApp::BroadcastBookmarksChanged()
{
	for (int32 i = 0; i < CountWindows(); i++) {
		BWindow* window = WindowAt(i);
		if (window != NULL)
			window->PostMessage(MSG_BOOKMARKS_CHANGED);
	}
}


void
NetPlusApp::BroadcastExtensionsChanged()
{
	for (int32 i = 0; i < CountWindows(); i++) {
		BWindow* window = WindowAt(i);
		if (window != NULL)
			window->PostMessage(MSG_EXTENSIONS_CHANGED);
	}
}


int
main(int /*argc*/, char** /*argv*/)
{
	NetPlusApp app;
	app.Run();
	return 0;
}
