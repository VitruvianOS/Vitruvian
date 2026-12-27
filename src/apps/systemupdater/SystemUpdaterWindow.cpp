/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "SystemUpdaterWindow.h"

#include <Application.h>
#include <Button.h>
#include <Catalog.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <ScrollView.h>
#include <StatusBar.h>
#include <StringItem.h>
#include <StringView.h>

#include <package/PackageDefs.h>

#include "SystemUpdates.h"
#include "TruncatingStringView.h"
#include "UpdateWorker.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "SystemUpdaterWindow"


// Upgraded packages whose names start with one of these need a restart.
static const char* const kRestartPrefixes[] = {
	"linux-image", "haiku-", "libbe", "nexus", NULL
};

enum {
	kMsgCheckAgain	= 'suCa',
	kMsgUpdateNow	= 'suUn'
};


SystemUpdaterWindow::SystemUpdaterWindow(BRect frame, bool checkOnly)
	:
	BWindow(frame, B_TRANSLATE_SYSTEM_NAME("SystemUpdater"),
		B_TITLED_WINDOW, B_AUTO_UPDATE_SIZE_LIMITS | B_QUIT_ON_WINDOW_CLOSE),
	fCheckOnly(checkOnly),
	fBusy(false),
	fUpgrading(false),
	fNames(20)
{
	fStatusView = new BStringView("status", "");
	fStatusView->SetFont(be_bold_font);
	fDetailView = new TruncatingStringView("detail", "");
	// apt progress lines are long: a fixed preferred width keeps the
	// window from resizing with every line.
	fDetailView->SetMinWidthChars(40);
	fDetailView->SetExplicitPreferredSize(
		BSize(fDetailView->MinSize().width, B_SIZE_UNSET));
	fListView = new BListView("updates");
	BScrollView* scroll = new BScrollView("scroll", fListView, 0, false, true);
	scroll->SetExplicitMinSize(BSize(360, 160));

	fBar = new BStatusBar("progress");
	fBar->Hide();

	fCheckButton = new BButton("check", B_TRANSLATE("Check again"),
		new BMessage(kMsgCheckAgain));
	fUpdateButton = new BButton("update", B_TRANSLATE("Update"),
		new BMessage(kMsgUpdateNow));
	fUpdateButton->MakeDefault(true);
	fUpdateButton->SetEnabled(false);

	BLayoutBuilder::Group<>(this, B_VERTICAL, B_USE_DEFAULT_SPACING)
		.SetInsets(B_USE_WINDOW_INSETS)
		.Add(fStatusView)
		.Add(scroll)
		.Add(fBar)
		.Add(fDetailView)
		.AddGroup(B_HORIZONTAL)
			.Add(fCheckButton)
			.AddGlue()
			.Add(fUpdateButton)
		.End();

	fWorker = new UpdateWorker(BMessenger(this));
	fWorker->Run();

	_StartCheck();
}


SystemUpdaterWindow::~SystemUpdaterWindow()
{
	if (fWorker->Lock())
		fWorker->Quit();
}


bool
SystemUpdaterWindow::QuitRequested()
{
	if (fBusy)
		return false;
	if (fCheckOnly)
		be_app->PostMessage(B_QUIT_REQUESTED);
	return true;
}


void
SystemUpdaterWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgCheckAgain:
			_StartRefresh();
			break;

		case kMsgUpdateNow:
			_StartUpgrade();
			break;

		case kMsgUpdatesChecked:
			_OnChecked(message);
			break;

		case kMsgWorkerProgress:
		{
			int32 percent = -1;
			BString text;
			message->FindInt32("percent", &percent);
			message->FindString("text", &text);
			if (percent >= 0)
				fBar->SetTo(percent);
			if (text.Length() > 0)
				fDetailView->SetFullText(text.String());
			break;
		}

		case kMsgWorkerDone:
			_OnWorkerDone(message);
			break;

		default:
			BWindow::MessageReceived(message);
			break;
	}
}


void
SystemUpdaterWindow::_SetBusy(bool busy, const char* status)
{
	fBusy = busy;
	fCheckButton->SetEnabled(!busy);
	if (busy)
		fUpdateButton->SetEnabled(false);
	if (status != NULL)
		fStatusView->SetText(status);
	if (busy && fBar->IsHidden())
		fBar->Show();
	else if (!busy && !fBar->IsHidden())
		fBar->Hide();
	fBar->Reset();
}


void
SystemUpdaterWindow::_StartCheck()
{
	_SetBusy(true, B_TRANSLATE("Checking for updates..."));
	fDetailView->SetFullText("");
	UpdateChecker* checker = new UpdateChecker(BMessenger(this));
	if (checker->Start() != B_OK) {
		checker->Lock();
		checker->Quit();
		_SetBusy(false, B_TRANSLATE("Could not check for updates"));
	}
}


void
SystemUpdaterWindow::_StartRefresh()
{
	_SetBusy(true, B_TRANSLATE("Checking for updates..."));
	fDetailView->SetFullText("");
	fUpgrading = false;
	fWorker->PostMessage(kMsgWorkerRefresh);
}


void
SystemUpdaterWindow::_StartUpgrade()
{
	_SetBusy(true, B_TRANSLATE("Installing updates..."));
	fUpgrading = true;
	fWorker->PostMessage(kMsgWorkerUpgrade);
}


bool
SystemUpdaterWindow::_NeedsRestart() const
{
	for (int32 i = 0; i < fNames.CountItems(); i++) {
		for (int32 j = 0; kRestartPrefixes[j] != NULL; j++) {
			if (fNames.ItemAt(i)->IFindFirst(kRestartPrefixes[j]) == 0)
				return true;
		}
	}
	return false;
}


void
SystemUpdaterWindow::_OnChecked(BMessage* message)
{
	int32 status = B_OK;
	int32 count = 0;
	message->FindInt32("status", &status);
	message->FindInt32("count", &count);

	_SetBusy(false, NULL);

	if (status != B_OK) {
		BString detail;
		message->FindString("detail", &detail);
		fStatusView->SetText(B_TRANSLATE("Could not check for updates"));
		fDetailView->SetFullText(detail.String());
		if (fCheckOnly)
			be_app->PostMessage(B_QUIT_REQUESTED);
		return;
	}

	fListView->MakeEmpty();
	fNames.MakeEmpty();
	for (int32 i = 0; i < count; i++) {
		BString name;
		BString installed;
		BString candidate;
		message->FindString("name", i, &name);
		message->FindString("installed", i, &installed);
		message->FindString("candidate", i, &candidate);
		BString line;
		line << name << "   " << installed << " -> " << candidate;
		fListView->AddItem(new BStringItem(line.String()));
		fNames.AddItem(new BString(name));
	}

	if (count == 0) {
		fStatusView->SetText(B_TRANSLATE("Your system is up to date"));
		if (fCheckOnly)
			be_app->PostMessage(B_QUIT_REQUESTED);
		return;
	}

	BString text;
	if (count == 1)
		text = B_TRANSLATE("1 update available");
	else {
		text = B_TRANSLATE("%count% updates available");
		BString number;
		number << count;
		text.ReplaceAll("%count%", number.String());
	}
	fStatusView->SetText(text.String());
	fUpdateButton->SetEnabled(true);

	if (fCheckOnly && IsHidden()) {
		fCheckOnly = false;
		Show();
	}
}


void
SystemUpdaterWindow::_OnWorkerDone(BMessage* message)
{
	status_t status = B_OK;
	message->FindInt32("status", &status);

	if (status != B_OK) {
		BString error;
		message->FindString("error", &error);
		_SetBusy(false, fUpgrading ? B_TRANSLATE("The update failed")
			: B_TRANSLATE("Could not check for updates"));
		fDetailView->SetFullText(error.String());
		fUpdateButton->SetEnabled(fListView->CountItems() > 0);
		return;
	}

	if (!fUpgrading) {
		_StartCheck();
		return;
	}

	bool restart = _NeedsRestart();
	fListView->MakeEmpty();
	fNames.MakeEmpty();
	fUpgrading = false;
	_SetBusy(false, B_TRANSLATE("Your system is up to date"));
	fDetailView->SetFullText(restart ? B_TRANSLATE("Restart may be needed")
		: "");
}
