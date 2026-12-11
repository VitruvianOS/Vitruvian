/*
 * Copyright 2026, VitruvianOS Project.
 * Distributed under the terms of the LGPL License.
 */
#ifndef MAIN_WINDOW_H
#define MAIN_WINDOW_H


#include <Messenger.h>
#include <String.h>
#include <Window.h>

#include <map>
#include <string>

#include "DownloadsModel.h"
#include "HistoryStore.h"
#include "InstalledAppStore.h"
#include "WebAppManifest.h"


class BMenuItem;
class BMenu;
class BMenuBar;
class BWebView;
class PanelMenu;
class StatusBarView;
class ToolbarView;


/*!	Handed to the window when it comes up as an installed PWA
	instead of as the browser.
*/
struct PwaLaunchInfo {
	bool		installed = false;
	std::string	id;
	std::string	name;
	std::string	startUrl;
	std::string	display;
	std::string	iconPath;
};


class MainWindow : public BWindow {
public:
								MainWindow(BRect frame, const char* url,
									bool privateWindow,
									const PwaLaunchInfo* pwa = NULL);
	virtual						~MainWindow();

	virtual bool				QuitRequested();
	virtual void				MessageReceived(BMessage* message);
	virtual	void				FrameMoved(BPoint where);
	virtual	void				WindowActivated(bool active);
			void				_ShowDownloadsMenu(BPoint anchor,
									const BRect& toggle);
	virtual	void				DispatchMessage(BMessage* message,
									BHandler* handler);

			// The page values the web view holds; "" when none.
			const char*			CurrentURL() const;
			const char*			CurrentTitle() const;

private:
			void				_ApplySettings();
			void				_UpdateNavState();
			void				_UpdateSiteState();
			void				_AddShortcuts();
			void				_SetFullScreen(bool enter);
			void				_FitWindowToImage(const char* size);
			void				_OpenURL(const char* text);
			const char*			_SearchTemplate() const;
			void				_AddHistory(const char* url);
			void				_ShowAppMenu(BPoint anchor,
									const BRect& toggle);
			void				_HandleDownloadMessage(BMessage* message);
			void				_RefreshDownloadUI();
			void				_HandleManifestMessage(BMessage* message);
			void				_HandleIconMessage(BMessage* message);
			void				_StartInstall();
			void				_FinishInstall(const std::string& iconPath);
			InstalledAppStore&	_Store();

			BWebView*			fWebView;
			ToolbarView*		fToolbar;
			StatusBarView*		fStatusBar;
			bool				fPrivateWindow;
			bool				fFullScreen;
			BRect				fSavedFrame;
			window_look			fSavedLook;
			float				fSavedLimits[4];
			PanelMenu*			fAppMenu;
			BPoint				fLastOrigin;
			// The frame size while nobody resized the window by
			// hand; the image fit only runs against it.
			BSize				fExpectedSize;
			BMessenger			fAppMenuWindow;
			DownloadsModel		fDownloadsModel;
			HistoryStore		fHistory;

			bool				fPwaMode;
			ManifestDisplayMode	fPwaDisplay;
			PwaLaunchInfo		fPwa;
			WebAppManifest		fManifest;
			std::string			fManifestUrl;
			std::string			fManifestPage;
			// Set once the user confirmed an install: the manifest
			// freezes and the icon reply may complete it.
			bool				fInstallPending;
			InstalledAppStore*	fStore;
			// Reported by the page's own script (approximate).
			bool				fMixedContent;
			// Key = host, bit 0 = notifications granted.
			std::map<std::string, uint32_t>	fSitePermissions;
};


#endif // MAIN_WINDOW_H
