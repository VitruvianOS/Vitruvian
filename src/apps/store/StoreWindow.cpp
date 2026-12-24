/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "StoreWindow.h"
#include "StoreDefs.h"

#include <Alert.h>
#include <Application.h>
#include <Autolock.h>
#include <Locker.h>
#include <Looper.h>
#include <Catalog.h>
#include <Entry.h>
#include <Invoker.h>
#include <File.h>
#include <LayoutBuilder.h>
#include <Messenger.h>
#include <Path.h>
#include <Roster.h>
#include <FindDirectory.h>
#include <DataIO.h>
#include <Directory.h>
#include <Url.h>
#include <HttpRequest.h>
#include <HttpResult.h>
#include <UrlProtocolRoster.h>

#include <package/PackageInfo.h>

#include <web/WebView.h>
#include <web/WebDefs.h>
#include <private/web/WebProfile.h>
#include <private/web/WebNavigation.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace BPrivate::Network;

#include "PackageErrors.h"
#include "PackageWorker.h"
#include "PackageManagerDefs.h"
#include "ChangeSummaryWindow.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "StoreWindow"


static const char* kDataDirEnv = "STORE_DATA_DIR";
static const char* kDefaultDataDir = "/system/data/store";

// The app section's category filter: catalog category, shown label.
// Only the categories the catalog actually uses are listed.
static const struct {
	const char*	category;
	const char*	label;
} kAppCategories[] = {
	{ "Network", B_TRANSLATE_MARK("Internet") },
	{ "Graphics", B_TRANSLATE_MARK("Graphics") },
	{ "AudioVideo", B_TRANSLATE_MARK("Media") },
	{ "Game", B_TRANSLATE_MARK("Games") },
	{ "Office", B_TRANSLATE_MARK("Office") },
	{ "Development", B_TRANSLATE_MARK("Development") },
	{ "Utility", B_TRANSLATE_MARK("Utilities") },
	{ "System", B_TRANSLATE_MARK("System") },
	{ NULL, NULL }
};


static const int32 kPageSize = 60;

static const char* kCatalogURL = "https://store.v-os.dev/catalog.json";
static const char* kSiteURL = "https://store.v-os.dev";


static const char*
_categoryLabel(const BString& category)
{
	for (int32 i = 0; kAppCategories[i].category != NULL; i++) {
		if (category == kAppCategories[i].category)
			return B_TRANSLATE(kAppCategories[i].label);
	}
	return category.String();
}


//	#pragma mark - Local helpers


static BString
_jsonEscape(const BString& input)
{
	BString result;
	const char* p = input.String();
	for (; *p != '\0'; p++) {
		unsigned char c = (unsigned char)*p;
		switch (c) {
			case '"': result << "\\\""; break;
			case '\\': result << "\\\\"; break;
			case '\n': result << "\\n"; break;
			case '\r': result << "\\r"; break;
			case '\t': result << "\\t"; break;
			default:
				if (c < 0x20) {
					char buffer[8];
					snprintf(buffer, sizeof(buffer), "\\u%04x", c);
					result << buffer;
				} else if (c == 0xe2 && (unsigned char)p[1] == 0x80
					&& ((unsigned char)p[2] == 0xa8
						|| (unsigned char)p[2] == 0xa9)) {
					// U+2028/U+2029 end a line in older
					// JavaScript.
					result << ((unsigned char)p[2] == 0xa8
						? "\\u2028" : "\\u2029");
					p += 2;
				} else
					result << (char)c;
				break;
		}
	}
	return result;
}


static BString
_dataDir()
{
	const char* env = getenv(kDataDirEnv);
	if (env != NULL && env[0] != '\0')
		return BString(env);
	return BString(kDefaultDataDir);
}


// The store page is the inlined UI at its own base URL; while the
// "store" handler is live the view may show nothing else. Vetoed link
// clicks come back as B_WEB_PAGE_NEW_WINDOW and open in Net+.
static bool
_navigationAllowed(const char* url)
{
	return url != NULL
		&& (strcmp(url, "file:///") == 0
			|| strcmp(url, "about:blank") == 0
			// Kit error page after a web process crash; no script.
			|| strncmp(url, "vos-error:", 10) == 0);
}


enum {
	kCancelNone			= 0,
	kCancelAvailable	= 1,
	kCancelRequested	= 2
};


//	#pragma mark - Icons and installed state


// Reads the installed package names from the dpkg status file in one
// pass and hands them to the window.
static status_t
_InstalledThread(void* data)
{
	BMessage* request = (BMessage*)data;
	BMessenger target;
	request->FindMessenger("target", &target);
	int32 seq = 0;
	request->FindInt32("seq", &seq);
	delete request;

	std::set<std::string>* installed = new std::set<std::string>();
	FILE* file = fopen("/var/lib/dpkg/status", "r");
	if (file != NULL) {
		char* line = NULL;
		size_t capacity = 0;
		std::string name;
		ssize_t length;
		while ((length = getline(&line, &capacity, file)) >= 0) {
			while (length > 0 && (line[length - 1] == '\n'
					|| line[length - 1] == '\r')) {
				line[--length] = '\0';
			}
			if (length == 0)
				name.clear();
			else if (strncmp(line, "Package: ", 9) == 0)
				name = line + 9;
			else if (strncmp(line, "Status: ", 8) == 0 && !name.empty()
					&& length > 10
					&& strcmp(line + length - 10, " installed") == 0) {
				installed->insert(name);
			}
		}
		free(line);
		fclose(file);
	}

	// Menu launchers by .desktop file name, from vos-desktop-sync.
	std::map<std::string, std::string>* launchers
		= new std::map<std::string, std::string>();
	file = fopen("/var/lib/vos/desktop/manifest", "r");
	if (file != NULL) {
		char* line = NULL;
		size_t capacity = 0;
		while (getline(&line, &capacity, file) >= 0) {
			char* desktop = strchr(line, '\t');
			if (desktop == NULL)
				continue;
			*desktop++ = '\0';
			char* end = strchr(desktop, '\t');
			if (end != NULL)
				*end = '\0';
			const char* base = strrchr(desktop, '/');
			(*launchers)[base != NULL ? base + 1 : desktop] = line;
		}
		free(line);
		fclose(file);
	}

	BMessage reply(kStoreMsgInstalledLoaded);
	reply.AddPointer("set", installed);
	reply.AddPointer("launchers", launchers);
	reply.AddInt32("seq", seq);
	if (target.SendMessage(&reply) != B_OK) {
		delete installed;
		delete launchers;
	}
	return B_OK;
}


//	#pragma mark - StoreWindow


StoreWindow::StoreWindow(BRect frame, bool dryRun)
	:
	BWindow(frame, B_TRANSLATE("Store"), B_TITLED_WINDOW,
		B_AUTO_UPDATE_SIZE_LIMITS | B_QUIT_ON_WINDOW_CLOSE),
	fWebView(NULL),
	fWorker(NULL),
	fCatalog(),
	fSection("app"),
	fSelectedCategory("All"),
	fLimit(kPageSize),
	fStateSeq(0),
	fBusyPercent(-1),
	fBusyCancel(kCancelNone),
	fBusyInstall(true),
	fRepairing(false),
	fDryRun(dryRun)
{
	fWorker = new PackageWorker(BMessenger(this));
	fWorker->Run();

	fWebView = new BWebView(Bounds(), "store");
	BPrivate::SetWebViewProfile(fWebView, BPrivate::B_WEB_PROFILE_MINIMAL_CACHED);
	{
		// Own cookies and cache, apart from the browser's.
		BPath profile;
		if (find_directory(B_USER_SETTINGS_DIRECTORY, &profile, true) == B_OK
			&& profile.Append("Store/profile") == B_OK) {
			fWebView->SetSession(profile.Path(), false);
		} else
			fWebView->SetSession(NULL, true);
	}
	fWebView->SetTarget(BMessenger(this));
	fWebView->AddScriptMessageHandler("store");
	BPrivate::SetWebViewNavigationFilter(fWebView, &_navigationAllowed);

	BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
		.Add(fWebView);

	_LoadCatalog();
	_FetchCatalog();

	// Defer the page load until the window (and the web view's
	// bridge) is attached.
	PostMessage(kStoreMsgLoadPage);
}


StoreWindow::~StoreWindow()
{
	// Quit() waits for the worker thread, which deletes the looper itself.
	if (fWorker != NULL && fWorker->Lock())
		fWorker->Quit();
}


bool
StoreWindow::QuitRequested()
{
	be_app->PostMessage(B_QUIT_REQUESTED);
	return true;
}


void
StoreWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kStoreMsgLoadPage:
			_LoadPage();
			break;

		case kStoreMsgScriptDone:
			// EvaluateJavaScript reply; the result string is of no
			// interest, every push is one-way.
			break;

		case kStoreMsgCatalogFetched:
		{
			const char* json = NULL;
			if (message->FindString("json", &json) == B_OK
				&& fBusyEntryId.IsEmpty()
				&& fCatalog.LoadFromData(json) == B_OK) {
				fLastState = "";
				_ReloadStates();
			}
			break;
		}

		case kStoreMsgInstalledLoaded:
		{
			void* pointer = NULL;
			if (message->FindPointer("set", &pointer) != B_OK
				|| pointer == NULL) {
				break;
			}
			std::set<std::string>* set = (std::set<std::string>*)pointer;
			std::map<std::string, std::string>* launchers = NULL;
			message->FindPointer("launchers", (void**)&launchers);
			int32 seq = 0;
			message->FindInt32("seq", &seq);
			if (seq == fStateSeq) {
				fInstalled.swap(*set);
				if (launchers != NULL)
					fLaunchers.swap(*launchers);
				_PushState();
			}
			delete set;
			delete launchers;
			break;
		}

		case B_WEB_PAGE_LOAD_FINISHED:
			_ReloadStates();
			break;

		case B_WEB_SCRIPT_MESSAGE:
		{
			const char* handler = NULL;
			const char* payload = NULL;
			if (message->FindString(B_WEB_HANDLER_FIELD, &handler) != B_OK
				|| handler == NULL || strcmp(handler, "store") != 0) {
				break;
			}
			if (message->FindString(B_WEB_BODY_FIELD, &payload) == B_OK)
				_DispatchPageAction(payload);
			break;
		}

		case B_WEB_PAGE_NEW_WINDOW:
		{
			// External links leave the locked-down store view and
			// open in Net+, the way WebMail opens its new windows.
			const char* url = NULL;
			if (message->FindString(B_WEB_URL_FIELD, &url) == B_OK
				&& url != NULL && url[0] != '\0') {
				int32 argc = 1;
				const char* argv[] = { url };
				be_roster->Launch(
					"application/x-vnd.vos-NetPlus", argc,
					argv);
			}
			break;
		}

		case kStoreMsgLaunchAnswer:
		{
			int32 button = 0;
			message->FindInt32("which", &button);
			StoreEntry* entry = fCatalog.FindById(fLaunchEntryId.String());
			fLaunchEntryId = "";
			if (button != 1 || entry == NULL)
				break;
			const char* launcher = _Launcher(entry);
			entry_ref ref;
			if (launcher != NULL && get_ref_for_path(launcher, &ref)
					== B_OK) {
				status_t status = be_roster->Launch(&ref);
				if (status != B_OK && status != B_ALREADY_RUNNING) {
					_SetStatus(BString(B_TRANSLATE(
							"Could not launch %name%: "))
						.ReplaceFirst("%name%", entry->fName)
						<< strerror(status));
				}
			}
			break;
		}

		case kMsgSimulateReady:
		{
			if (fDryRun) {
				const char* summary = "";
				message->FindString("summary", &summary);
				BString status(B_TRANSLATE("Dry run: "));
				status << summary;
				_SetStatus(status);
				_FinishBusy();
				break;
			}

			// Same review dialog and apply request as PackageManager.
			fPendingApply = BMessage(kMsgApplyChanges);
			const char* name = NULL;
			for (int32 i = 0; message->FindString("install", i, &name) == B_OK;
					i++)
				fPendingApply.AddString("install", name);
			for (int32 i = 0; message->FindString("remove", i, &name) == B_OK;
					i++)
				fPendingApply.AddString("remove", name);
			for (int32 i = 0; message->FindString("purge", i, &name) == B_OK;
					i++)
				fPendingApply.AddString("purge", name);

			if (fPendingApply.FindString("install", 0, &name) != B_OK
				&& fPendingApply.FindString("remove", 0, &name) != B_OK
				&& fPendingApply.FindString("purge", 0, &name) != B_OK) {
				// Nothing to do (already installed/absent).
				_SetStatus(B_TRANSLATE("No changes needed"));
				_FinishBusy();
				break;
			}

			const char* summary = "";
			message->FindString("summary", &summary);
			BMessage details;
			message->FindMessage("details", &details);
			ChangeSummaryWindow* window = new ChangeSummaryWindow(this,
				BMessenger(this), &details, summary);
			window->Show();
			break;
		}

		case kMsgSummaryApply:
			fBusyCancel = kCancelAvailable;
			fWorker->PostMessage(&fPendingApply);
			_PushState();
			break;

		case kMsgSummaryCancel:
			fPendingApply.MakeEmpty();
			_SetStatus(B_TRANSLATE("Cancelled"));
			_FinishBusy();
			break;

		case kMsgProgress:
		{
			int32 percent = -1;
			const char* status = "";
			message->FindInt32("percent", &percent);
			message->FindString("status", &status);
			const char* package = "";
			message->FindString("package", &package);
			fBusyPercent = percent;
			fBusyStatus = status;
			if (package[0] != '\0')
				fBusyStatus << " " << package;

			BString script("Store.onProgress(");
			script << percent << ", \"" << _jsonEscape(fBusyStatus) << "\")";
			_RunScript(script.String());
			break;
		}

		case kMsgCancel:
			// Takes effect between apt steps; a running step is never killed.
			if (fBusyCancel == kCancelAvailable) {
				fBusyCancel = kCancelRequested;
				fWorker->PostMessage(kMsgCancel);
				fBusyStatus = B_TRANSLATE("Cancelling after the current step");
				_PushState();
			}
			break;

		case kMsgTransactionDone:
			if (fRepairing) {
				// Retry the install or removal that hit the broken state.
				fRepairing = false;
				StoreEntry* entry = fCatalog.FindById(fRetryEntryId.String());
				fBusyEntryId = "";
				if (entry != NULL) {
					_StartTransaction(fBusyInstall, entry);
					break;
				}
			}
			_SetStatus(B_TRANSLATE("Transaction finished"));
			_FinishBusy();
			break;

		case kStoreMsgRepairAnswer:
		{
			int32 button = 0;
			message->FindInt32("which", &button);
			if (button == 1) {
				fRepairing = true;
				fRetryEntryId = fBusyEntryId;
				fBusyPercent = -1;
				fBusyCancel = kCancelNone;
				fBusyStatus = B_TRANSLATE("Repairing packages");
				_PushState();
				fWorker->PostMessage(kMsgRepair);
			} else
				_FinishBusy();
			break;
		}

		case kMsgError:
		{
			int32 error = kAptErrorUnknown;
			const char* detail = "";
			message->FindInt32("error", &error);
			message->FindString("detail", &detail);

			if (error == kAptErrorInterrupted) {
				_SetStatus(B_TRANSLATE("Cancelled"));
				_FinishBusy();
				break;
			}

			BString text = PackageErrorText(error);
			// The page gets the headline; the details go in the alert.
			_SetStatus(text);
			if (detail[0] != '\0')
				text << "\n\n" << detail;

			bool wasRepairing = fRepairing;
			fRepairing = false;
			if (error == kAptErrorBrokenDeps && !wasRepairing
					&& !fBusyEntryId.IsEmpty()) {
				// Stay busy until the user answers.
				text << "\n\n"
					<< B_TRANSLATE("The package system may be in a broken "
						"state. Repair it and try again?");
				BAlert* alert = new BAlert(B_TRANSLATE("Package manager"),
					text.String(), B_TRANSLATE("Cancel"),
					B_TRANSLATE("Repair"), NULL, B_WIDTH_AS_USUAL,
					B_WARNING_ALERT);
				alert->Go(new BInvoker(new BMessage(kStoreMsgRepairAnswer),
					this));
				break;
			}

			_FinishBusy();
			BAlert* alert = new BAlert(B_TRANSLATE("Package manager"),
				text.String(), B_TRANSLATE("OK"), NULL, NULL,
				B_WIDTH_AS_USUAL, B_STOP_ALERT);
			alert->Go(NULL);
			break;
		}

		default:
			BWindow::MessageReceived(message);
			break;
	}
}


//	#pragma mark - Catalog


static status_t
_cachePath(BPath& path)
{
	status_t status = find_directory(B_USER_CACHE_DIRECTORY, &path, true);
	if (status != B_OK)
		return status;
	return path.Append("store/catalog.json");
}


// The cached copy of the site catalog if it parses, else the bundled one.
void
StoreWindow::_LoadCatalog()
{
	BPath cache;
	if (_cachePath(cache) == B_OK
		&& fCatalog.LoadFrom(cache.Path()) == B_OK
		&& fCatalog.CountEntries() > 0) {
		return;
	}

	BString bundled = _dataDir();
	bundled << "/catalog.json";
	status_t status = fCatalog.LoadFrom(bundled.String());
	if (status != B_OK) {
		fprintf(stderr, "Store: cannot load catalog from %s: %s\n",
			bundled.String(), strerror(status));
	}
}


void
StoreWindow::_FetchCatalog()
{
	thread_id thread = spawn_thread(&_FetchThread, "store catalog",
		B_LOW_PRIORITY, new BMessenger(this));
	if (thread >= 0)
		resume_thread(thread);
}


// Downloads catalog.json; a valid copy is cached and handed to the
// window. Failures are silent: the cached or bundled catalog stays.
status_t
StoreWindow::_FetchThread(void* data)
{
	BMessenger* target = (BMessenger*)data;

	BMallocIO* output = new BMallocIO();
	BUrl url(kCatalogURL, true);
	BHttpRequest* request = dynamic_cast<BHttpRequest*>(
		BUrlProtocolRoster::MakeRequest(url, output));
	if (request == NULL) {
		delete output;
		delete target;
		return B_ERROR;
	}

	// Run() returns the request thread id.
	thread_id requestThread = request->Run();
	if (requestThread >= 0) {
		status_t exitValue;
		wait_for_thread(requestThread, &exitValue);

		const BHttpResult& result
			= static_cast<const BHttpResult&>(request->Result());
		if (result.StatusCode() == 200 && output->BufferLength() > 0) {
			BString json((const char*)output->Buffer(),
				output->BufferLength());
			StoreCatalog check;
			if (check.LoadFromData(json.String()) == B_OK
				&& check.CountEntries() > 0) {
				BPath cache;
				if (_cachePath(cache) == B_OK) {
					BPath parent;
					cache.GetParent(&parent);
					create_directory(parent.Path(), 0755);
					BString temp(cache.Path());
					temp << ".part";
					BFile file(temp.String(),
						B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
					if (file.InitCheck() == B_OK
						&& file.Write(json.String(), json.Length())
							== (ssize_t)json.Length()) {
						file.Sync();
						BEntry part(temp.String());
						part.Rename(cache.Path(), true);
					}
				}
				BMessage reply(kStoreMsgCatalogFetched);
				reply.AddString("json", json.String());
				target->SendMessage(&reply);
			}
		}
	}

	delete request;
	delete output;
	delete target;
	return B_OK;
}



//	#pragma mark - Page load and actions


void
StoreWindow::_LoadPage()
{
	BString dataPath = _dataDir();

	BString html;
	BPath cssPath(dataPath.String(), "store.css", NULL);
	BPath jsPath(dataPath.String(), "store.js", NULL);
	BPath htmlPath(dataPath.String(), "index.html", NULL);

	BFile cssFile(cssPath.Path(), B_READ_ONLY);
	BFile jsFile(jsPath.Path(), B_READ_ONLY);
	BFile htmlFile(htmlPath.Path(), B_READ_ONLY);

	BString css;
	BString js;
	char buffer[4096];
	ssize_t bytes;
	while ((bytes = cssFile.Read(buffer, sizeof(buffer))) > 0)
		css.Append(buffer, bytes);
	while ((bytes = jsFile.Read(buffer, sizeof(buffer))) > 0)
		js.Append(buffer, bytes);
	while ((bytes = htmlFile.Read(buffer, sizeof(buffer))) > 0)
		html.Append(buffer, bytes);

	if (html.IsEmpty()) {
		fprintf(stderr, "Store: cannot read %s\n", htmlPath.Path());
		html = "<html><body><p>Store template missing.</p></body></html>";
	}

	// Inline the local CSS/JS so the page needs no network and no
	// file:// subresource loads.
	int32 cssAt = html.FindFirst("<style>/*store-css*/</style>");
	if (cssAt >= 0)
		html.ReplaceFirst("<style>/*store-css*/</style>",
			BString("<style>") << css << "</style>");

	int32 jsAt = html.FindFirst("<script>/*store-js*/</script>");
	if (jsAt >= 0)
		html.ReplaceFirst("<script>/*store-js*/</script>",
			BString("<script>") << js << "</script>");

	fWebView->LoadHTML(html.String(), "file:///");
}


void
StoreWindow::_DispatchPageAction(const char* payload)
{
	if (payload == NULL)
		return;

	BString action(payload);
	int32 bar = action.FindFirst('|');
	BString argument;
	if (bar >= 0) {
		action.CopyInto(argument, bar + 1, action.Length());
		action.Truncate(bar);
	}

	if (action == "ready") {
		fLastState = "";
		_PushState();
	} else if (action == "section") {
		if (argument == "app" || argument == "component"
			|| argument == "data" || argument == "installed") {
			fSection = argument;
			fSelectedCategory = "All";
			fInfoEntryId = "";
			fLimit = kPageSize;
			_PushState();
		}
	} else if (action == "info") {
		fInfoEntryId = argument;
		_PushState();
	} else if (action == "select") {
		fSelectedCategory = argument;
		fInfoEntryId = "";
		fLimit = kPageSize;
		_PushState();
	} else if (action == "search") {
		argument.Trim();
		argument.ToLower();
		if (argument != fQuery) {
			fQuery = argument;
			fInfoEntryId = "";
			fLimit = kPageSize;
			_PushState();
		}
	} else if (action == "more") {
		fLimit += kPageSize;
		_PushState();
	} else if (action == "launch") {
		// Like install|, a page must not start an app on its own;
		// the user confirms in a native dialog first.
		if (!fLaunchEntryId.IsEmpty())
			return;
		StoreEntry* entry = fCatalog.FindById(argument.String());
		if (entry == NULL || _Launcher(entry) == NULL)
			return;
		fLaunchEntryId = entry->fId;
		BString text = BString(B_TRANSLATE("Launch %name%?"))
			.ReplaceFirst("%name%", entry->fName);
		BAlert* alert = new BAlert(B_TRANSLATE("Store"), text.String(),
			B_TRANSLATE("Cancel"), B_TRANSLATE("Launch"), NULL,
			B_WIDTH_AS_USUAL, B_INFO_ALERT);
		alert->SetShortcut(0, B_ESCAPE);
		alert->Go(new BInvoker(new BMessage(kStoreMsgLaunchAnswer),
			this));
	} else if (action == "cancel") {
		PostMessage(kMsgCancel);
	} else if (action == "install" || action == "remove") {
		StoreEntry* entry = fCatalog.FindById(argument.String());
		if (entry == NULL)
			return;
		bool install = action == "install";
		if (!fBusyEntryId.IsEmpty()) {
			if (fBusyEntryId == entry->fId)
				return;
			for (size_t i = 0; i < fQueue.size(); i++) {
				if (fQueue[i].id == entry->fId)
					return;
			}
			QueueItem item;
			item.id = entry->fId;
			item.install = install;
			fQueue.push_back(item);
			_PushState();
			return;
		}
		_StartTransaction(install, entry);
	} else if (action == "dequeue") {
		for (size_t i = 0; i < fQueue.size(); i++) {
			if (fQueue[i].id == argument) {
				fQueue.erase(fQueue.begin() + i);
				break;
			}
		}
		_PushState();
	}
}


void
StoreWindow::_ReloadStates()
{
	BMessage* request = new BMessage();
	request->AddMessenger("target", BMessenger(this));
	request->AddInt32("seq", ++fStateSeq);

	thread_id thread = spawn_thread(&_InstalledThread, "store installed",
		B_LOW_PRIORITY, request);
	if (thread >= 0)
		resume_thread(thread);
	else {
		delete request;
		_PushState();
	}
}


// Depth-first, dependencies before dependents.
void
StoreWindow::_CollectRequirements(StoreEntry* entry,
	std::vector<StoreEntry*>& out, std::set<std::string>& visited) const
{
	for (int32 i = 0; i < entry->fRequires.CountItems(); i++) {
		StoreEntry* component
			= fCatalog.FindById(entry->fRequires.ItemAt(i)->String());
		if (component == NULL
			|| !visited.insert(component->fId.String()).second) {
			continue;
		}
		_CollectRequirements(component, out, visited);
		out.push_back(component);
	}
}


void
StoreWindow::_AddPackages(BObjectList<BString, true>& packages,
	StoreEntry* entry) const
{
	for (int32 p = 0; p < entry->fPackages.CountItems(); p++) {
		BString* name = entry->fPackages.ItemAt(p);
		bool found = false;
		for (int32 k = 0; k < packages.CountItems() && !found; k++)
			found = *packages.ItemAt(k) == *name;
		if (!found)
			packages.AddItem(new BString(*name));
	}
}


void
StoreWindow::_StartTransaction(bool install, StoreEntry* entry)
{
	if (!fBusyEntryId.IsEmpty())
		return;

	// Required components come first, then the entry's own packages.
	BObjectList<BString, true> packages;
	if (install) {
		std::vector<StoreEntry*> components;
		std::set<std::string> visited;
		visited.insert(entry->fId.String());
		_CollectRequirements(entry, components, visited);
		for (size_t c = 0; c < components.size(); c++)
			_AddPackages(packages, components[c]);
	}
	_AddPackages(packages, entry);

	BMessage simulate(kMsgSimulate);
	const char* field = install ? "install" : "remove";
	for (int32 i = 0; i < packages.CountItems(); i++)
		simulate.AddString(field, packages.ItemAt(i)->String());

	fBusyEntryId = entry->fId;
	fBusyInstall = install;
	fBusyPercent = -1;
	fBusyCancel = kCancelNone;
	fBusyStatus = install
		? B_TRANSLATE("Simulating installation")
		: B_TRANSLATE("Simulating removal");
	_PushState();

	fWorker->PostMessage(&simulate);
}


void
StoreWindow::_SetStatus(const BString& status)
{
	BString script("Store.setStatus(\"");
	script << _jsonEscape(status) << "\")";
	_RunScript(script.String());
}


void
StoreWindow::_FinishBusy()
{
	fBusyEntryId = "";
	fBusyPercent = -1;
	fBusyStatus = "";
	fBusyCancel = kCancelNone;
	_ReloadStates();

	while (!fQueue.empty()) {
		QueueItem item = fQueue.front();
		fQueue.erase(fQueue.begin());
		StoreEntry* entry = fCatalog.FindById(item.id.String());
		if (entry != NULL) {
			_StartTransaction(item.install, entry);
			break;
		}
	}
}


void
StoreWindow::_RunScript(const char* script)
{
	if (fWebView == NULL)
		return;

	fWebView->EvaluateJavaScript(script, BMessenger(this),
		kStoreMsgScriptDone);
}


//	#pragma mark - State pushed to the page


bool
StoreWindow::_IsInstalled(StoreEntry* entry) const
{
	if (entry->fPackages.CountItems() == 0)
		return false;

	for (int32 i = 0; i < entry->fPackages.CountItems(); i++) {
		if (fInstalled.count(entry->fPackages.ItemAt(i)->String()) == 0)
			return false;
	}
	return true;
}


const char*
StoreWindow::_Launcher(StoreEntry* entry) const
{
	if (entry->fKind != "app")
		return NULL;
	std::map<std::string, std::string>::const_iterator found
		= fLaunchers.find(entry->fId.String());
	return found != fLaunchers.end() ? found->second.c_str() : NULL;
}


bool
StoreWindow::_Matches(StoreEntry* entry) const
{
	// One section per kind plus one of everything installed; within
	// the apps section the category filter applies.
	if (fSection == "installed") {
		if (!_IsInstalled(entry))
			return false;
	} else if (entry->fKind != fSection || !entry->AvailableOnSystem())
		return false;
	if (fSection == "app" && fSelectedCategory != "All"
		&& fSelectedCategory != _categoryLabel(entry->fCategory)) {
		return false;
	}
	if (fQuery.IsEmpty())
		return true;

	const char* query = fQuery.String();
	if (strcasestr(entry->fName.String(), query) != NULL
		|| strcasestr(entry->fSummary.String(), query) != NULL
		|| strcasestr(_categoryLabel(entry->fCategory), query) != NULL) {
		return true;
	}
	for (int32 i = 0; i < entry->fPackages.CountItems(); i++) {
		if (strcasestr(entry->fPackages.ItemAt(i)->String(), query) != NULL)
			return true;
	}
	return false;
}


// Absolute icon URL; the page loads it itself.
static BString
_iconURL(const BString& icon)
{
	if (!icon.IsEmpty() && icon[0] == '/')
		return BString(kSiteURL) << icon;
	return icon;
}


BString
StoreWindow::_BuildCategoriesJSON()
{
	// Components and data are shown as flat lists; only the apps
	// section has a category filter.
	BString json("[\"All\"");
	if (fSection == "app") {
		for (int32 i = 0; kAppCategories[i].category != NULL; i++) {
			bool used = false;
			for (int32 j = 0; j < fCatalog.CountEntries(); j++) {
				StoreEntry* entry = fCatalog.EntryAt(j);
				if (entry->fKind == "app"
					&& entry->fCategory == kAppCategories[i].category) {
					used = true;
					break;
				}
			}
			if (used)
				json << ",\"" << kAppCategories[i].label << "\"";
		}
	}
	json << "]";
	return json;
}


void
StoreWindow::_AppendEntryJSON(BString& json, StoreEntry* entry)
{
	BString icon = _iconURL(entry->fIcon);

	json << "{\"id\":\"" << _jsonEscape(entry->fId) << "\"";
	json << ",\"kind\":\"" << _jsonEscape(entry->fKind) << "\"";
	json << ",\"name\":\"" << _jsonEscape(entry->fName) << "\"";
	json << ",\"summary\":\"" << _jsonEscape(entry->fSummary) << "\"";
	json << ",\"category\":\""
		<< _jsonEscape(_categoryLabel(entry->fCategory)) << "\"";
	bool installed = _IsInstalled(entry);
	json << ",\"installed\":" << (installed ? "true" : "false");
	json << ",\"launch\":"
		<< (installed && _Launcher(entry) != NULL ? "true" : "false");
	BString needs;
	std::vector<StoreEntry*> components;
	std::set<std::string> visited;
	visited.insert(entry->fId.String());
	_CollectRequirements(entry, components, visited);
	for (size_t r = 0; r < components.size(); r++) {
		if (r > 0)
			needs << ", ";
		needs << components[r]->fName;
	}
	json << ",\"requires\":\"" << _jsonEscape(needs) << "\"";
	json << ",\"packages\":[";
	for (int32 k = 0; k < entry->fPackages.CountItems(); k++) {
		if (k > 0)
			json << ",";
		json << "\"" << _jsonEscape(*entry->fPackages.ItemAt(k)) << "\"";
	}
	json << "]";
	if (!icon.IsEmpty())
		json << ",\"icon\":\"" << _jsonEscape(icon) << "\"";
	json << "}";
}


// Only the current page of the filtered list goes to the page, plus
// the detail entry.
BString
StoreWindow::_BuildStateJSON()
{
	BString json("{");
	json << "\"sections\":[\"app\",\"component\",\"data\",\"installed\"]";
	json << ",\"section\":\"" << _jsonEscape(fSection) << "\"";
	json << ",\"categories\":" << _BuildCategoriesJSON();
	json << ",\"selected\":\"" << _jsonEscape(fSelectedCategory) << "\"";
	json << ",\"info\":\"" << _jsonEscape(fInfoEntryId) << "\",";

	if (!fBusyEntryId.IsEmpty()) {
		StoreEntry* busy = fCatalog.FindById(fBusyEntryId.String());
		json << "\"busy\":{\"id\":\"" << _jsonEscape(fBusyEntryId)
			<< "\",\"name\":\"" << _jsonEscape(busy != NULL
				? busy->fName : fBusyEntryId)
			<< "\",\"install\":" << (fBusyInstall ? "true" : "false")
			<< ",\"percent\":" << fBusyPercent
			<< ",\"status\":\"" << _jsonEscape(fBusyStatus)
			<< "\",\"cancel\":" << fBusyCancel << "},";
	} else
		json << "\"busy\":null,";

	json << "\"queue\":[";
	for (size_t i = 0; i < fQueue.size(); i++) {
		StoreEntry* queued = fCatalog.FindById(fQueue[i].id.String());
		if (i > 0)
			json << ",";
		json << "{\"id\":\"" << _jsonEscape(fQueue[i].id)
			<< "\",\"name\":\"" << _jsonEscape(queued != NULL
				? queued->fName : fQueue[i].id)
			<< "\",\"install\":" << (fQueue[i].install ? "true" : "false")
			<< "}";
	}
	json << "],";

	BString list;
	int32 total = 0;
	int32 sent = 0;
	for (int32 i = 0; i < fCatalog.CountEntries(); i++) {
		StoreEntry* entry = fCatalog.EntryAt(i);
		if (!_Matches(entry))
			continue;
		total++;
		if (sent >= fLimit)
			continue;
		if (sent > 0)
			list << ",";
		sent++;
		_AppendEntryJSON(list, entry);
	}
	json << "\"total\":" << total << ",\"entries\":[" << list << "]";

	json << ",\"detail\":";
	StoreEntry* detail = fInfoEntryId.IsEmpty()
		? NULL : fCatalog.FindById(fInfoEntryId.String());
	if (detail != NULL)
		_AppendEntryJSON(json, detail);
	else
		json << "null";
	json << "}";
	return json;
}


void
StoreWindow::_PushState()
{
	BString state = _BuildStateJSON();

	if (state == fLastState)
		return;
	fLastState = state;

	BString script("Store.updateState(");
	script << state << ")";
	_RunScript(script.String());
}
