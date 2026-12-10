/*
 * Copyright 2026, Dario Casalinuovo <b.vitruvio@gmail.com>.
 * Distributed under the terms of the LGPL License.
 */


#include "webkit_bridge.h"
#include "compositor_adapter.h"
#include "ContentFilterStore.h"
#include "GMParse.h"
#include "domain_filter.h"
#include "download_handler.h"
#include "focus_and_cursor.h"
#include "frame_notifier.h"
#include "logging.h"
#include "notifications_bridge.h"
#include "process_manager.h"
#include "session_adapter.h"
#include "WebEngine.h"
#ifdef HAS_WPE_PLATFORM
#include "vos_platform.h"
#endif

#include <Cursor.h>
#include <DataIO.h>
#include <OS.h>
#include <Url.h>
#include <Referenceable.h>
#include <UrlContext.h>
#include <UrlProtocolRoster.h>
#include <UrlRequest.h>
#include <HttpRequest.h>
#include <HttpRequestPrivate.h>
#include <HttpResult.h>
#include <wpe/webkit.h>
#include <libsoup/soup.h>
#ifndef HAS_WPE_PLATFORM
#include <wpe/wpe.h>
#include <wpe/fdo.h>
#endif

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <unistd.h>
#include <string>
#include <vector>

using BPrivate::_GMEscapeJSON;
using BPrivate::_GMIsLocalAddress;
using BPrivate::_GMJsonString;
using BPrivate::_GMReadString;
using BPrivate::_GMSkipValue;
using BPrivate::GMHostIsBlocked;


// The stem of the script worlds GM userscripts and their prelude run
// in, one world per extension ("<stem>.<id>"). A world shares the
// page's DOM but not its JavaScript globals: pages cannot reach what is
// registered for it (the netplusGM.* message handler), and one
// userscript cannot reach another's.
static const char* const kUserscriptWorld = "netplus-userscripts";


// Completes the binding type before the destructor tears the
// vector down; the GObject signal holds the raw pointer.
struct WebKitBridge::ScriptMessageBinding {
	std::function<void(const std::string&)>	callback;
	std::string								name;
};


// One GM message handler and the extension id it serves: the id rides
// to the call so the body cannot name another extension.
struct WebKitBridge::GMMessageBinding {
	WebKitBridge*	self;
	std::string		id;
};


//	#pragma mark - Site registry


// Live views by site, GLib thread only. Views of one persistent session
// and the same site share a web process; WebKit moves a related view to
// a new process when it navigates to another site.
namespace {

struct SiteEntry {
	WebKitBridge*	bridge;
	SessionAdapter*	session;
	std::string		site;
};

std::vector<SiteEntry> sSiteViews;


// scheme://registrable-domain, empty for anything that must not share.
std::string
site_of(const char* uri)
{
	if (uri == nullptr || uri[0] == '\0')
		return "";
	GUri* parsed = g_uri_parse(uri, G_URI_FLAGS_PARSE_RELAXED, nullptr);
	if (parsed == nullptr)
		return "";
	std::string site;
	const char* scheme = g_uri_get_scheme(parsed);
	const char* host = g_uri_get_host(parsed);
	if (scheme != nullptr && host != nullptr && host[0] != '\0'
		&& (strcmp(scheme, "http") == 0 || strcmp(scheme, "https") == 0)) {
		char* lower = g_ascii_strdown(host, -1);
		GError* error = nullptr;
		const char* base = soup_tld_get_base_domain(lower, &error);
		site = std::string(scheme) + "://" + (base != nullptr ? base : lower);
		if (error != nullptr)
			g_error_free(error);
		g_free(lower);
	}
	g_uri_unref(parsed);
	return site;
}

}	// namespace


WebKitWebView*
WebKitBridge::_FindRelatedView(SessionAdapter* session, int profile,
	const char* initialURL)
{
#ifdef HAS_WPE_PLATFORM
	if (profile != 0 || session == nullptr || session->IsEphemeral())
		return nullptr;
	std::string site = site_of(initialURL);
	if (site.empty())
		return nullptr;
	for (const SiteEntry& entry : sSiteViews) {
		if (entry.session == session && entry.site == site
			&& entry.bridge->webView != nullptr)
			return entry.bridge->webView;
	}
#endif
	return nullptr;
}


void
WebKitBridge::_RegisterSite(SessionAdapter* session, int profile,
	const char* initialURL)
{
	if (profile != 0 || session == nullptr || session->IsEphemeral())
		return;
	sSiteViews.push_back({this, session, site_of(initialURL)});
}


void
WebKitBridge::_UnregisterSite()
{
	for (size_t i = 0; i < sSiteViews.size(); i++) {
		if (sSiteViews[i].bridge == this) {
			sSiteViews.erase(sSiteViews.begin() + i);
			return;
		}
	}
}


void
WebKitBridge::_UpdateSite(const char* uri)
{
	for (SiteEntry& entry : sSiteViews) {
		if (entry.bridge == this) {
			entry.site = site_of(uri);
			return;
		}
	}
}


//	#pragma mark - Constructor/Destructor


WebKitBridge::WebKitBridge(int width, int height, SessionAdapter* session,
	int autoplayPolicy, DmabufPresenter* presenter, int profile,
	const char* initialURL)
	:
#ifdef HAS_WPE_PLATFORM
	wpeView(nullptr),
	fDisplay(nullptr),
	fPlatformHost(nullptr),
#else
	backend(nullptr),
#endif
	downloadHandler(nullptr),
	webView(nullptr),
	context(nullptr),
	settings(nullptr),
	fValid(false),
	fCrashReported(false),
	fCachedProgress(0.0),
	fCachedIsLoading(false),
	fCachedCanGoBack(false),
	fCachedCanGoForward(false),
	fPendingSize(0),
	fResizeScheduled(false),
	fExtensionGeneration(0),
	fBlockedCount(0),
	fAlive(std::make_shared<std::atomic<bool> >(true)),
	fGMExtensions(NULL),
	fGMFetchCount(0)
{
	log_info("WebKitBridge: creating (size %dx%d)", width, height);
	ProcessManager::Instance().InvokeOnGLibThreadSync([&]() {
		_Init(width, height, session, autoplayPolicy, presenter, profile,
			initialURL);
	});
}


void
WebKitBridge::_Init(int width, int height, SessionAdapter* session,
	int autoplayPolicy, DmabufPresenter* presenter, int profile,
	const char* initialURL)
{

	// 1. Compositor. The FDO build creates the wpe_view_backend through
	// its exportable here; the platform build only sets up the bitmaps
	// and lets the WPEView push frames into them.
	compositor = std::make_unique<CompositorAdapter>(width, height);
	compositor->SetPresenter(presenter);
#ifndef HAS_WPE_PLATFORM
	if (!compositor->Backend()) {
		log_error("WebKitBridge: compositor failed to create FDO backend");
		return;
	}
	backend = compositor->Backend();
	// WebKit asks this handler before entering full screen and refuses if
	// none is set; the embedder answers later with did_enter/did_exit.
	wpe_view_backend_set_fullscreen_handler(backend, _OnBackendFullscreen,
		this);
#endif

	notifier = std::make_unique<FrameNotifier>();
	compositor->onFrameReady = [this]() { notifier->Notify(); };

	// 2. WebKit context + URI schemes.
	// Audio is PipeWire only, through openal: pipewiresink deadlocks
	// when two players share its connection. The web process inherits
	// the environment; the sandbox needs the socket.
	setenv("GST_PLUGIN_FEATURE_RANK",
		"openalsink:MAX,pipewiresink:NONE,alsasink:NONE,pulsesink:NONE", 0);
	setenv("ALSOFT_DRIVERS", "pipewire", 0);
	// A paused off-screen video never resumed after a scroll or resize.
	setenv("WEBKIT_GST_ALLOW_PLAYBACK_OF_INVISIBLE_VIDEOS", "1", 0);
	context = WebEngineContext(profile);

	// 3. Settings.
	settings = webkit_settings_new();
	WebEngineApplySettings(settings, profile);
	webkit_settings_set_enable_javascript(settings, TRUE);
	webkit_settings_set_auto_load_images(settings, TRUE);
	webkit_settings_set_enable_fullscreen(settings, TRUE);
	webkit_settings_set_enable_smooth_scrolling(settings, TRUE);
	webkit_settings_set_user_agent(settings,
		"Mozilla/5.0 (Linux; X11) "
		"AppleWebKit/605.1.15 (KHTML, like Gecko) "
		"Version/17.4 Safari/605.1.15 NetPlus/0.5");

#ifdef HAS_WPE_PLATFORM
	// 4. The platform display and its host block. The toplevel and the
	// view WebKit creates from the display borrow the block for their
	// callbacks; every one of those runs on this same GLib thread.
	fPlatformHost = new VosPlatformHost;
	fPlatformHost->compositor = compositor.get();
	fPlatformHost->onFullscreenRequest = [this](bool enable) {
		if (onFullscreenChanged == nullptr)
			return;
		onFullscreenChanged(enable);
	};
	fPlatformHost->onResizeRequest = [this](int, int) {
		// The host window is not page-resizable: settle the page at
		// the size it already has.
		if (wpeView == nullptr)
			return;
		WPEToplevel* toplevel = wpe_view_get_toplevel(wpeView);
		if (toplevel != nullptr) {
			int w = 0;
			int h = 0;
			wpe_toplevel_get_size(toplevel, &w, &h);
			wpe_toplevel_resized(toplevel, w, h);
		}
	};
	fPlatformHost->onCursorName = [this](const char* name) {
		if (onCursorNameChanged)
			onCursorNameChanged(std::string(name));
	};

	// A view opened for a site that is already live joins that view's
	// web process; WebKit then hands it the related view's display too.
	WebKitWebView* related = _FindRelatedView(session, profile, initialURL);
	if (related != nullptr) {
		fDisplay = WPE_DISPLAY(g_object_ref(
			webkit_web_view_get_display(related)));
	} else
		fDisplay = vos_display_new(fPlatformHost);
	GError* displayError = nullptr;
	if (related == nullptr
		&& !wpe_display_connect(fDisplay, &displayError)) {
		log_error("WebKitBridge: display connect failed: %s",
			displayError != nullptr ? displayError->message : "unknown");
		if (displayError != nullptr)
			g_error_free(displayError);
		return;
	}
#else
	// 4. WebKitWebViewBackend wrapping our FDO wpe_view_backend.
	// WebKit owns the exportable from here and destroys it after it is done
	// with the backend; destroying it ourselves first crashed on quit.
	WebKitWebViewBackend* wkBackend = webkit_web_view_backend_new(backend,
		(GDestroyNotify)wpe_view_backend_exportable_fdo_destroy,
		compositor->ReleaseExportable());
#endif

	// 5. Create the WebView, wiring in context, session, settings, backend.
	WebKitNetworkSession* networkSession =
		session ? session->NetworkSession()
				: webkit_network_session_get_default();

	// The default policy only lets muted media start on its own, and WebKit
	// pauses un-muted video that leaves the viewport; a resize or full-screen
	// reflow did that and playback then needed a click to resume. The
	// policy is fixed at creation, so the user's choice is applied here.
	WebKitAutoplayPolicy autoplay = WEBKIT_AUTOPLAY_ALLOW;
	if (autoplayPolicy == 1)
		autoplay = WEBKIT_AUTOPLAY_ALLOW_WITHOUT_SOUND;
	else if (autoplayPolicy == 2)
		autoplay = WEBKIT_AUTOPLAY_DENY;
	WebKitWebsitePolicies* policies = webkit_website_policies_new_with_policies(
		"autoplay", autoplay, nullptr);

#ifdef HAS_WPE_PLATFORM
	if (related != nullptr) {
		// Context, session and display come from the related view; the
		// platform objects it creates belong to this window's host.
		vos_display_set_next_host(fPlatformHost);
		webView = WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW,
			"related-view",     related,
			"settings",         settings,
			"website-policies", policies,
			nullptr));
		vos_display_set_next_host(nullptr);
	} else {
		webView = WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW,
			"display",          fDisplay,
			"web-context",      context,
			"network-session",  networkSession,
			"settings",         settings,
			"website-policies", policies,
			nullptr));
	}
#else
	webView = WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW,
		"backend",          wkBackend,
		"web-context",      context,
		"network-session",  networkSession,
		"settings",         settings,
		"website-policies", policies,
		nullptr));
#endif
	g_object_unref(policies);
#ifndef HAS_WPE_PLATFORM
	// wkBackend is now owned by the WebView (transfer-full via "backend" prop).
#endif

	if (!webView) {
		log_error("WebKitBridge: failed to create WebKitWebView");
#ifdef HAS_WPE_PLATFORM
#else
		// wkBackend ownership was supposed to transfer; if construction failed
		// it may still be live. WebKit destroys it on cleanup either way.
#endif
		return;
	}

#ifdef HAS_WPE_PLATFORM
	// WebKit created the view and its toplevel from the display.
	wpeView = webkit_web_view_get_wpe_view(webView);
	if (wpeView == nullptr) {
		log_error("WebKitBridge: WebView has no WPEView");
		return;
	}
	// The toplevel still carries the settings default size: report the
	// real window size and map so frames start flowing.
	WPEToplevel* toplevel = wpe_view_get_toplevel(wpeView);
	if (toplevel != nullptr)
		wpe_toplevel_resized(toplevel, width, height);
	wpe_view_resized(wpeView, width, height);
	wpe_view_map(wpeView);
#endif

	// 6. Downloads: one handler per session, this bridge listens.
	downloadHandler = DownloadHandler::ForSession(networkSession);
	{
		DownloadHandler::Listener listener;
		listener.onStarted = [this](const DownloadEntry& e) {
			if (onDownloadStarted) onDownloadStarted(e);
		};
		listener.onProgress = [this](const DownloadEntry& e) {
			if (onDownloadProgress) onDownloadProgress(e);
		};
		listener.onFinished = [this](const DownloadEntry& e) {
			if (onDownloadFinished) onDownloadFinished(e);
		};
		listener.onFailed = [this](const DownloadEntry& e) {
			if (onDownloadFailed) onDownloadFailed(e);
		};
		downloadHandler->AddListener(this, listener);
	}

	// 7. Focus adapter.
	focusAdapter = std::make_unique<FocusAndCursorAdapter>();
#ifdef HAS_WPE_PLATFORM
	focusAdapter->SetView(wpeView);
#else
	focusAdapter->SetBackend(backend);
#endif

	// 8. Web notifications.
	notifications = std::make_unique<NotificationsBridge>();

	// 9. Extensions: the filter cache lives in the shared profile.
	if (session != NULL && !session->ProfileDir().empty())
		ContentFilterStore::Instance().SetCacheDir(
			session->ProfileDir() + "/content-filters");

#ifndef HAS_WPE_PLATFORM
	// 9. Initial size dispatch. The platform path pushed it above while
	// mapping the view.
	struct SizeArgs { wpe_view_backend* b; uint32_t w, h; };
	auto* sa = new SizeArgs{backend, (uint32_t)width, (uint32_t)height};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<SizeArgs*>(d);
		wpe_view_backend_dispatch_set_size(a->b, a->w, a->h);
		delete a;
		return G_SOURCE_REMOVE;
	}, sa);
#endif

	// 11. Connect GObject signals.
	_ConnectSignals();
	_RegisterSite(session, profile, initialURL);

	fValid = true;
	log_info("WebKitBridge: created successfully");
}


WebKitBridge::~WebKitBridge()
{
	log_info("WebKitBridge: destroying");
	fAlive->store(false);
	if (downloadHandler != nullptr)
		downloadHandler->RemoveListener(this);
	ProcessManager::Instance().InvokeOnGLibThreadSync([this]() {
		_UnregisterSite();
		for (auto& entry : fPageScripts) {
			if (entry.second != nullptr) {
				webkit_user_content_manager_remove_script(
					webkit_web_view_get_user_content_manager(webView),
					entry.second);
				webkit_user_script_unref(entry.second);
			}
		}
		fPageScripts.clear();
		for (auto& entry : fPageStyles) {
			if (entry.second != nullptr)
				webkit_user_style_sheet_unref(entry.second);
		}
		fPageStyles.clear();
		for (auto& entry : fPageFilters) {
			if (entry.second != nullptr)
				webkit_user_content_filter_unref(entry.second);
		}
		fPageFilters.clear();
		if (webView)
			g_object_unref(webView);
#ifdef HAS_WPE_PLATFORM
		// wpeView belonged to the WebView; the display and the host
		// block are ours. The platform objects borrow the block, so
		// it dies last.
		wpeView = nullptr;
		if (fDisplay)
			g_object_unref(fDisplay);
		delete fPlatformHost;
#endif
		if (context)
			g_object_unref(context);
		if (settings)
			g_object_unref(settings);
		notifier.reset();
		compositor.reset();
	});
}


//	#pragma mark - Private: signal wiring


void
WebKitBridge::_ConnectSignals()
{
	g_signal_connect(webView, "load-changed",
		G_CALLBACK(_OnLoadChanged), this);
	g_signal_connect(webView, "load-failed",
		G_CALLBACK(_OnLoadFailed), this);
	g_signal_connect(webView, "load-failed-with-tls-errors",
		G_CALLBACK(_OnLoadFailedTLSErrors), this);
	g_signal_connect(webView, "notify::title",
		G_CALLBACK(_OnNotifyTitle), this);
	g_signal_connect(webView, "notify::estimated-load-progress",
		G_CALLBACK(_OnNotifyProgress), this);
	g_signal_connect(webView, "notify::uri",
		G_CALLBACK(_OnNotifyURI), this);
	g_signal_connect(webView, "decide-policy",
		G_CALLBACK(_OnDecidePolicy), this);
	g_signal_connect(webView, "script-dialog",
		G_CALLBACK(_OnScriptDialog), this);
	g_signal_connect(webView, "permission-request",
		G_CALLBACK(_OnPermissionRequest), this);
	g_signal_connect(webView, "mouse-target-changed",
		G_CALLBACK(_OnMouseTargetChanged), this);
	g_signal_connect(webView, "context-menu",
		G_CALLBACK(_OnContextMenu), this);
	g_signal_connect(webView, "web-process-terminated",
		G_CALLBACK(_OnWebProcessTerminated), this);
	g_signal_connect(webView, "enter-fullscreen",
		G_CALLBACK(_OnEnterFullscreen), this);
	g_signal_connect(webView, "leave-fullscreen",
		G_CALLBACK(_OnLeaveFullscreen), this);
	g_signal_connect(webView, "run-file-chooser",
		G_CALLBACK(_OnRunFileChooser), this);
	g_signal_connect(webView, "show-notification",
		G_CALLBACK(_OnShowNotification), this);
	// Content-blocked and failed subresources both land here; the
	// count is the page's "blocked or failed" tally.
	g_signal_connect(webView, "resource-load-started",
		G_CALLBACK(_OnResourceLoadStarted), this);
}


void
WebKitBridge::_UpdateCachedNavState()
{
	// Called on the GLib thread.
	std::lock_guard<std::mutex> lock(fStateMutex);
	fCachedCanGoBack    = webkit_web_view_can_go_back(webView);
	fCachedCanGoForward = webkit_web_view_can_go_forward(webView);
	const char* uri = webkit_web_view_get_uri(webView);
	if (uri)
		fCachedURL = uri;
}


//	#pragma mark - GObject signal handlers (all called on GLib thread)


void
WebKitBridge::_OnLoadChanged(WebKitWebView* view, WebKitLoadEvent event,
	gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);

	switch (event) {
		case WEBKIT_LOAD_STARTED:
		{
			self->fCrashReported = false;
			{
				std::lock_guard<std::mutex> lock(self->fStateMutex);
				self->tlsInfo = BPrivate::WebTLSInfo();
			}
			const char* uri = webkit_web_view_get_uri(view);
			std::string url = uri ? uri : "";
			{
				std::lock_guard<std::mutex> lock(self->fStateMutex);
				self->fCachedIsLoading = true;
				if (!url.empty()) self->fCachedURL = url;
			}
			if (self->onURLChanged && !url.empty())
				self->onURLChanged(url);
			break;
		}

		case WEBKIT_LOAD_COMMITTED:
			self->_UpdateCachedNavState();
			self->_UpdateTLSInfo();
			break;

		case WEBKIT_LOAD_FINISHED:
		{
			self->_UpdateCachedNavState();
			self->_UpdateTLSInfo();
			{
				std::lock_guard<std::mutex> lock(self->fStateMutex);
				self->fCachedIsLoading = false;
				self->fCachedProgress  = 1.0;
			}
			if (self->onLoadFinished)
				self->onLoadFinished();
			break;
		}

		default:
			break;
	}
}


void
WebKitBridge::_OnLoadFailed(WebKitWebView* view, WebKitLoadEvent event,
	const gchar* failingURI, GError* error, gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);
	if (event != WEBKIT_LOAD_FINISHED)
		return;

	std::string message = error != NULL ? error->message : "load failed";
	{
		std::lock_guard<std::mutex> lock(self->fStateMutex);
		self->fCachedIsLoading = false;
	}
	if (self->onLoadFailed)
		self->onLoadFailed(message);
}


void
WebKitBridge::_OnLoadFailedTLSErrors(WebKitWebView* view,
	const gchar* failingURI, GTlsCertificate* certificate,
	GTlsCertificateFlags errors, gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);
	std::lock_guard<std::mutex> lock(self->fStateMutex);
	self->tlsInfo.tlsError = true;
	self->tlsInfo.tlsFlags = (uint32_t)errors;
	if (certificate != NULL)
		self->tlsInfo.hasCertificate = true;
}


void
WebKitBridge::_UpdateTLSInfo()
{
	// Called on the GLib thread once the load commits.
	GTlsCertificate* certificate = NULL;
	GTlsCertificateFlags flags = G_TLS_CERTIFICATE_NO_FLAGS;
	BPrivate::WebTLSInfo info;
	info.hasCertificate = webkit_web_view_get_tls_info(webView,
		&certificate, &flags) && certificate != NULL;
	info.tlsFlags = (uint32_t)flags;

	if (certificate != NULL) {
		gchar* issuer = g_tls_certificate_get_issuer_name(certificate);
		gchar* subject = g_tls_certificate_get_subject_name(certificate);
		info.issuerName = issuer != NULL ? issuer : "";
		info.subjectName = subject != NULL ? subject : "";
		g_free(issuer);
		g_free(subject);

		GDateTime* from
			= g_tls_certificate_get_not_valid_before(certificate);
		GDateTime* until
			= g_tls_certificate_get_not_valid_after(certificate);
		if (from != NULL) {
			gchar* text = g_date_time_format(from, "%Y-%m-%d %H:%M");
			info.validFrom = text != NULL ? text : "";
			g_free(text);
			g_date_time_unref(from);
		}
		if (until != NULL) {
			gchar* text = g_date_time_format(until, "%Y-%m-%d %H:%M");
			info.validUntil = text != NULL ? text : "";
			g_free(text);
			g_date_time_unref(until);
		}
	}

	std::lock_guard<std::mutex> lock(fStateMutex);
	info.tlsError = tlsInfo.tlsError;
	tlsInfo = info;
}


void
WebKitBridge::_OnNotifyTitle(WebKitWebView* view, GParamSpec*, gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);
	const char* title = webkit_web_view_get_title(view);
	std::string t = title ? title : "";
	{
		std::lock_guard<std::mutex> lock(self->fStateMutex);
		self->fCachedTitle = t;
	}
	if (self->onTitleChanged)
		self->onTitleChanged(t);
}


void
WebKitBridge::_OnNotifyProgress(WebKitWebView* view, GParamSpec*, gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);
	double p = webkit_web_view_get_estimated_load_progress(view);
	{
		std::lock_guard<std::mutex> lock(self->fStateMutex);
		self->fCachedProgress = p;
	}
	if (self->onProgressChanged)
		self->onProgressChanged(p);
}


void
WebKitBridge::_OnNotifyURI(WebKitWebView* view, GParamSpec*, gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);
	const char* uri = webkit_web_view_get_uri(view);
	std::string url = uri ? uri : "";
	{
		std::lock_guard<std::mutex> lock(self->fStateMutex);
		if (!url.empty()) self->fCachedURL = url;
	}
	if (!url.empty())
		self->_UpdateSite(url.c_str());
	if (self->onURLChanged && !url.empty())
		self->onURLChanged(url);
}


gboolean
WebKitBridge::_OnDecidePolicy(WebKitWebView* view,
	WebKitPolicyDecision* decision, WebKitPolicyDecisionType type,
	gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);

	if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION
		|| type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {

		WebKitNavigationPolicyDecision* navDecision =
			WEBKIT_NAVIGATION_POLICY_DECISION(decision);
		WebKitNavigationAction* action =
			webkit_navigation_policy_decision_get_navigation_action(navDecision);
		WebKitURIRequest* request =
			webkit_navigation_action_get_request(action);
		const char* uri = webkit_uri_request_get_uri(request);

		if (uri) {
			// mailto: is not something a view can display; surface it
			// through the new-window callback so the host can hand it
			// to a mail client (WebMail builds its compose URL from
			// it). Net+ has no mail client and drops the link.
			if (g_str_has_prefix(uri, "mailto:")) {
				if (self->onNewWindowRequested)
					self->onNewWindowRequested(uri);
				webkit_policy_decision_ignore(decision);
				return TRUE;
			}

			// The host may lock the view to its own pages: the veto
			// runs before any provisional load. A vetoed link click
			// is offered like a new-window request so the host opens
			// it outside the view.
			if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION
				&& self->onDecideNavigation != nullptr
				&& !self->onDecideNavigation(uri)) {
				WebKitNavigationType navType
					= webkit_navigation_action_get_navigation_type(
						action);
				if (navType == WEBKIT_NAVIGATION_TYPE_LINK_CLICKED
					&& self->onNewWindowRequested != nullptr
					&& (g_str_has_prefix(uri, "http:")
						|| g_str_has_prefix(uri, "https:")
						|| g_str_has_prefix(uri, "about:")))
					self->onNewWindowRequested(uri);
				webkit_policy_decision_ignore(decision);
				return TRUE;
			}

			// A web page must not steer the frame at local files:
			// file links work between local pages, never from the
			// web. User navigation (address bar, history) passes.
			if (g_str_has_prefix(uri, "file:")) {
				WebKitNavigationType navType
					= webkit_navigation_action_get_navigation_type(
						action);
				if (navType == WEBKIT_NAVIGATION_TYPE_LINK_CLICKED
					|| navType == WEBKIT_NAVIGATION_TYPE_FORM_SUBMITTED) {
					const char* current
						= webkit_web_view_get_uri(view);
					if (current != NULL
						&& (g_str_has_prefix(current, "http:")
							|| g_str_has_prefix(current, "https:"))) {
						log_info("WebKitBridge: blocked %s",
							"file link from web page");
						webkit_policy_decision_ignore(decision);
						return TRUE;
					}
				}
			}

			// Extract host from URI for domain blocking.
			GUri* parsed = g_uri_parse(uri, G_URI_FLAGS_NONE, nullptr);
			if (parsed) {
				const char* host = g_uri_get_host(parsed);
				if (host) {
					std::lock_guard<std::mutex> lock(self->fBlockedMutex);
					if (IsBlockedDomain(host, self->fBlockedDomains)) {
						log_info("WebKitBridge: blocked %s", host);
						webkit_policy_decision_ignore(decision);
						g_uri_unref(parsed);
						return TRUE;
					}
				}
				g_uri_unref(parsed);
			}
		}

		// Re-apply the extension set before the document loads: this
		// runs on the GLib thread, ahead of the provisional load.
		if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION
			&& uri != nullptr && self->onNavigationStarting != nullptr)
			self->onNavigationStarting(uri);

		// Popups and target=_blank open in a host window: WebKit never
		// creates the new view itself, so the decision is always ignored
		// and the host is asked to open the URL. Web pages may pop up
		// web pages only: a file: popup would make the host display a
		// local file on the page's say-so.
		if (type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {
			if (self->onNewWindowRequested && uri != nullptr
				&& (g_str_has_prefix(uri, "http:")
					|| g_str_has_prefix(uri, "https:")
					|| g_str_has_prefix(uri, "about:")))
				self->onNewWindowRequested(uri);
			webkit_policy_decision_ignore(decision);
			return TRUE;
		}
	}

	// A response WebKit cannot show (archives, installers, binaries) or one
	// the server marks as an attachment becomes a download; "use" would try
	// to render it in the page and nothing would happen.
	if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) {
		WebKitResponsePolicyDecision* response
			= WEBKIT_RESPONSE_POLICY_DECISION(decision);
		WebKitURIResponse* uriResponse
			= webkit_response_policy_decision_get_response(response);
		const char* disposition = NULL;
		SoupMessageHeaders* headers
			= webkit_uri_response_get_http_headers(uriResponse);
		if (headers != NULL)
			disposition = soup_message_headers_get_one(headers,
				"Content-Disposition");
		bool attachment = disposition != NULL
			&& g_ascii_strncasecmp(disposition, "attachment", 10) == 0;

		// Subframes (ads, trackers, empty 204 replies) never download.
		if (!webkit_response_policy_decision_is_main_frame_main_resource(
				response)) {
			if (!webkit_response_policy_decision_is_mime_type_supported(
					response))
				webkit_policy_decision_ignore(decision);
			else
				webkit_policy_decision_use(decision);
			return TRUE;
		}
		guint status = webkit_uri_response_get_status_code(uriResponse);
		if (status == 204 || status == 205) {
			webkit_policy_decision_ignore(decision);
			return TRUE;
		}

		// No in-tree PDF viewer: anything WebKit cannot render,
		// PDFs included, becomes a download. A missing or text type
		// (service worker replies) is left to WebKit's sniffing.
		const char* mime = webkit_uri_response_get_mime_type(uriResponse);
		bool sniff = mime == NULL || mime[0] == '\0'
			|| g_str_has_prefix(mime, "text/");
		if (attachment
			|| (!sniff
				&& !webkit_response_policy_decision_is_mime_type_supported(
					response))) {
			webkit_policy_decision_download(decision);
			return TRUE;
		}
	}

	webkit_policy_decision_use(decision);
	return TRUE;
}


gboolean
WebKitBridge::_OnScriptDialog(WebKitWebView*, WebKitScriptDialog* dialog,
	gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);
	const char* msg = webkit_script_dialog_get_message(dialog);
	std::string message = msg ? msg : "";

	// The handlers block the GLib thread until the host answered: WebKit
	// needs the result before the handler returns.
	switch (webkit_script_dialog_get_dialog_type(dialog)) {
		case WEBKIT_SCRIPT_DIALOG_ALERT:
			if (self->onAlert) self->onAlert(message);
			break;

		case WEBKIT_SCRIPT_DIALOG_CONFIRM:
			if (self->onConfirm)
				webkit_script_dialog_confirm_set_confirmed(dialog,
					self->onConfirm(message));
			break;

		case WEBKIT_SCRIPT_DIALOG_PROMPT:
		{
			const char* def =
				webkit_script_dialog_prompt_get_default_text(dialog);
			if (self->onPrompt) {
				std::string result =
					self->onPrompt(message, def ? def : "");
				webkit_script_dialog_prompt_set_text(dialog,
					result.c_str());
			}
			break;
		}

		default:
			return FALSE;
	}
	return TRUE;
}


gboolean
WebKitBridge::_OnPermissionRequest(WebKitWebView* view,
	WebKitPermissionRequest* request, gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);

	if (WEBKIT_IS_NOTIFICATION_PERMISSION_REQUEST(request)) {
		const char* uri = webkit_web_view_get_uri(view);
		bool allow = false;
		if (self->fNotificationPermissionHandler != nullptr)
			allow = self->fNotificationPermissionHandler(
				uri != NULL ? uri : "");
		if (allow)
			webkit_permission_request_allow(request);
		else
			webkit_permission_request_deny(request);
		return TRUE;
	}

	// Everything else (geolocation, media devices, ...) is denied: the
	// host has no UI for it yet.
	webkit_permission_request_deny(request);
	return TRUE;
}


void
WebKitBridge::_OnMouseTargetChanged(WebKitWebView* view,
	WebKitHitTestResult* hitTest, guint modifiers, gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);
	if (hitTest == NULL)
		return;

	guint context = webkit_hit_test_result_get_context(hitTest);
	const char* link = webkit_hit_test_result_get_link_uri(hitTest);
	const char* image = webkit_hit_test_result_get_image_uri(hitTest);

	if (self->onHoverChanged)
		self->onHoverChanged(link != NULL ? link : "",
			image != NULL ? image : "");

	if (self->onCursorChanged) {
		// Resize cursors belong to the embedder's window chrome:
		// WebKit's hit test reports page targets only.
		int32 cursorId = B_CURSOR_ID_SYSTEM_DEFAULT;
		if ((context & WEBKIT_HIT_TEST_RESULT_CONTEXT_EDITABLE) != 0)
			cursorId = B_CURSOR_ID_I_BEAM;
		else if ((context & WEBKIT_HIT_TEST_RESULT_CONTEXT_LINK) != 0)
			cursorId = B_CURSOR_ID_FOLLOW_LINK;
		else if ((context & WEBKIT_HIT_TEST_RESULT_CONTEXT_SCROLLBAR) != 0)
			cursorId = B_CURSOR_ID_SYSTEM_DEFAULT;
		self->onCursorChanged(cursorId);
	}
}


gboolean
WebKitBridge::_OnContextMenu(WebKitWebView*, WebKitContextMenu* menu,
	WebKitHitTestResult* hitTest, gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);

	std::string link;
	std::string image;
	if (hitTest != NULL) {
		const char* linkUri = webkit_hit_test_result_get_link_uri(hitTest);
		const char* imageUri = webkit_hit_test_result_get_image_uri(hitTest);
		if (linkUri != NULL)
			link = linkUri;
		if (imageUri != NULL)
			image = imageUri;
	}

	// Suppress WebKit's own menu; the host shows a BPopUpMenu instead.
	if (self->onContextMenu)
		self->onContextMenu(link, image, 0, 0);
	return TRUE;
}


void
WebKitBridge::_OnWebProcessTerminated(WebKitWebView* view,
	WebKitWebProcessTerminationReason reason, gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);
	if (reason == WEBKIT_WEB_PROCESS_TERMINATED_BY_API) {
		log_info("WebKitBridge: web process terminated on request");
		return;
	}
	log_error("WebKitBridge: web process %s",
		reason == WEBKIT_WEB_PROCESS_EXCEEDED_MEMORY_LIMIT
			? "exceeded its memory limit" : "crashed");
	if (self->fCrashReported)
		return;
	self->fCrashReported = true;
	{
		std::lock_guard<std::mutex> lock(self->fStateMutex);
		self->fCachedIsLoading = false;
	}
	if (self->onWebProcessCrashed)
		self->onWebProcessCrashed();
}


/* static */ bool
WebKitBridge::_OnBackendFullscreen(void* data, bool enable)
{
	auto* self = static_cast<WebKitBridge*>(data);
	if (self->onFullscreenChanged == nullptr)
		return false;
	self->onFullscreenChanged(enable);
	return true;
}


gboolean
WebKitBridge::_OnEnterFullscreen(WebKitWebView*, gpointer)
{
	// TRUE would veto the switch; the backend handler drives it.
	return FALSE;
}


gboolean
WebKitBridge::_OnLeaveFullscreen(WebKitWebView*, gpointer)
{
	return FALSE;
}


gboolean
WebKitBridge::_OnRunFileChooser(WebKitWebView*, WebKitFileChooserRequest* request,
	gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);

	// The host shows a BFilePanel on its window thread and answers
	// asynchronously; returning TRUE takes the default away.
	g_object_ref(request);
	bool handled = false;
	if (self->onRunFileChooser)
		handled = self->onRunFileChooser(request);
	if (!handled) {
		webkit_file_chooser_request_select_files(request, NULL);
		g_object_unref(request);
	}
	return TRUE;
}


gboolean
WebKitBridge::_OnShowNotification(WebKitWebView*, WebKitNotification* notification,
	gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);
	const char* title = webkit_notification_get_title(notification);
	const char* body = webkit_notification_get_body(notification);
	if (self->onShowNotification)
		self->onShowNotification(title != NULL ? title : "",
			body != NULL ? body : "");
	// Keep the notification displayed; close would need a click handler.
	return TRUE;
}


//	#pragma mark - Cached state getters


bool
WebKitBridge::CanGoBack() const
{
	std::lock_guard<std::mutex> lock(fStateMutex);
	return fCachedCanGoBack;
}


bool
WebKitBridge::CanGoForward() const
{
	std::lock_guard<std::mutex> lock(fStateMutex);
	return fCachedCanGoForward;
}


std::string
WebKitBridge::CurrentURL() const
{
	std::lock_guard<std::mutex> lock(fStateMutex);
	return fCachedURL;
}


std::string
WebKitBridge::Title() const
{
	std::lock_guard<std::mutex> lock(fStateMutex);
	return fCachedTitle;
}


double
WebKitBridge::LoadProgress() const
{
	std::lock_guard<std::mutex> lock(fStateMutex);
	return fCachedProgress;
}


bool
WebKitBridge::IsLoading() const
{
	std::lock_guard<std::mutex> lock(fStateMutex);
	return fCachedIsLoading;
}


void
WebKitBridge::GetTLSInfo(BPrivate::WebTLSInfo* out) const
{
	if (out == NULL)
		return;
	std::lock_guard<std::mutex> lock(fStateMutex);
	*out = tlsInfo;
}


//	#pragma mark - Mutating calls (marshalled to GLib thread)


void
WebKitBridge::LoadURL(const std::string& url)
{
	log_info("WebKitBridge::LoadURL(%s)", url.c_str());
	struct Args { WebKitWebView* v; std::string url; };
	auto* a = new Args{webView, url};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		webkit_web_view_load_uri(a->v, a->url.c_str());
		delete a;
		return G_SOURCE_REMOVE;
	}, a);
}


void
WebKitBridge::LoadHTML(const std::string& html, const std::string& baseURL)
{
	struct Args { WebKitBridge* b; std::string html; std::string base; };
	auto* a = new Args{this, html, baseURL};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		a->b->fHTML = a->html;
		a->b->fHTMLBase = a->base;
		webkit_web_view_load_html(a->b->webView, a->html.c_str(),
			a->base.empty() ? nullptr : a->base.c_str());
		delete a;
		return G_SOURCE_REMOVE;
	}, a);
}


void
WebKitBridge::Reload(bool bypassCache)
{
	struct Args { WebKitBridge* b; bool bypass; };
	auto* a = new Args{this, bypassCache};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		WebKitBridge* b = a->b;
		const char* uri = webkit_web_view_get_uri(b->webView);
		if (!b->fHTML.empty() && uri != nullptr && b->fHTMLBase == uri) {
			webkit_web_view_load_html(b->webView, b->fHTML.c_str(),
				b->fHTMLBase.c_str());
		} else if (a->bypass)
			webkit_web_view_reload_bypass_cache(b->webView);
		else
			webkit_web_view_reload(b->webView);
		delete a;
		return G_SOURCE_REMOVE;
	}, a);
}


void
WebKitBridge::Stop()
{
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		webkit_web_view_stop_loading(static_cast<WebKitWebView*>(d));
		return G_SOURCE_REMOVE;
	}, webView);
}


void
WebKitBridge::GoBack()
{
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		webkit_web_view_go_back(static_cast<WebKitWebView*>(d));
		return G_SOURCE_REMOVE;
	}, webView);
}


void
WebKitBridge::GoForward()
{
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		webkit_web_view_go_forward(static_cast<WebKitWebView*>(d));
		return G_SOURCE_REMOVE;
	}, webView);
}


void
WebKitBridge::EvaluateJS(const std::string& script,
	std::function<void(const std::string&, bool)> cb)
{
	struct Args {
		WebKitWebView* v;
		std::string script;
		std::function<void(const std::string&, bool)> cb;
	};
	auto* a = new Args{webView, script, cb};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		webkit_web_view_evaluate_javascript(a->v,
			a->script.c_str(), -1, nullptr, nullptr, nullptr,
			[](GObject* obj, GAsyncResult* res, gpointer cbData) {
				auto* cbArgs = static_cast<Args*>(cbData);
				GError* error = nullptr;
				JSCValue* val = webkit_web_view_evaluate_javascript_finish(
					WEBKIT_WEB_VIEW(obj), res, &error);
				if (error) {
					if (cbArgs->cb) cbArgs->cb("", true);
					g_error_free(error);
				} else if (val) {
					gchar* str = jsc_value_to_string(val);
					if (cbArgs->cb) cbArgs->cb(str ? str : "", false);
					g_free(str);
					g_object_unref(val);
				} else if (cbArgs->cb) {
					cbArgs->cb("", true);
				}
				delete cbArgs;
			}, a);
		return G_SOURCE_REMOVE;
	}, a);
}


void
WebKitBridge::ClearWebsiteData(const std::string& origin)
{
	struct Args {
		WebKitWebView* v;
		std::string origin;
	};
	auto* a = new Args{webView, origin};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		WebKitNetworkSession* session
			= webkit_web_view_get_network_session(a->v);
		WebKitWebsiteDataManager* manager = session != NULL
			? webkit_network_session_get_website_data_manager(session)
			: NULL;
		if (manager == NULL
			|| webkit_website_data_manager_is_ephemeral(manager)) {
			delete a;
			return G_SOURCE_REMOVE;
		}

		webkit_website_data_manager_fetch(manager,
			WEBKIT_WEBSITE_DATA_ALL, NULL,
			[](GObject* object, GAsyncResult* result, gpointer cbData) {
				auto* a = static_cast<Args*>(cbData);
				WebKitWebsiteDataManager* manager
					= WEBKIT_WEBSITE_DATA_MANAGER(object);
				GError* error = NULL;
				GList* data = webkit_website_data_manager_fetch_finish(
					manager, result, &error);
				if (error != NULL) {
					g_error_free(error);
					delete a;
					return;
				}

				// Keep the matching sites only; an empty origin
				// clears everything.
				GList* kept = NULL;
				for (GList* item = data; item != NULL; item = item->next) {
					WebKitWebsiteData* site
						= (WebKitWebsiteData*)item->data;
					const char* name
						= webkit_website_data_get_name(site);
					if (a->origin.empty()
						|| (name != NULL && a->origin == name)) {
						kept = g_list_append(kept, site);
					} else
						webkit_website_data_unref(site);
				}
				g_list_free(data);

				if (kept == NULL) {
					delete a;
					return;
				}

				webkit_website_data_manager_remove(manager,
					WEBKIT_WEBSITE_DATA_ALL, kept, NULL,
					[](GObject* object, GAsyncResult* result,
						gpointer cbData) {
						GError* error = NULL;
						webkit_website_data_manager_remove_finish(
							WEBKIT_WEBSITE_DATA_MANAGER(object),
							result, &error);
						if (error != NULL)
							g_error_free(error);
						g_list_free_full((GList*)cbData,
							(GDestroyNotify)webkit_website_data_unref);
					}, kept);
				delete a;
			}, a);
		return G_SOURCE_REMOVE;
	}, a);
}


void
WebKitBridge::AddUserScript(const std::string& js, bool atDocStart)
{
	struct Args {
		WebKitBridge* self;
		WebKitWebView* v;
		std::string js;
		bool atStart;
	};
	auto* a = new Args{this, webView, js, atDocStart};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		WebKitUserContentManager* ucm =
			webkit_web_view_get_user_content_manager(a->v);
		// Replace a previous copy of the same script: settings changes
		// re-add it and one copy is enough.
		auto it = a->self->fUserScripts.find(a->js);
		if (it != a->self->fUserScripts.end()) {
			webkit_user_content_manager_remove_script(ucm, it->second);
			webkit_user_script_unref(it->second);
			a->self->fUserScripts.erase(it);
		}
		WebKitUserScript* script = webkit_user_script_new(
			a->js.c_str(),
			WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
			a->atStart
				? WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START
				: WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END,
			nullptr, nullptr);
		webkit_user_content_manager_add_script(ucm, script);
		a->self->fUserScripts[a->js] = script;
		delete a;
		return G_SOURCE_REMOVE;
	}, a);
}


void
WebKitBridge::AddUserStyleSheet(const std::string& css)
{
	struct Args { WebKitWebView* v; std::string css; };
	auto* a = new Args{webView, css};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		WebKitUserContentManager* ucm =
			webkit_web_view_get_user_content_manager(a->v);
		WebKitUserStyleSheet* sheet = webkit_user_style_sheet_new(
			a->css.c_str(),
			WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
			WEBKIT_USER_STYLE_LEVEL_USER,
			nullptr, nullptr);
		webkit_user_content_manager_add_style_sheet(ucm, sheet);
		webkit_user_style_sheet_unref(sheet);
		delete a;
		return G_SOURCE_REMOVE;
	}, a);
}


static void
_OnScriptMessage(WebKitUserContentManager*, JSCValue* value, gpointer data)
{
	auto* binding = static_cast<WebKitBridge::ScriptMessageBinding*>(data);
	if (binding == nullptr || !binding->callback)
		return;
	gchar* text = jsc_value_to_string(value);
	binding->callback(text != nullptr ? text : "");
	g_free(text);
}


void
WebKitBridge::RegisterScriptMessageHandler(const std::string& name,
	std::function<void(const std::string&)> cb)
{
	if (!fValid || webView == nullptr || !cb)
		return;

	auto owned = std::make_unique<ScriptMessageBinding>();
	owned->callback = cb;
	owned->name = name;
	ScriptMessageBinding* binding = owned.get();
	fScriptBindings.push_back(std::move(owned));

	struct Args {
		WebKitWebView*			view;
		ScriptMessageBinding*	binding;
	};
	auto* a = new Args{webView, binding};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		WebKitUserContentManager* ucm =
			webkit_web_view_get_user_content_manager(a->view);
		std::string signal = "script-message-received::" + a->binding->name;
		g_signal_connect(ucm, signal.c_str(),
			G_CALLBACK(_OnScriptMessage), a->binding);
		webkit_user_content_manager_register_script_message_handler(
			ucm, a->binding->name.c_str(), nullptr);
		delete a;
		return G_SOURCE_REMOVE;
	}, a);
}


//	#pragma mark - Extensions


void
WebKitBridge::SetGMExtensions(BWebExtensions* extensions)
{
	// Only views with an extension registry get a GM.* channel; the
	// handlers register per extension when its scripts are applied.
	fGMExtensions = extensions;
}


// Registers the with-reply handler for one GM extension, bound to its
// own script world, so a call serves that extension's id alone. GLib
// thread.
void
WebKitBridge::_EnsureGMHandler(const std::string& ext)
{
	for (const auto& binding : fGMMessageBindings) {
		if (binding->id == ext)
			return;
	}
	auto owned = std::make_unique<GMMessageBinding>();
	owned->self = this;
	owned->id = ext;
	GMMessageBinding* binding = owned.get();
	fGMMessageBindings.push_back(std::move(owned));

	WebKitUserContentManager* ucm
		= webkit_web_view_get_user_content_manager(webView);
	std::string world = std::string(kUserscriptWorld) + "." + ext;
	std::string name = "netplusGM." + ext;
	// GM.* calls answer synchronously through the reply API; only the
	// extension's own world sees the handler. Connect before the name
	// registers so no call can race the connection.
	std::string signal = "script-message-with-reply-received::" + name;
	g_signal_connect(ucm, signal.c_str(), G_CALLBACK(_OnGMMessage),
		binding);
	webkit_user_content_manager_register_script_message_handler_with_reply(
		ucm, name.c_str(), world.c_str());
}


void
WebKitBridge::SetNavigationStartingHandler(
	std::function<void(const std::string&)> fn)
{
	onNavigationStarting = fn;
}


void
WebKitBridge::PreloadContentFilters(
	const std::vector<WebExtensionFilter>& filters)
{
	if (!fValid)
		return;
	for (const auto& filter : filters) {
		ContentFilterStore::Instance().Get(filter.id, filter.rulesPath,
			[](WebKitUserContentFilter*) {});
	}
}


void
WebKitBridge::SetPageExtensions(
	const std::vector<WebExtensionScript>& scripts,
	const std::vector<WebExtensionStyle>& styles,
	const std::vector<WebExtensionFilter>& filters)
{
	if (!fValid)
		return;
	// Always through the sync path: from the navigation handler we
	// are already on the GLib thread and the re-sync must finish
	// before the policy decision proceeds.
	ProcessManager::Instance().InvokeOnGLibThreadSync([&]() {
		_ApplyPageExtensions(scripts, styles, filters);
	});
}


void
WebKitBridge::_ApplyPageExtensions(
	const std::vector<WebExtensionScript>& scripts,
	const std::vector<WebExtensionStyle>& styles,
	const std::vector<WebExtensionFilter>& filters)
{
	uint64_t generation = ++fExtensionGeneration;
	fBlockedCount.store(0);
	if (onBlockedCountChanged != nullptr)
		onBlockedCountChanged(0);

	WebKitUserContentManager* ucm
		= webkit_web_view_get_user_content_manager(webView);

	std::map<std::string, WebKitUserScript*> newScripts;
	for (const auto& script : scripts) {
		std::string key = "ext:" + script.id;
		auto it = fPageScripts.find(key);
		if (it != fPageScripts.end()) {
			newScripts[key] = it->second;
			fPageScripts.erase(it);
			continue;
		}
		WebKitUserScriptInjectionTime when = script.atDocumentStart
			? WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START
			: WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END;
		// GM scripts run in their own world per extension, the only one
		// that can reach their netplusGM.<id> handler; the rest share
		// the page world as before.
		WebKitUserScript* userScript = NULL;
		if (script.isolated) {
			std::string world = std::string(kUserscriptWorld)
				+ "." + script.id;
			_EnsureGMHandler(script.id);
			userScript = webkit_user_script_new_for_world(
				script.source.c_str(),
				WEBKIT_USER_CONTENT_INJECT_TOP_FRAME, when,
				world.c_str(), nullptr, nullptr);
		} else {
			userScript = webkit_user_script_new(script.source.c_str(),
				WEBKIT_USER_CONTENT_INJECT_TOP_FRAME, when,
				nullptr, nullptr);
		}
		webkit_user_content_manager_add_script(ucm, userScript);
		newScripts[key] = userScript;
	}
	for (auto& stale : fPageScripts) {
		if (stale.second != nullptr) {
			webkit_user_content_manager_remove_script(ucm,
				stale.second);
			webkit_user_script_unref(stale.second);
		}
	}
	fPageScripts.swap(newScripts);

	std::map<std::string, WebKitUserStyleSheet*> newStyles;
	for (const auto& style : styles) {
		std::string key = "ext:" + style.id;
		auto it = fPageStyles.find(key);
		if (it != fPageStyles.end()) {
			newStyles[key] = it->second;
			fPageStyles.erase(it);
			continue;
		}
		WebKitUserStyleSheet* sheet = webkit_user_style_sheet_new(
			style.css.c_str(),
			WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
			WEBKIT_USER_STYLE_LEVEL_USER,
			nullptr, nullptr);
		webkit_user_content_manager_add_style_sheet(ucm, sheet);
		newStyles[key] = sheet;
	}
	for (auto& stale : fPageStyles) {
		if (stale.second != nullptr) {
			webkit_user_content_manager_remove_style_sheet(ucm,
				stale.second);
			webkit_user_style_sheet_unref(stale.second);
		}
	}
	fPageStyles.swap(newStyles);

	// Filters: the attach set is rebuilt in full whenever it changes
	// (remove_all_filters is the only removal the API offers).
	std::map<std::string, std::string> wanted;
	for (const auto& filter : filters)
		wanted[filter.id] = filter.rulesPath;
	bool changed = wanted.size() != fPageFilters.size();
	if (!changed) {
		for (const auto& entry : wanted) {
			if (fPageFilters.find(entry.first) == fPageFilters.end()) {
				changed = true;
				break;
			}
		}
	}
	if (!changed)
		return;
	for (auto& stale : fPageFilters) {
		if (stale.second != nullptr)
			webkit_user_content_filter_unref(stale.second);
	}
	fPageFilters.clear();
	webkit_user_content_manager_remove_all_filters(ucm);
	for (const auto& entry : wanted) {
		std::string id = entry.first;
		ContentFilterStore::Instance().Get(entry.first, entry.second,
			[this, generation, id](WebKitUserContentFilter* filter) {
				if (filter == nullptr || !fAlive->load()
					|| generation != fExtensionGeneration.load())
					return;
				WebKitUserContentManager* manager
					= webkit_web_view_get_user_content_manager(webView);
				webkit_user_content_manager_add_filter(manager, filter);
				webkit_user_content_filter_ref(filter);
				fPageFilters[id] = filter;
			});
	}
}


// Tied to a resource's "failed" signal; the alive flag guards against the
// bridge going away while the resource is still around.
struct WebKitBridge::ResourceWatch {
	WebKitBridge*						bridge;
	std::shared_ptr<std::atomic<bool> >	alive;
};


void
WebKitBridge::_OnResourceLoadStarted(WebKitWebView*, WebKitWebResource* resource,
	WebKitURIRequest*, gpointer data)
{
	auto* self = static_cast<WebKitBridge*>(data);
	// The tally only matters while the host shows it.
	if (!self->onBlockedCountChanged)
		return;
	auto* watch = new ResourceWatch{self, self->fAlive};
	g_signal_connect_data(resource, "failed",
		G_CALLBACK(_OnResourceFailed), watch,
		[](gpointer d, GClosure*) { delete static_cast<ResourceWatch*>(d); },
		(GConnectFlags)0);
}


void
WebKitBridge::_OnResourceFailed(WebKitWebResource*, GError*, gpointer data)
{
	auto* watch = static_cast<ResourceWatch*>(data);
	if (!watch->alive->load())
		return;
	WebKitBridge* self = watch->bridge;
	int32_t count = ++self->fBlockedCount;
	if (self->onBlockedCountChanged != nullptr)
		self->onBlockedCountChanged(count);
}


//	#pragma mark - GM.*


using namespace BPrivate::Network;


// Single-shot fetch for GM.xmlHttpRequest; blocks its fetch thread for
// the duration, never the GLib thread.
class _GMFetchListener : public BUrlProtocolListener {
public:
								_GMFetchListener()
									:
									fStatus(0),
									fSuccess(false)
								{
									fDone = create_sem(0, "netplus-gm-xhr");
								}

								~_GMFetchListener()
								{
									delete_sem(fDone);
								}

	virtual	void				ResponseStarted(BUrlRequest* caller)
								{
									BHttpResult* result = dynamic_cast<
										BHttpResult*>(const_cast<BUrlResult*>(
										&caller->Result()));
									if (result != NULL)
										fStatus = result->StatusCode();
								}

	virtual	void				RequestCompleted(BUrlRequest*, bool success)
								{
									fSuccess = success;
									release_sem(fDone);
								}

			sem_id				fDone;
			int32				fStatus;
			bool				fSuccess;
};



/*!	The GM fetch only goes to the public web: http and https, to a host
	that resolves to no local address. Returns an error for the reply, or
	an empty string when the URL may be fetched. This only rejects early:
	a name that resolves to a public address here and to a local one at
	connect time (DNS rebinding) is caught by the connect gate
	(_GMFetchAddressAllowed), not here. Redirects are not followed for
	the same reason.
*/
static std::string
_GMCheckFetchTarget(const BUrl& url)
{
	BString scheme = url.Protocol();
	scheme.ToLower();
	if (scheme != "http" && scheme != "https")
		return "scheme not allowed";
	BString host = url.Host();
	if (host.IsEmpty())
		return "no host";

	// Literal spellings of local hosts first: names, numeric or
	// hex/octal IPv4, IPv6 and mapped IPv4.
	if (BPrivate::GMHostIsBlocked(host.String()))
		return "local address not allowed";

	struct addrinfo hints = {};
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	struct addrinfo* addresses = NULL;
	if (getaddrinfo(host.String(), NULL, &hints, &addresses) != 0
		|| addresses == NULL)
		return "host not found";
	bool local = false;
	for (struct addrinfo* entry = addresses; entry != NULL;
			entry = entry->ai_next) {
		if (_GMIsLocalAddress(entry->ai_addr)) {
			local = true;
			break;
		}
	}
	freeaddrinfo(addresses);
	return local ? "local address not allowed" : "";
}


// Bounds a GM fetch response: a hostile server must not fill memory
// through the bridge. A write past the cap fails and aborts the
// transfer.
static const size_t kGMFetchLimit = 4 * 1024 * 1024;


class _GMCappedOutput : public BMallocIO {
public:
								_GMCappedOutput()
									:
									fOverflow(false)
								{
								}

	virtual	ssize_t				WriteAt(off_t position,
									const void* buffer, size_t size)
								{
									if (position < 0
										|| (uint64)position + size
											> kGMFetchLimit) {
										fOverflow = true;
										return B_ERROR;
									}
									return BMallocIO::WriteAt(position,
										buffer, size);
								}

			bool				fOverflow;
};


// One fetch's buffers; freed only once the request thread wound down
// (the done sem), so nothing writes into freed state. refused records
// that the connect gate turned a local address away.
struct _GMFetchState {
			_GMCappedOutput		output;
			_GMFetchListener	listener;
			bool				refused;
};


// Connect gate for one GM fetch: whatever DNS answered when the request
// resolves, no local address may be reached (see _GMIsLocalAddress).
// Rejects a candidate and lets the request try the next one, so every
// candidate, retries included, passes through here before connecting.
static bool
_GMFetchAddressAllowed(const BNetworkAddress& address, void* cookie)
{
	auto* state = static_cast<_GMFetchState*>(cookie);
	if (_GMIsLocalAddress(&address.SockAddr())) {
		state->refused = true;
		return false;
	}
	return true;
}


static std::string
_GMPerformFetch(const std::string& body)
{
	std::string url = _GMJsonString(body, "url");
	// "method" names the GM call itself; the HTTP verb has its own key.
	std::string method = _GMJsonString(body, "httpMethod");
	std::string data = _GMJsonString(body, "data");
	if (url.empty())
		return "{\"ok\":false,\"error\":\"no url\"}";
	if (!data.empty())
		return "{\"ok\":false,\"error\":\"upload unsupported\"}";
	if (!method.empty() && method != "GET" && method != "HEAD")
		return "{\"ok\":false,\"error\":\"method unsupported\"}";

	BUrl requestUrl;
	requestUrl.SetUrlString(BString(url.c_str()), true);
	std::string refused = _GMCheckFetchTarget(requestUrl);
	if (!refused.empty())
		return "{\"ok\":false,\"error\":\"" + refused + "\"}";
	_GMFetchState* state = new _GMFetchState;
	state->refused = false;
	// A context of its own: no proxy another thread could set on the
	// shared default, and no browser cookies.
	BReference<BUrlContext> context(new(std::nothrow) BUrlContext, true);
	if (!context.IsSet()) {
		delete state;
		return "{\"ok\":false,\"error\":\"no memory\"}";
	}
	BUrlRequest* request = BUrlProtocolRoster::MakeRequest(requestUrl,
		&state->output, &state->listener, context.Get());
	if (request == NULL) {
		delete state;
		return "{\"ok\":false,\"error\":\"unsupported url\"}";
	}
	// A proxy could fetch the intranet on its own; refuse rather than
	// send the request through it.
	if (request->Context() != NULL && request->Context()->UseProxy()) {
		delete request;
		delete state;
		return "{\"ok\":false,\"error\":\"proxy not allowed\"}";
	}
	BHttpRequest* http = dynamic_cast<BHttpRequest*>(request);
	if (http == NULL) {
		delete request;
		delete state;
		return "{\"ok\":false,\"error\":\"unsupported url\"}";
	}
	// A redirect could lead to a local address the check above refused.
	http->SetFollowLocation(false);
	// The check above only rejects early; DNS may answer a local address
	// only when the request connects. Gate every address it connects to,
	// retries included, on _GMIsLocalAddress.
	BHttpRequestSetAddressFilter(http, _GMFetchAddressAllowed, state);

	if (request->Run() < B_OK) {
		delete request;
		delete state;
		return "{\"ok\":false,\"error\":\"start failed\"}";
	}
	// Ten seconds is the userscript-manager norm; this runs on a
	// fetch thread, so the wait costs the page nothing.
	status_t wait = acquire_sem_etc(state->listener.fDone, 1, B_TIMEOUT,
		10000000);
	if (wait != B_OK) {
		// Stop() only sets a flag: the request thread may still be
		// writing to state. Wait it out here — a fetch thread may
		// block — then free both; the response cap bounds what a
		// stuck fetch holds.
		request->Stop();
		acquire_sem(state->listener.fDone);
		delete request;
		delete state;
		return "{\"ok\":false,\"error\":\"timeout\"}";
	}
	if (state->output.fOverflow) {
		delete request;
		delete state;
		return "{\"ok\":false,\"error\":\"response too large\"}";
	}
	std::string text(static_cast<const char*>(state->output.Buffer()),
		state->output.BufferLength());
	bool success = state->listener.fSuccess;
	int32 status = state->listener.fStatus;
	bool gateRefused = state->refused;
	delete request;
	delete state;

	// A gate refusal has no response of its own; say what failed when
	// nothing else was reached.
	if (!success && gateRefused)
		return "{\"ok\":false,\"error\":\"local address not allowed\"}";

	char header[128];
	snprintf(header, sizeof(header), "{\"ok\":%s,\"status\":%d,",
		success ? "true" : "false", status);
	return std::string(header) + "\"text\":\"" + _GMEscapeJSON(text)
		+ "\"}";
}


// Only an installed, enabled GM userscript may use the bridge. The id
// comes from the handler the call arrived on, never from the body: it
// names the storage directory.
bool
WebKitBridge::_GMAllowed(const std::string& ext) const
{
	return fGMExtensions != NULL && fGMExtensions->AllowsGM(ext.c_str());
}


std::string
WebKitBridge::_HandleGMCall(const std::string& ext, const std::string& body)
{
	std::string method = _GMJsonString(body, "method");
	if (method.empty())
		return "{\"ok\":false,\"error\":\"no method\"}";
	if (!_GMAllowed(ext))
		return "{\"ok\":false,\"error\":\"not allowed\"}";

	// xmlHttpRequest answers from its fetch thread; _OnGMMessage
	// dispatches it before this runs.
	if (method == "getValue") {
		std::string key = _GMJsonString(body, "key");
		std::string value;
		if (!fGMExtensions->GetValue(ext.c_str(), key.c_str(), &value))
			return "{\"ok\":false,\"error\":\"missing\"}";
		return "{\"ok\":true,\"value\":\"" + _GMEscapeJSON(value) + "\"}";
	}
	if (method == "setValue") {
		std::string key = _GMJsonString(body, "key");
		std::string value = _GMJsonString(body, "value");
		if (fGMExtensions->SetValue(ext.c_str(), key.c_str(),
				value.c_str()) != B_OK)
			return "{\"ok\":false,\"error\":\"rejected\"}";
		return "{\"ok\":true}";
	}
	return "{\"ok\":false,\"error\":\"unknown method\"}";
}


// At most this many GM fetches in flight per bridge; past it the page
// hears "busy" at once.
static const int kGMFetchConcurrency = 4;


// One in-flight GM fetch: the reply the GLib thread kept alive and
// what answers it. Owned by the fetch thread, freed by the completion
// on the GLib thread.
struct _GMFetchJob {
	WebKitScriptMessageReply*			reply;
	JSCContext*							context;
	WebKitBridge*						bridge;
	std::shared_ptr<std::atomic<bool> >	alive;
	std::string							body;
	std::string							response;
};


// Answers one GM call and drops nothing: the caller releases its
// reply ref once this returned.
static void
_GMSendReply(WebKitScriptMessageReply* reply, JSCContext* context,
	const std::string& response)
{
	JSCValue* result = jsc_value_new_string(context, response.c_str());
	webkit_script_message_reply_return_value(reply, result);
	g_object_unref(result);
}


// Runs one GM fetch off the GLib thread; the reply is answered from
// the GLib thread once the fetch finished.
void*
WebKitBridge::_GMFetchThreadEntry(void* data)
{
	auto* job = static_cast<_GMFetchJob*>(data);
	job->response = _GMPerformFetch(job->body);
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* job = static_cast<_GMFetchJob*>(d);
		// The bridge may be gone by now; the shared flag makes the
		// test safe and a late completion only releases the reply.
		if (job->alive->load()) {
			job->bridge->fGMFetchCount--;
			_GMSendReply(job->reply, job->context, job->response);
		}
		webkit_script_message_reply_unref(job->reply);
		g_object_unref(job->context);
		delete job;
		return G_SOURCE_REMOVE;
	}, job);
	return NULL;
}


gboolean
WebKitBridge::_OnGMMessage(WebKitUserContentManager*, JSCValue* value,
	WebKitScriptMessageReply* reply, gpointer data)
{
	auto* binding = static_cast<WebKitBridge::GMMessageBinding*>(data);
	gchar* text = jsc_value_to_string(value);
	std::string body = text != nullptr ? text : "";
	g_free(text);
	WebKitBridge* self = binding->self;

	// xmlHttpRequest must not block the GLib thread: the reply and the
	// message context are kept alive, the fetch runs on its own thread
	// and answers when it finishes. getValue and setValue stay
	// synchronous.
	if (_GMJsonString(body, "method") == "xmlHttpRequest") {
		if (!self->_GMAllowed(binding->id)) {
			_GMSendReply(reply, jsc_value_get_context(value),
				"{\"ok\":false,\"error\":\"not allowed\"}");
			return TRUE;
		}
		if (self->fGMFetchCount >= kGMFetchConcurrency) {
			_GMSendReply(reply, jsc_value_get_context(value),
				"{\"ok\":false,\"error\":\"busy\"}");
			return TRUE;
		}
		self->fGMFetchCount++;
		auto* job = new _GMFetchJob;
		job->reply = webkit_script_message_reply_ref(reply);
		job->context = static_cast<JSCContext*>(g_object_ref(
			jsc_value_get_context(value)));
		job->bridge = self;
		job->alive = self->fAlive;
		job->body = std::move(body);
		pthread_t thread;
		if (pthread_create(&thread, nullptr, _GMFetchThreadEntry, job)
				!= 0) {
			// No thread to fetch on: tell the page at once.
			self->fGMFetchCount--;
			_GMSendReply(job->reply, job->context,
				"{\"ok\":false,\"error\":\"busy\"}");
			webkit_script_message_reply_unref(job->reply);
			g_object_unref(job->context);
			delete job;
			return TRUE;
		}
		pthread_detach(thread);
		return TRUE;
	}

	std::string response = self->_HandleGMCall(binding->id, body);
	_GMSendReply(reply, jsc_value_get_context(value), response);
	return TRUE;
}


void
WebKitBridge::Resize(int width, int height)
{
	fPendingSize.store(((uint64_t)(uint32_t)width << 32) | (uint32_t)height);
	if (fResizeScheduled.exchange(true))
		return;

	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* self = static_cast<WebKitBridge*>(d);
		// Clear before reading so a size posted meanwhile queues a new task.
		self->fResizeScheduled.store(false);
		uint64_t size = self->fPendingSize.load();
		int w = (int)(size >> 32);
		int h = (int)(size & 0xffffffffu);
		self->compositor->Resize(w, h);
#ifdef HAS_WPE_PLATFORM
		// The host window owns the size: report it to the toplevel and
		// the view so WebKit re-lays out at the new geometry.
		if (self->wpeView != nullptr) {
			wpe_view_resized(self->wpeView, w, h);
			WPEToplevel* toplevel = wpe_view_get_toplevel(self->wpeView);
			if (toplevel != nullptr)
				wpe_toplevel_resized(toplevel, w, h);
		}
#else
		wpe_view_backend_dispatch_set_size(self->backend,
			(uint32_t)w, (uint32_t)h);
		// A completion lost across the size change would stall WebKit;
		// an extra one with no frame pending is ignored.
		self->compositor->ScheduleFrameComplete();
#endif
		return G_SOURCE_REMOVE;
	}, this);
}


void
WebKitBridge::HandleFocusChange(bool focused)
{
	struct FocusArgs { FocusAndCursorAdapter* f; bool focused; };
	auto* fa = new FocusArgs{focusAdapter.get(), focused};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<FocusArgs*>(d);
		a->f->SetFocused(a->focused);
		delete a;
		return G_SOURCE_REMOVE;
	}, fa);
}


void
WebKitBridge::SetBlockedDomains(const std::vector<std::string>& domains)
{
	std::lock_guard<std::mutex> lock(fBlockedMutex);
	fBlockedDomains = domains;
}


void
WebKitBridge::SetJavaScriptEnabled(bool enabled)
{
	struct Args { WebKitSettings* s; bool enabled; };
	auto* a = new Args{settings, enabled};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		webkit_settings_set_enable_javascript(a->s, a->enabled);
		delete a;
		return G_SOURCE_REMOVE;
	}, a);
}


void
WebKitBridge::SetImagesEnabled(bool enabled)
{
	struct Args { WebKitSettings* s; bool enabled; };
	auto* a = new Args{settings, enabled};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		webkit_settings_set_auto_load_images(a->s, a->enabled);
		delete a;
		return G_SOURCE_REMOVE;
	}, a);
}


void
WebKitBridge::SetUserAgentSuffix(const std::string& suffix)
{
	struct Args { WebKitSettings* s; std::string suffix; };
	auto* a = new Args{settings, suffix};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		if (a->suffix.empty()) {
			webkit_settings_set_user_agent(a->s,
				"Mozilla/5.0 (Linux; X11) "
				"AppleWebKit/605.1.15 (KHTML, like Gecko) "
				"Version/17.4 Safari/605.1.15 NetPlus/0.5");
		} else {
			std::string ua =
				"Mozilla/5.0 (Linux; X11) "
				"AppleWebKit/605.1.15 (KHTML, like Gecko) "
				"Version/17.4 Safari/605.1.15 NetPlus/0.5 " + a->suffix;
			webkit_settings_set_user_agent(a->s, ua.c_str());
		}
		delete a;
		return G_SOURCE_REMOVE;
	}, a);
}


void
WebKitBridge::SetZoomLevel(double zoom)
{
	struct Args { WebKitWebView* v; double zoom; };
	auto* a = new Args{webView, zoom};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		webkit_web_view_set_zoom_level(a->v, a->zoom);
		delete a;
		return G_SOURCE_REMOVE;
	}, a);
}


void
WebKitBridge::Cut()
{
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		webkit_web_view_execute_editing_command(
			static_cast<WebKitWebView*>(d), "Cut");
		return G_SOURCE_REMOVE;
	}, webView);
}


void
WebKitBridge::Copy()
{
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		webkit_web_view_execute_editing_command(
			static_cast<WebKitWebView*>(d), "Copy");
		return G_SOURCE_REMOVE;
	}, webView);
}


void
WebKitBridge::Paste()
{
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		webkit_web_view_execute_editing_command(
			static_cast<WebKitWebView*>(d), "Paste");
		return G_SOURCE_REMOVE;
	}, webView);
}


void
WebKitBridge::PasteText(const std::string& text)
{
	struct Args { WebKitWebView* v; std::string text; };
	auto* a = new Args{webView, text};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		webkit_web_view_execute_editing_command_with_argument(a->v,
			"InsertText", a->text.c_str());
		delete a;
		return G_SOURCE_REMOVE;
	}, a);
}


void
WebKitBridge::GetSelectedText(std::function<void(const std::string&)> cb)
{
	EvaluateJS("String(window.getSelection())",
		[cb](const std::string& value, bool /*error*/) {
			if (cb)
				cb(value);
		});
}


void
WebKitBridge::SelectAll()
{
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		webkit_web_view_execute_editing_command(
			static_cast<WebKitWebView*>(d), "SelectAll");
		return G_SOURCE_REMOVE;
	}, webView);
}


void
WebKitBridge::DownloadURI(const std::string& uri,
	const std::string& destination)
{
	struct Args {
		WebKitWebView* view;
		DownloadHandler* handler;
		std::string uri;
		std::string destination;
	};
	auto* a = new Args{webView, downloadHandler, uri, destination};
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* a = static_cast<Args*>(d);
		WebKitNetworkSession* session
			= webkit_web_view_get_network_session(a->view);
		if (!a->destination.empty())
			a->handler->SetDestinationOverride(a->uri, a->destination);
		webkit_network_session_download_uri(session, a->uri.c_str());
		delete a;
		return G_SOURCE_REMOVE;
	}, a);
}


void
WebKitBridge::NotifyDidEnterFullscreen()
{
#ifdef HAS_WPE_PLATFORM
	// The window is full screen now: tell WebKit through the toplevel
	// state, which completes its enter-fullscreen transition.
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* self = static_cast<WebKitBridge*>(d);
		if (self->wpeView == nullptr)
			return G_SOURCE_REMOVE;
		WPEToplevel* toplevel = wpe_view_get_toplevel(self->wpeView);
		if (toplevel != nullptr) {
			wpe_toplevel_state_changed(toplevel,
				static_cast<WPEToplevelState>(
					wpe_toplevel_get_state(toplevel)
					| WPE_TOPLEVEL_STATE_FULLSCREEN));
		}
		return G_SOURCE_REMOVE;
	}, this);
#else
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		wpe_view_backend_dispatch_did_enter_fullscreen(
			static_cast<wpe_view_backend*>(d));
		return G_SOURCE_REMOVE;
	}, backend);
#endif
}


void
WebKitBridge::NotifyDidExitFullscreen()
{
#ifdef HAS_WPE_PLATFORM
	// Drop the full screen flag: WebKit asks the page to leave full
	// screen when the toplevel leaves while it is in it.
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* self = static_cast<WebKitBridge*>(d);
		if (self->wpeView == nullptr)
			return G_SOURCE_REMOVE;
		WPEToplevel* toplevel = wpe_view_get_toplevel(self->wpeView);
		if (toplevel != nullptr) {
			wpe_toplevel_state_changed(toplevel,
				static_cast<WPEToplevelState>(
					wpe_toplevel_get_state(toplevel)
					& ~WPE_TOPLEVEL_STATE_FULLSCREEN));
		}
		return G_SOURCE_REMOVE;
	}, this);
#else
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		wpe_view_backend_dispatch_did_exit_fullscreen(
			static_cast<wpe_view_backend*>(d));
		return G_SOURCE_REMOVE;
	}, backend);
#endif
}


void
WebKitBridge::RequestExitFullscreen()
{
#ifdef HAS_WPE_PLATFORM
	// Escape: ask the toplevel to leave full screen. That runs the
	// set_fullscreen vfunc, the window drops out, and the state change
	// above tells WebKit.
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		auto* self = static_cast<WebKitBridge*>(d);
		if (self->wpeView == nullptr)
			return G_SOURCE_REMOVE;
		WPEToplevel* toplevel = wpe_view_get_toplevel(self->wpeView);
		if (toplevel != nullptr)
			wpe_toplevel_unfullscreen(toplevel);
		return G_SOURCE_REMOVE;
	}, this);
#else
	ProcessManager::Instance().InvokeOnGLibThread([](void* d) -> gboolean {
		wpe_view_backend_dispatch_request_exit_fullscreen(
			static_cast<wpe_view_backend*>(d));
		return G_SOURCE_REMOVE;
	}, backend);
#endif
}


void
WebKitBridge::SetNotificationPermissionHandler(
	std::function<bool(const std::string&)> fn)
{
	fNotificationPermissionHandler = std::move(fn);
}
