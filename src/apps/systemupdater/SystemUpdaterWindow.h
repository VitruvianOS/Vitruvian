/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef SYSTEM_UPDATER_WINDOW_H
#define SYSTEM_UPDATER_WINDOW_H

#include <ObjectList.h>
#include <String.h>
#include <Window.h>


class BButton;
class BListView;
class BStatusBar;
class BStringView;
class TruncatingStringView;
class UpdateWorker;


class SystemUpdaterWindow : public BWindow {
public:
								SystemUpdaterWindow(BRect frame,
									bool checkOnly);
	virtual						~SystemUpdaterWindow();

	virtual	void				MessageReceived(BMessage* message);
	virtual	bool				QuitRequested();

private:
			void				_StartCheck();
			void				_StartRefresh();
			void				_StartUpgrade();
			void				_OnChecked(BMessage* message);
			void				_OnWorkerDone(BMessage* message);
			void				_SetBusy(bool busy, const char* status);
			bool				_NeedsRestart() const;

			bool				fCheckOnly;
			bool				fBusy;
			bool				fUpgrading;
			BObjectList<BString, true> fNames;

			BStringView*		fStatusView;
			TruncatingStringView*	fDetailView;
			BListView*			fListView;
			BStatusBar*			fBar;
			BButton*			fCheckButton;
			BButton*			fUpdateButton;
			UpdateWorker*		fWorker;
};


#endif	// SYSTEM_UPDATER_WINDOW_H
