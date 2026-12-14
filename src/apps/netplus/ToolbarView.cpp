/*
 * Copyright 2026, VitruvianOS Project.
 * Distributed under the terms of the LGPL License.
 */


#include "NetPlusMessages.h"
#include "ToolbarIcons.h"
#include "ToolbarView.h"
#include "UrlBarView.h"

#include <Catalog.h>
#include <Bitmap.h>
#include <Button.h>
#include <ControlLook.h>
#include <IconUtils.h>
#include <LayoutBuilder.h>
#include <Looper.h>
#include <Message.h>
#include <String.h>
#include <ToolBar.h>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "ToolbarView"


static BBitmap*
_LoadIcon(const uint8* hvif, size_t size)
{
	BSize iconSize = be_control_look->ComposeIconSize(16);
	BBitmap* bitmap = new BBitmap(BRect(BPoint(0, 0), iconSize),
		B_BITMAP_NO_SERVER_LINK, B_RGBA32);
	if (bitmap == NULL)
		return NULL;
	if (bitmap->InitCheck() != B_OK
		|| BIconUtils::GetVectorIcon(hvif, size, bitmap) != B_OK) {
		delete bitmap;
		return NULL;
	}
	return bitmap;
}


ToolbarView::ToolbarView(BRect frame, HistoryStore* history,
	BWebBookmarks* bookmarks)
	:
	BView(frame, "toolbar", B_FOLLOW_LEFT_RIGHT | B_FOLLOW_TOP,
		B_WILL_DRAW | B_FRAME_EVENTS),
	fToolBar(NULL),
	fURLBar(NULL),
	fReloadIcon(NULL),
	fStopIcon(NULL),
	fDownloadIcon(NULL),
	fDownloadActiveIcon(NULL),
	fLoading(false)
{
	SetViewColor(ui_color(B_PANEL_BACKGROUND_COLOR));

	fReloadIcon = _LoadIcon(kNetPlusReloadIcon, kNetPlusReloadIconSize);
	fStopIcon = _LoadIcon(kNetPlusStopIcon, kNetPlusStopIconSize);
	fDownloadIcon = _LoadIcon(kNetPlusDownloadIcon,
		kNetPlusDownloadIconSize);
	fDownloadActiveIcon = _LoadIcon(kNetPlusDownloadActiveIcon,
		kNetPlusDownloadActiveIconSize);

	// The actions are added in AttachedToWindow: BToolBar snapshots
	// a BMessenger(target) per action, which is only valid once the
	// view has a looper.
	fToolBar = new BToolBar(B_HORIZONTAL);

	fURLBar = new UrlBarView(BRect(0, 0, 0, 0));
	fURLBar->SetHistorySource(history);
	fURLBar->SetBookmarkSource(bookmarks);

	BLayoutBuilder::Group<>(this, B_HORIZONTAL, 0)
		.SetInsets(0)
		.Add(fToolBar, 1.0f);
}


ToolbarView::~ToolbarView()
{
	delete fReloadIcon;
	delete fStopIcon;
	delete fDownloadIcon;
	delete fDownloadActiveIcon;
}


void
ToolbarView::AttachedToWindow()
{
	BView::AttachedToWindow();

	// Re-attach would duplicate the actions; they only need the
	// looper once.
	if (fToolBar->FindButton(MSG_NAV_BACK) != NULL)
		return;

	fToolBar->AddAction(MSG_NAV_BACK, Window(), kNetPlusBackIcon,
		kNetPlusBackIconSize, B_TRANSLATE("Back"));
	fToolBar->AddAction(MSG_NAV_FORWARD, Window(), kNetPlusForwardIcon,
		kNetPlusForwardIconSize, B_TRANSLATE("Forward"));
	fToolBar->AddAction(new BMessage(MSG_NAV_RELOAD), Window(), fReloadIcon,
		B_TRANSLATE("Reload"));
	fToolBar->AddAction(MSG_NAV_HOME, Window(), kNetPlusHomeIcon,
		kNetPlusHomeIconSize, B_TRANSLATE("Home"));
	fToolBar->AddAction(MSG_READER_TOGGLE, Window(), kNetPlusReaderIcon,
		kNetPlusReaderIconSize, B_TRANSLATE("Reader mode"));

	// BToolBar hosts buttons, not arbitrary controls: the address
	// field is embedded with AddView, so it shares the strip and the
	// overflow sizing, but never collapses into the overflow menu
	// itself (only actions do).
	fToolBar->AddView(fURLBar);

	fToolBar->AddAction(MSG_DOWNLOADS, this, fDownloadIcon,
		B_TRANSLATE("Downloads"));
	fToolBar->AddAction(MSG_APP_MENU, this, kNetPlusMenuIcon,
		kNetPlusMenuIconSize, B_TRANSLATE("Main menu"));

	fToolBar->SetActionEnabled(MSG_NAV_BACK, false);
	fToolBar->SetActionEnabled(MSG_NAV_FORWARD, false);
}


void
ToolbarView::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case MSG_APP_MENU:
		case MSG_DOWNLOADS:
		{
			// Anchor under the pressed button, like BToolBar's own
			// overflow popup does.
			BButton* button = fToolBar->FindButton(message->what);
			if (button == NULL)
				break;
			BPoint point = button->Bounds().LeftBottom() + BPoint(0, 1);
			button->ConvertToScreen(&point);

			// The panel needs the button's rect too: a press on it
			// must toggle the open panel, not close it out from
			// under the toggle message that follows on mouse-up.
			BRect toggle = button->Bounds();
			button->ConvertToScreen(&toggle);

			BMessage show(message->what);
			show.AddPoint("anchor", point);
			show.AddRect("toggle", toggle);
			Window()->PostMessage(&show);
			break;
		}

		default:
			BView::MessageReceived(message);
			break;
	}
}


void
ToolbarView::SetURL(const char* url)
{
	if (fURLBar != NULL)
		fURLBar->SetText(url);
}


void
ToolbarView::SetSecurityState(uint8 state)
{
	if (fURLBar != NULL)
		fURLBar->SetSecurityState(state);
}


void
ToolbarView::SetBookmarked(bool bookmarked)
{
	if (fURLBar != NULL)
		fURLBar->SetBookmarked(bookmarked);
}


void
ToolbarView::SetPageIcon(BBitmap* icon)
{
	if (fURLBar != NULL)
		fURLBar->SetPageIcon(icon);
	else
		delete icon;
}


void
ToolbarView::SetPermissionLabels(const std::vector<std::string>& labels)
{
	if (fURLBar != NULL)
		fURLBar->SetPermissionLabels(labels);
}


void
ToolbarView::SetLoading(bool loading)
{
	fLoading = loading;

	BButton* button = fToolBar->FindButton(MSG_NAV_RELOAD);
	if (button == NULL)
		return;

	// Mutate in place: BToolBar keeps the button's message pointer
	// for its overflow menu, so swapping the message object would
	// leave it dangling.
	BMessage* message = button->Message();
	if (message != NULL)
		message->what = loading ? MSG_NAV_STOP : MSG_NAV_RELOAD;

	if (loading) {
		button->SetIcon(fStopIcon);
		button->SetToolTip(B_TRANSLATE("Stop"));
	} else {
		button->SetIcon(fReloadIcon);
		button->SetToolTip(B_TRANSLATE("Reload"));
	}
}


void
ToolbarView::SetCanGoBack(bool can)
{
	fToolBar->SetActionEnabled(MSG_NAV_BACK, can);
}


void
ToolbarView::SetCanGoForward(bool can)
{
	fToolBar->SetActionEnabled(MSG_NAV_FORWARD, can);
}


void
ToolbarView::SetDownloadsActive(int32 count)
{
	BButton* button = fToolBar->FindButton(MSG_DOWNLOADS);
	if (button == NULL)
		return;

	if (count > 0) {
		button->SetIcon(fDownloadActiveIcon);
		BString tip(B_TRANSLATE("Downloads (%count% in progress)"));
		BString number;
		number << count;
		tip.ReplaceFirst("%count%", number.String());
		button->SetToolTip(tip.String());
	} else {
		button->SetIcon(fDownloadIcon);
		button->SetToolTip(B_TRANSLATE("Downloads"));
	}
}


void
ToolbarView::SetSearchTemplate(const char* urlTemplate)
{
	if (fURLBar != NULL)
		fURLBar->SetSearchTemplate(urlTemplate);
}


void
ToolbarView::SetLoadProgress(double progress)
{
	if (fURLBar != NULL)
		fURLBar->SetLoadProgress(progress);
}


void
ToolbarView::HideSuggestions()
{
	if (fURLBar != NULL)
		fURLBar->HideSuggestions();
}


void
ToolbarView::HideSuggestionsUnless(BView* target)
{
	if (fURLBar == NULL)
		return;
	for (BView* v = target; v != NULL; v = v->Parent()) {
		if (v == fURLBar)
			return;
	}
	fURLBar->HideSuggestions();
}


void
ToolbarView::FocusURL()
{
	if (fURLBar == NULL)
		return;

	fURLBar->MakeFocus(true);
	fURLBar->SelectAll();
}


void
ToolbarView::FocusURLSearch()
{
	if (fURLBar != NULL)
		fURLBar->FocusSearch();
}
