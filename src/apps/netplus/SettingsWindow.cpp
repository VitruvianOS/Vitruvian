/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include "NetPlusApp.h"
#include "NetPlusMessages.h"
#include "SettingsWindow.h"

#include <Catalog.h>
#include <Alert.h>
#include <Button.h>
#include <CheckBox.h>
#include <FilePanel.h>
#include <LayoutBuilder.h>
#include <Menu.h>
#include <MenuBar.h>
#include <MenuItem.h>
#include <Messenger.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <String.h>
#include <StringView.h>
#include <TextControl.h>

#include <web/WebView.h>
#include <web/WebSettings.h>

#include <cstdio>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "SettingsWindow"


static const uint32 kMsgApply = 'stap';
static const uint32 kMsgBrowse = 'stbr';
static const uint32 kMsgBrowseDone = 'stbd';
static const uint32 kMsgClearData = 'stcl';
static const uint32 kMsgEngineChanged = 'stec';
static const uint32 kMsgHomeChanged = 'sthc';

static const struct {
	const char*	label;
	const char*	url;
} kHomeChoices[] = {
	{ B_TRANSLATE_MARK("NetPlus start page"), "vos-about:" },
	{ "DuckDuckGo", "https://duckduckgo.com/" },
	{ "Wikipedia", "https://www.wikipedia.org/" },
	{ B_TRANSLATE_MARK("Custom"), NULL },
};

static SettingsWindow* sInstance = NULL;


/* static */
void
SettingsWindow::ShowWindow(BRect frame)
{
	if (sInstance == NULL) {
		sInstance = new SettingsWindow(frame);
		sInstance->Show();
	} else if (sInstance->IsHidden()) {
		sInstance->Show();
	} else {
		sInstance->Activate();
	}
}


SettingsWindow::SettingsWindow(BRect frame)
	:
	BWindow(frame, B_TRANSLATE("NetPlus Settings"), B_TITLED_WINDOW,
		B_NOT_MINIMIZABLE | B_NOT_RESIZABLE | B_AUTO_UPDATE_SIZE_LIMITS),
	fHomepage(NULL),
	fSearchEngine(NULL),
	fCustomTemplate(NULL),
	fDownloadDir(NULL),
	fBrowseButton(NULL),
	fAskDownload(NULL),
	fJavaScript(NULL),
	fImages(NULL),
	fUserAgentSuffix(NULL),
	fBlockedDomains(NULL),
	fPrivateBrowsing(NULL),
	fZoomDefault(NULL),
	fAutoplay(NULL),
	fRestoreSession(NULL),
	fClearDataButton(NULL),
	fBrowsePanel(NULL)
{
	BPopUpMenu* homes = new BPopUpMenu("homes");
	for (const auto& choice : kHomeChoices) {
		BMenuItem* item = new BMenuItem(B_TRANSLATE_NOCOLLECT(choice.label),
			new BMessage(kMsgHomeChanged));
		item->SetTarget(this);
		homes->AddItem(item);
	}
	fHomeChoice = new BMenuField(B_TRANSLATE("Homepage"), homes);
	fHomepage = new BTextControl(B_TRANSLATE("Homepage URL"), "", new BMessage(kMsgApply));
	fCustomTemplate = new BTextControl(
		B_TRANSLATE("Custom search URL (%s = query)"), "",
		new BMessage(kMsgApply));

	BPopUpMenu* engines = new BPopUpMenu("engines");
	const char* kEngines[] = {
		"DuckDuckGo", "Startpage", "Brave Search", "Google", "Bing",
		"Wikipedia", "Custom"
	};
	for (const char* name : kEngines) {
		BMenuItem* item = new BMenuItem(name,
			new BMessage(kMsgEngineChanged));
		item->SetTarget(this);
		engines->AddItem(item);
	}
	fSearchEngine = new BMenuField(B_TRANSLATE("Search engine"), engines);

	fDownloadDir = new BTextControl(B_TRANSLATE("Download folder"), "",
		new BMessage(kMsgApply));
	fBrowseButton = new BButton(B_TRANSLATE("Browse"), new BMessage(kMsgBrowse));
	fAskDownload = new BCheckBox(
		B_TRANSLATE("Ask where to save each download"),
		new BMessage(kMsgApply));
	fJavaScript = new BCheckBox(B_TRANSLATE("Enable JavaScript"),
		new BMessage(kMsgApply));
	fImages = new BCheckBox(B_TRANSLATE("Load images"),
		new BMessage(kMsgApply));
	fUserAgentSuffix = new BTextControl(B_TRANSLATE("User-agent suffix"), "",
		new BMessage(kMsgApply));
	fBlockedDomains = new BTextControl(
		B_TRANSLATE("Blocked domains (comma list)"), "",
		new BMessage(kMsgApply));
	fPrivateBrowsing = new BCheckBox(
		B_TRANSLATE("Private browsing (no cookies or history kept)"),
		new BMessage(kMsgApply));
	fZoomDefault = new BTextControl(
		B_TRANSLATE("Default zoom (1.00 = 100%)"), "",
		new BMessage(kMsgApply));
	BPopUpMenu* autoplay = new BPopUpMenu("autoplay");
	const char* kAutoplay[] = { B_TRANSLATE("Allow"),
		B_TRANSLATE("Allow without sound"), B_TRANSLATE("Never") };
	for (const char* name : kAutoplay)
		autoplay->AddItem(new BMenuItem(name, new BMessage(kMsgApply)));
	fAutoplay = new BMenuField(B_TRANSLATE("Media autoplay"), autoplay);
	BStringView* autoplayNote = new BStringView("autoplay note",
		B_TRANSLATE("Autoplay changes apply to new windows only."));
	autoplayNote->SetFont(be_plain_font);
	autoplayNote->SetHighUIColor(B_PANEL_TEXT_COLOR, B_DARKEN_1_TINT);
	fRestoreSession = new BCheckBox(
		B_TRANSLATE("Restore the last page on start"),
		new BMessage(kMsgApply));
	fClearDataButton = new BButton(B_TRANSLATE("Clear browsing data"),
		new BMessage(kMsgClearData));

	BButton* closeButton = new BButton(B_TRANSLATE("Close"),
		new BMessage(B_QUIT_REQUESTED));

	_LoadFromSettings();

	BLayoutBuilder::Group<>(this, B_VERTICAL, B_USE_SMALL_SPACING)
		.SetInsets(B_USE_DEFAULT_SPACING)
		.Add(fHomeChoice)
		.Add(fHomepage)
		.Add(fSearchEngine)
		.Add(fCustomTemplate)
		.AddGroup(B_HORIZONTAL, B_USE_SMALL_SPACING)
			.Add(fDownloadDir, 1.0f)
			.Add(fBrowseButton)
		.End()
		.Add(fAskDownload)
		.Add(fJavaScript)
		.Add(fImages)
		.Add(fUserAgentSuffix)
		.Add(fBlockedDomains)
		.Add(fPrivateBrowsing)
		.Add(fZoomDefault)
		.Add(fAutoplay)
		.Add(autoplayNote)
		.Add(fRestoreSession)
		.Add(fClearDataButton)
		.AddStrut(B_USE_SMALL_SPACING)
		.AddGroup(B_HORIZONTAL, B_USE_SMALL_SPACING)
			.Add(closeButton)
		.End();

	_UpdateCustomTemplateEnabled();
	_UpdateHomepageEnabled(false);

	ResizeToPreferred();
	CenterIn(frame);
}


SettingsWindow::~SettingsWindow()
{
	sInstance = NULL;
	delete fBrowsePanel;
}


void
SettingsWindow::_LoadFromSettings()
{
	BWebSettings* settings = NetPlusApp::Settings();

	fHomepage->SetText(settings->Homepage());
	BMenu* homes = fHomeChoice->Menu();
	int32 home = B_COUNT_OF(kHomeChoices) - 1;
	for (int32 i = 0; i < home; i++) {
		if (strcmp(settings->Homepage(), kHomeChoices[i].url) == 0) {
			home = i;
			break;
		}
	}
	homes->ItemAt(home)->SetMarked(true);

	const char* engine = settings->SearchEngine();
	BMenu* menu = fSearchEngine->Menu();
	for (int32 i = 0; i < menu->CountItems(); i++) {
		BMenuItem* item = menu->ItemAt(i);
		if (item != NULL && strcmp(item->Label(), engine) == 0)
			item->SetMarked(true);
	}
	if (menu->FindMarked() == NULL)
		menu->ItemAt(menu->CountItems() - 1)->SetMarked(true);

	fCustomTemplate->SetText(settings->SearchURLTemplate());

	const char* dir = settings->DownloadDir();
	if (dir != NULL)
		fDownloadDir->SetText(dir);
	fAskDownload->SetValue(settings->AskDownloadLocation());
	fJavaScript->SetValue(settings->JavaScriptEnabled());
	fImages->SetValue(settings->ImagesEnabled());

	const char* suffix = settings->UserAgentSuffix();
	if (suffix != NULL)
		fUserAgentSuffix->SetText(suffix);

	const char* blocked = settings->BlockedDomains();
	if (blocked != NULL)
		fBlockedDomains->SetText(blocked);

	fPrivateBrowsing->SetValue(settings->PrivateBrowsing());

	char zoom[32];
	snprintf(zoom, sizeof(zoom), "%.2f", settings->ZoomDefault());
	fZoomDefault->SetText(zoom);

	BMenu* autoplayMenu = fAutoplay->Menu();
	BMenuItem* autoplayItem = autoplayMenu->ItemAt(settings->AutoplayPolicy());
	if (autoplayItem != NULL)
		autoplayItem->SetMarked(true);

	fRestoreSession->SetValue(settings->RestoreSession());
}


void
SettingsWindow::_UpdateCustomTemplateEnabled()
{
	BMenuItem* marked = fSearchEngine->Menu()->FindMarked();
	bool custom = marked != NULL
		&& strcmp(marked->Label(), "Custom") == 0;
	fCustomTemplate->SetEnabled(custom);
}


void
SettingsWindow::_UpdateHomepageEnabled(bool fill)
{
	BMenu* homes = fHomeChoice->Menu();
	int32 index = homes->IndexOf(homes->FindMarked());
	if (index < 0)
		return;
	const char* url = kHomeChoices[index].url;
	fHomepage->SetEnabled(url == NULL);
	if (fill && url != NULL)
		fHomepage->SetText(url);
}


void
SettingsWindow::_ApplyAndSave()
{
	BWebSettings* settings = NetPlusApp::Settings();

	settings->SetHomepage(fHomepage->Text());

	BMenuItem* marked = fSearchEngine->Menu()->FindMarked();
	const char* engine = marked != NULL ? marked->Label() : "DuckDuckGo";
	settings->SetSearchEngine(engine);
	if (NetPlusApp::SearchTemplateFor(engine) == NULL)
		settings->SetSearchURLTemplate(fCustomTemplate->Text());

	settings->SetDownloadDir(fDownloadDir->Text());
	settings->SetAskDownloadLocation(fAskDownload->Value());
	settings->SetJavaScriptEnabled(fJavaScript->Value());
	settings->SetImagesEnabled(fImages->Value());
	settings->SetUserAgentSuffix(fUserAgentSuffix->Text());
	settings->SetBlockedDomains(fBlockedDomains->Text());
	settings->SetPrivateBrowsing(fPrivateBrowsing->Value());
	settings->SetRestoreSession(fRestoreSession->Value());

	BMenuItem* autoplayMarked = fAutoplay->Menu()->FindMarked();
	settings->SetAutoplayPolicy(autoplayMarked != NULL
		? fAutoplay->Menu()->IndexOf(autoplayMarked) : 0);

	double zoom = strtod(fZoomDefault->Text(), NULL);
	if (zoom < 0.25)
		zoom = 0.25;
	if (zoom > 5.0)
		zoom = 5.0;
	settings->SetZoomDefault(zoom);

	settings->Save();
	static_cast<NetPlusApp*>(be_app)->BroadcastSettingsChanged();
}


void
SettingsWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgEngineChanged:
			_UpdateCustomTemplateEnabled();
			_ApplyAndSave();
			break;

		case kMsgHomeChanged:
			_UpdateHomepageEnabled(true);
			_ApplyAndSave();
			break;

		case kMsgApply:
			_ApplyAndSave();
			break;

		case kMsgBrowse:
		{
			if (fBrowsePanel != NULL)
				delete fBrowsePanel;
			BMessage panelMessage(kMsgBrowseDone);
			fBrowsePanel = new BFilePanel(B_OPEN_PANEL,
				new BMessenger(this), NULL, 0, false, &panelMessage);
			fBrowsePanel->Show();
			break;
		}

		case kMsgBrowseDone:
		{
			delete fBrowsePanel;
			fBrowsePanel = NULL;
			entry_ref ref;
			if (message->FindRef("refs", &ref) == B_OK) {
				BPath path(&ref);
				if (path.InitCheck() == B_OK)
					fDownloadDir->SetText(path.Path());
				_ApplyAndSave();
			}
			break;
		}

		case kMsgClearData:
		{
			BAlert* confirm = new BAlert(B_TRANSLATE("Clear browsing data"),
				B_TRANSLATE("Delete cookies, cache, local storage and history\n"
				"for the shared profile? Open pages keep working;\n"
				"sites will ask to log in again."), B_TRANSLATE("Cancel"),
				B_TRANSLATE("Clear"));
			if (confirm->Go() == 1) {
				BWebView::ClearDefaultProfileData();
				BAlert* done = new BAlert(B_TRANSLATE("Clear browsing data"),
					B_TRANSLATE("Browsing data cleared."), B_TRANSLATE("OK"));
				done->Go(NULL);
			}
			break;
		}

		default:
			BWindow::MessageReceived(message);
			break;
	}
}


bool
SettingsWindow::QuitRequested()
{
	// Text typed without Enter is kept too.
	_ApplyAndSave();
	return true;
}
