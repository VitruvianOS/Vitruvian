/*
 * Copyright 2026, Dario Casalinuovo <b.vitruvio@gmail.com>.
 * Distributed under the terms of the LGPL License.
 */
#ifndef VOS_WEBKIT_BRIDGE_H
#define VOS_WEBKIT_BRIDGE_H


#include <glib.h>
#include <wpe/webkit.h>
#ifdef HAS_WPE_PLATFORM
#include <wpe/wpe-platform.h>
#endif

#include <web/WebExtensions.h>
#include <private/web/WebSecurity.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct CompositorAdapter;
struct FrameNotifier;
struct DownloadEntry;
struct VosPlatformHost;
class DmabufPresenter;
class DownloadHandler;
class FocusAndCursorAdapter;
class NotificationsBridge;
class SessionAdapter;


struct WebKitBridge {
	// Completes in the .cpp; public so the GObject trampoline can
	// name it.
	struct	ScriptMessageBinding;
	struct	GMMessageBinding;
	struct	ResourceWatch;

								WebKitBridge(int width, int height,
									SessionAdapter* session = nullptr,
									int autoplayPolicy = 0,
									DmabufPresenter* presenter = nullptr,
									int profile = 0,
									const char* initialURL = nullptr);
								~WebKitBridge();

			bool				IsValid() const { return fValid; }

			void				LoadURL(const std::string& url);
			void				LoadHTML(const std::string& html,
									const std::string& baseURL);
			void				Reload(bool bypassCache);
			void				Stop();
			void				GoBack();
			void				GoForward();
			void				EvaluateJS(const std::string& script,
									std::function<void(const std::string&, bool)> cb);
			void				AddUserScript(const std::string& js,
									bool atDocStart);
			void				AddUserStyleSheet(const std::string& css);
			void				RegisterScriptMessageHandler(
									const std::string& name,
									std::function<void(const std::string&)> cb);

			// Extension payloads for the current page: keyed by
			// extension id, re-applied on every navigation. Runs
			// synchronously on the GLib thread.
			void				SetPageExtensions(
									const std::vector<WebExtensionScript>& scripts,
									const std::vector<WebExtensionStyle>& styles,
									const std::vector<WebExtensionFilter>& filters);
			// Compiles every enabled filter up front so the first
			// navigation only attaches.
			void				PreloadContentFilters(
									const std::vector<WebExtensionFilter>& filters);
			// GM.* storage host; not owned.
			void				SetGMExtensions(BWebExtensions* extensions);
			// Invoked on the GLib thread inside decide-policy,
			// before the navigation proceeds.
			void				SetNavigationStartingHandler(
									std::function<void(const std::string&)> fn);

			int32_t				BlockedCount() const
									{ return fBlockedCount.load(); }

			// Cached state — safe to call from any thread.
			bool				CanGoBack() const;
			bool				CanGoForward() const;
			std::string			CurrentURL() const;
			std::string			Title() const;
			double				LoadProgress() const;
			bool				IsLoading() const;
			void				GetTLSInfo(BPrivate::WebTLSInfo* out) const;

			// Drops the stored site data of one origin on the GLib
			// thread; an empty origin clears every site.
			void				ClearWebsiteData(const std::string& origin);

			// Coalesced: only the latest size reaches the GLib thread.
			void				Resize(int width, int height);
			void				HandleFocusChange(bool focused);
			void				SetBlockedDomains(
									const std::vector<std::string>& domains);

			// Settings applied from the profile preferences.
			void				SetJavaScriptEnabled(bool enabled);
			void				SetImagesEnabled(bool enabled);
			void				SetUserAgentSuffix(const std::string& suffix);
			void				SetZoomLevel(double zoom);

			// Editing commands routed through WebKit.
			void				Cut();
			void				Copy();
			void				Paste();

			// WPE WebKit has no system clipboard bridge: the text is
			// inserted at the caret instead of asking WebKit to paste.
			void				PasteText(const std::string& text);

			// Resolves with the page selection ("" on failure).
			void				GetSelectedText(
									std::function<void(const std::string&)> cb);

			void				SelectAll();

			// Downloads a URI through the network session; a non-empty
			// destination overrides the default Downloads directory.
			void				DownloadURI(const std::string& uri,
									const std::string& destination);

			// Full-screen video: called after the host window entered or
			// left full-screen, on the GLib thread.
			void				NotifyDidEnterFullscreen();
			void				NotifyDidExitFullscreen();
			// WebKit answers through onFullscreenChanged(false).
			void				RequestExitFullscreen();

			// Resolves true when the user allowed notifications for this
			// permission request; runs on the GLib thread.
			void				SetNotificationPermissionHandler(
									std::function<bool(const std::string&)> fn);

#ifdef HAS_WPE_PLATFORM
	// The WPEView WebKit created from our display; input goes
	// through it. NULL until the WebView exists.
	WPEView*			wpeView;
	WPEDisplay*			fDisplay;
	VosPlatformHost*	fPlatformHost;
#else
	struct	wpe_view_backend*	backend;
#endif

			std::unique_ptr<CompositorAdapter>		compositor;
			std::unique_ptr<FrameNotifier>			notifier;
			// Shared per network session; not owned.
			DownloadHandler*						downloadHandler;
			std::unique_ptr<FocusAndCursorAdapter>	focusAdapter;
			std::unique_ptr<NotificationsBridge>	notifications;

			WebKitWebView*		webView;
			WebKitWebContext*	context;
			WebKitSettings*		settings;

			// All callbacks run on the GLib thread: post, never lock a
			// BWindow from here.
			std::function<void(const std::string&)>	onTitleChanged;
			std::function<void(const std::string&)>	onURLChanged;
			std::function<void(double)>				onProgressChanged;
			std::function<void()>					onLoadFinished;
			std::function<void(const std::string&)>	onLoadFailed;
			std::function<void(const std::string&)>	onAlert;
			std::function<bool(const std::string&)>	onConfirm;
			std::function<std::string(const std::string&,
				const std::string&)>				onPrompt;
			// The host opens the URL in its own window; WebKit never
			// creates the new view itself.
			std::function<void(const std::string&)>	onNewWindowRequested;
			// Hit-test driven: link URI ("" when not over a link), the
			// image URI under the pointer ("" when none).
			std::function<void(const std::string&,
				const std::string&)>				onHoverChanged;
			// Main-frame navigation about to start (decide-policy,
			// GLib thread): re-apply the page extension set.
			std::function<void(const std::string&)>	onNavigationStarting;
			// Navigation veto (decide-policy, GLib thread): false
			// drops the navigation before any provisional load; a
			// vetoed link click is then offered through
			// onNewWindowRequested instead.
			std::function<bool(const std::string&)>	onDecideNavigation;
			// Cursor shape id (B_CURSOR_ID_*) for the current hit target.
			std::function<void(int32)>				onCursorChanged;
			// Cursor shape name from the page ("text", "pointer", ...);
			// WPEPlatform only, the hit-test path covers the FDO build.
			std::function<void(const std::string&)>	onCursorNameChanged;
			// Context menu request with hit URIs; runs on the GLib
			// thread, the receiver posts to its window thread.
			std::function<void(const std::string& linkUri,
				const std::string& imageUri, int32 x, int32 y)>	onContextMenu;
			std::function<void()>					onWebProcessCrashed;
			std::function<void(bool)>				onFullscreenChanged;
			// Script dialogs block the GLib thread until the host
			// answers; std primitives only on both sides.
			std::function<bool(WebKitFileChooserRequest*)>
									onRunFileChooser;
			std::function<void(const std::string& title,
				const std::string& body)>			onShowNotification;
			// Blocked or failed subresource count for the current
			// page; posted after every change, on the GLib thread.
			std::function<void(int32_t)>			onBlockedCountChanged;
			// Download fan-out from the shared per-session handler.
			std::function<void(const struct DownloadEntry&)>
									onDownloadStarted;
			std::function<void(const struct DownloadEntry&)>
									onDownloadProgress;
			std::function<void(const struct DownloadEntry&)>
									onDownloadFinished;
			std::function<void(const struct DownloadEntry&)>
									onDownloadFailed;

private:
			void				_Init(int width, int height,
								SessionAdapter* session,
								int autoplayPolicy,
								DmabufPresenter* presenter,
								int profile, const char* initialURL);
			void				_ConnectSignals();
	static	WebKitWebView*		_FindRelatedView(SessionAdapter* session,
									int profile, const char* initialURL);
			void				_RegisterSite(SessionAdapter* session,
									int profile, const char* initialURL);
			void				_UnregisterSite();
			void				_UpdateSite(const char* uri);
			void				_UpdateCachedNavState();
			// GLib thread only: refreshes tlsInfo from the view.
			void				_UpdateTLSInfo();

			// GLib thread only.
			void				_ApplyPageExtensions(
									const std::vector<WebExtensionScript>& scripts,
									const std::vector<WebExtensionStyle>& styles,
									const std::vector<WebExtensionFilter>& filters);
			std::string			_HandleGMCall(const std::string& ext,
									const std::string& body);
			// Only an installed, enabled GM userscript may use the
			// bridge; the id comes from the handler the call arrived
			// on, never from the body: it names the storage
			// directory.
			bool				_GMAllowed(const std::string& ext) const;
			// One GM fetch on its own thread; takes a _GMFetchJob
			// and answers the reply from the GLib thread.
	static	void*				_GMFetchThreadEntry(void* data);
			// GLib thread only: the with-reply handler for one GM
			// extension, bound to its own script world.
			void				_EnsureGMHandler(const std::string& ext);

			bool				fValid;
			// crash and terminated can both fire for one crash: the
			// error page is loaded once, until the next navigation.
			bool				fCrashReported;

	mutable	std::mutex			fStateMutex;
			std::string			fCachedURL;
			std::string			fCachedTitle;
			double				fCachedProgress;
			bool				fCachedIsLoading;
			bool				fCachedCanGoBack;
			bool				fCachedCanGoForward;
			// TLS state of the current document.
			BPrivate::WebTLSInfo	tlsInfo;

			// Latest requested size (width << 32 | height) and whether a
			// GLib task is already queued to apply it.
			std::atomic<uint64_t>	fPendingSize;
			std::atomic<bool>	fResizeScheduled;

	mutable	std::mutex			fBlockedMutex;
			std::vector<std::string> fBlockedDomains;

	// Script message handler bindings; the user content manager
	// keeps the raw pointer, this owns the objects.
			std::vector<std::unique_ptr<ScriptMessageBinding> >	fScriptBindings;
	// GM handler bindings, one per userscript id.
			std::vector<std::unique_ptr<GMMessageBinding> >	fGMMessageBindings;

			// GLib thread only: scripts in the content manager, keyed
			// by content so a re-add replaces instead of stacking.
			std::map<std::string, WebKitUserScript*> fUserScripts;

			// GLib thread only: the last LoadHTML page, which a reload
			// re-loads; WebKit alone would reload the base URL.
			std::string			fHTML;
			std::string			fHTMLBase;

			// Extension payloads applied for the current page; the
			// maps are keyed "ext:<id>" and re-synced per navigation.
			std::map<std::string, WebKitUserScript*> fPageScripts;
			std::map<std::string, WebKitUserStyleSheet*> fPageStyles;
			std::map<std::string, WebKitUserContentFilter*> fPageFilters;
			// Bumped per re-sync: queued filter compiles that finish
			// after the page moved on drop their result.
			std::atomic<uint64_t>	fExtensionGeneration;
			std::atomic<int32_t>	fBlockedCount;
			// Shared with queued filter callbacks: false once the
			// destructor started, so a late compile touches nothing.
			std::shared_ptr<std::atomic<bool> >	fAlive;
			// GM.* storage host; not owned.
			BWebExtensions*		fGMExtensions;
			// GM fetches in flight, capped so a page cannot flood
			// the bridge; started and finished on the GLib thread
			// only, so no lock.
			int32_t				fGMFetchCount;

			std::function<bool(const std::string&)>
									fNotificationPermissionHandler;

	// GObject signal handlers
	static void		_OnLoadChanged(WebKitWebView*, WebKitLoadEvent, gpointer);
	static void		_OnNotifyTitle(WebKitWebView*, GParamSpec*, gpointer);
	static void		_OnNotifyProgress(WebKitWebView*, GParamSpec*, gpointer);
	static void		_OnNotifyURI(WebKitWebView*, GParamSpec*, gpointer);
	static gboolean	_OnDecidePolicy(WebKitWebView*, WebKitPolicyDecision*,
						WebKitPolicyDecisionType, gpointer);
	static void		_OnResourceLoadStarted(WebKitWebView*, WebKitWebResource*,
						WebKitURIRequest*, gpointer);
	static void		_OnResourceFailed(WebKitWebResource*, GError*, gpointer);
	static gboolean	_OnGMMessage(WebKitUserContentManager*, JSCValue*,
						WebKitScriptMessageReply*, gpointer);
	static gboolean	_OnScriptDialog(WebKitWebView*, WebKitScriptDialog*,
						gpointer);
	static gboolean	_OnPermissionRequest(WebKitWebView*,
						WebKitPermissionRequest*, gpointer);
	static void		_OnMouseTargetChanged(WebKitWebView*,
						WebKitHitTestResult*, guint, gpointer);
	static gboolean	_OnContextMenu(WebKitWebView*, WebKitContextMenu*,
						WebKitHitTestResult*, gpointer);
	static void		_OnWebProcessTerminated(WebKitWebView*,
						WebKitWebProcessTerminationReason, gpointer);
	static bool		_OnBackendFullscreen(void* data, bool enable);
	static gboolean	_OnEnterFullscreen(WebKitWebView*, gpointer);
	static gboolean	_OnLeaveFullscreen(WebKitWebView*, gpointer);
	static gboolean	_OnRunFileChooser(WebKitWebView*,
						WebKitFileChooserRequest*, gpointer);
	static gboolean	_OnShowNotification(WebKitWebView*, WebKitNotification*,
						gpointer);
	static void		_OnLoadFailed(WebKitWebView*, WebKitLoadEvent,
						const gchar*, GError*, gpointer);
	static void		_OnLoadFailedTLSErrors(WebKitWebView*,
						const gchar*, GTlsCertificate*,
						GTlsCertificateFlags, gpointer);
};


#endif // VOS_WEBKIT_BRIDGE_H
