/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "ServicesWindow.h"
#include <FlexibleLabels.h>


#include <string.h>

#include <Alert.h>
#include <Application.h>
#include <Button.h>
#include <CardLayout.h>
#include <Catalog.h>
#include <CheckBox.h>
#include <ControlLook.h>
#include <Font.h>
#include <GridLayout.h>
#include <GroupLayout.h>
#include <LayoutBuilder.h>
#include <Locale.h>
#include <Menu.h>
#include <MenuBar.h>
#include <MenuItem.h>
#include <Message.h>
#include <Messenger.h>
#include <RadioButton.h>
#include <ScrollView.h>
#include <Size.h>
#include <SplitView.h>
#include <StringView.h>
#include <TextControl.h>
#include <TextView.h>

#include "ServicesList.h"
#include "ServicesWorker.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "ServicesWindow"


static float
button_gap()
{
	return be_control_look->DefaultItemSpacing() * 2;
}


// Verb codes come from the worker; the UI wording lives here.
static int32
verb_index(const char* verb)
{
	static const char* const kVerbs[] = {
		"start", "stop", "restart", "enable", "disable"
	};
	for (int32 i = 0; i < 5; i++) {
		if (verb != NULL && strcmp(verb, kVerbs[i]) == 0)
			return i;
	}
	return -1;
}


static BString
progress_text(int32 verb, const char* unit)
{
	BString text;
	switch (verb) {
		case 0:	text = B_TRANSLATE("Starting %unit%" B_UTF8_ELLIPSIS); break;
		case 1:	text = B_TRANSLATE("Stopping %unit%" B_UTF8_ELLIPSIS); break;
		case 2:	text = B_TRANSLATE("Restarting %unit%" B_UTF8_ELLIPSIS);
			break;
		case 3:	text = B_TRANSLATE("Enabling %unit%" B_UTF8_ELLIPSIS); break;
		default: text = B_TRANSLATE("Disabling %unit%" B_UTF8_ELLIPSIS);
			break;
	}
	text.ReplaceFirst("%unit%", unit);
	return text;
}


static BString
done_text(int32 verb, const char* unit)
{
	BString text;
	switch (verb) {
		case 0:	text = B_TRANSLATE("%unit% started."); break;
		case 1:	text = B_TRANSLATE("%unit% stopped."); break;
		case 2:	text = B_TRANSLATE("%unit% restarted."); break;
		case 3:	text = B_TRANSLATE("%unit% enabled."); break;
		default: text = B_TRANSLATE("%unit% disabled."); break;
	}
	text.ReplaceFirst("%unit%", unit);
	return text;
}


static BString
failure_text(int32 verb, const char* unit)
{
	BString text;
	switch (verb) {
		case 0:	text = B_TRANSLATE("Couldn't start %unit%."); break;
		case 1:	text = B_TRANSLATE("Couldn't stop %unit%."); break;
		case 2:	text = B_TRANSLATE("Couldn't restart %unit%."); break;
		case 3:	text = B_TRANSLATE("Couldn't enable %unit%."); break;
		case 4:	text = B_TRANSLATE("Couldn't disable %unit%."); break;
		default: text = B_TRANSLATE("Couldn't complete the request.");
			break;
	}
	text.ReplaceFirst("%unit%", unit);
	return text;
}


static const char*
value_text(const BString& value)
{
	return value.Length() > 0 ? value.String() : "-";
}


ServicesWindow::ServicesWindow(BRect frame, bool center)
	:
	Inherited(frame, B_TRANSLATE_SYSTEM_NAME("Services"),
		B_TITLED_WINDOW, B_AUTO_UPDATE_SIZE_LIMITS),
	fUnitFilter(kFilterServicesOnly),
	fUsesUser(false),
	fLoading(true),
	fBusy(false)
{
	_BuildMenuBar();
	_BuildLayout();

	fWorker = new ServicesWorker(BMessenger(this));
	fWorker->Run();

	_Reload();

	if (center)
		CenterOnScreen();
	else
		MoveOnScreen();
}


ServicesWindow::~ServicesWindow()
{
	if (fWorker != NULL) {
		BMessage shutdown(kMsgShutdown);
		fWorker->PostMessage(&shutdown);
	}
}


bool
ServicesWindow::QuitRequested()
{
	be_app->PostMessage(B_QUIT_REQUESTED);
	return true;
}


void
ServicesWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgFilterChanged:
			_ApplyFilter();
			break;

		case kMsgAllUnitsToggled:
			fUnitFilter = fAllUnitsCheck->Value() == B_CONTROL_ON
				? kFilterAllUnits : kFilterServicesOnly;
			_ApplyFilter();
			break;

		case kMsgManagerChanged:
			_SwitchManager();
			break;

		case kMsgUnitSelected:
			_ShowSelectedDetail(true);
			_UpdateActionButtons();
			break;

		case kMsgStart:
		case kMsgStop:
		case kMsgRestart:
		case kMsgEnable:
		case kMsgDisable:
			_PostUnitAction(message->what);
			break;

		case kMsgReload:
			_Reload();
			break;

		case kMsgUnitsBatch:
			_HandleUnitsBatch(message);
			break;

		case kMsgUnitsReady:
			_HandleUnitsReady(message);
			break;

		case kMsgUnitUpdated:
			_HandleUnitUpdated(message);
			break;

		case kMsgUnitRemoved:
			_HandleUnitRemoved(message);
			break;

		case kMsgJournalReady:
			_HandleJournal(message);
			break;

		case kMsgActionDone:
			_HandleActionDone(message);
			break;

		case kMsgError:
			_ShowError(message);
			break;

		default:
			Inherited::MessageReceived(message);
			break;
	}
}


void
ServicesWindow::_BuildMenuBar()
{
	fMenuBar = new BMenuBar("menu bar");

	BMenu* fileMenu = new BMenu(B_TRANSLATE("File"));
	fRefreshItem = new BMenuItem(B_TRANSLATE("Reload units"),
		new BMessage(kMsgReload), 'R');
	fileMenu->AddItem(fRefreshItem);
	fileMenu->AddSeparatorItem();
	fileMenu->AddItem(new BMenuItem(B_TRANSLATE("Quit"),
		new BMessage(B_QUIT_REQUESTED), 'Q'));
	fMenuBar->AddItem(fileMenu);

	BMenu* serviceMenu = new BMenu(B_TRANSLATE("Service"));
	fStartItem = new BMenuItem(B_TRANSLATE("Start"),
		new BMessage(kMsgStart));
	fStopItem = new BMenuItem(B_TRANSLATE("Stop"), new BMessage(kMsgStop));
	fRestartItem = new BMenuItem(B_TRANSLATE("Restart"),
		new BMessage(kMsgRestart));
	fEnableItem = new BMenuItem(B_TRANSLATE("Enable"),
		new BMessage(kMsgEnable));
	fDisableItem = new BMenuItem(B_TRANSLATE("Disable"),
		new BMessage(kMsgDisable));
	serviceMenu->AddItem(fStartItem);
	serviceMenu->AddItem(fStopItem);
	serviceMenu->AddItem(fRestartItem);
	serviceMenu->AddSeparatorItem();
	serviceMenu->AddItem(fEnableItem);
	serviceMenu->AddItem(fDisableItem);
	fMenuBar->AddItem(serviceMenu);

	BMenu* helpMenu = new BMenu(B_TRANSLATE("Help"));
	helpMenu->AddItem(new BMenuItem(
		B_TRANSLATE("About Services" B_UTF8_ELLIPSIS),
		new BMessage(B_ABOUT_REQUESTED)));
	fMenuBar->AddItem(helpMenu);
}


void
ServicesWindow::_BuildLayout()
{
	float scale = services_scale();

	fSystemRadio = new BRadioButton("system manager",
		B_TRANSLATE("System"), new BMessage(kMsgManagerChanged));
	fUserRadio = new BRadioButton("user manager",
		B_TRANSLATE("User"), new BMessage(kMsgManagerChanged));
	fSystemRadio->SetValue(B_CONTROL_ON);

	// Unit filter: services only, or every unit type.
	fAllUnitsCheck = new BCheckBox("all units",
		B_TRANSLATE("Show all unit types"),
		new BMessage(kMsgAllUnitsToggled));

	fFilterControl = new BTextControl("filter", B_TRANSLATE("Filter:"), "",
		new BMessage(kMsgFilterChanged));
	fFilterControl->SetModificationMessage(
		new BMessage(kMsgFilterChanged));

	fStartButton = new BButton("start", B_TRANSLATE("Start"),
		new BMessage(kMsgStart));
	fStopButton = new BButton("stop", B_TRANSLATE("Stop"),
		new BMessage(kMsgStop));
	fRestartButton = new BButton("restart", B_TRANSLATE("Restart"),
		new BMessage(kMsgRestart));
	fEnableButton = new BButton("enable", B_TRANSLATE("Enable"),
		new BMessage(kMsgEnable));
	fDisableButton = new BButton("disable", B_TRANSLATE("Disable"),
		new BMessage(kMsgDisable));

	BButton* buttons[] = {
		fStartButton, fStopButton, fRestartButton, fEnableButton,
		fDisableButton
	};
	float buttonWidth = 0;
	for (int32 i = 0; i < 5; i++) {
		buttonWidth = max_c(buttonWidth,
			buttons[i]->PreferredSize().width);
	}
	for (int32 i = 0; i < 5; i++) {
		buttons[i]->SetExplicitMinSize(BSize(buttonWidth, B_SIZE_UNSET));
		buttons[i]->SetExplicitMaxSize(BSize(buttonWidth, B_SIZE_UNSET));
	}

	fList = new ServicesList();
	fList->SetExplicitMinSize(BSize(300 * scale, 200 * scale));

	fDetailTitle = new BStringView("detail title", "");
	fDetailTitle->SetFont(be_bold_font);
	fDetailDescription = new BStringView("detail description", "");
	// Long descriptions truncate instead of widening the layout.
	MakeLabelFlexible(fDetailTitle);
	MakeLabelFlexible(fDetailDescription);

	fLoadValue = new BStringView("load", "-");
	fActiveValue = new BStringView("active", "-");
	fSubValue = new BStringView("sub", "-");
	fEnabledValue = new BStringView("enabled", "-");
	// Fixed-width labels would cap the window's maximum width.
	MakeLabelFlexible(fLoadValue);
	MakeLabelFlexible(fActiveValue);
	MakeLabelFlexible(fSubValue);
	MakeLabelFlexible(fEnabledValue);

	fJournalView = new BTextView("journal", be_fixed_font, NULL,
		B_WILL_DRAW | B_FRAME_EVENTS);
	fJournalView->MakeEditable(false);
	fJournalView->SetWordWrap(true);
	BScrollView* journalScroll = new BScrollView("journal scroll",
		fJournalView, 0, false, true, B_FANCY_BORDER);
	font_height fh;
	be_fixed_font->GetHeight(&fh);
	journalScroll->SetExplicitMinSize(BSize(0,
		ceilf(fh.ascent + fh.descent + fh.leading) * 6));

	fStatusLabel = new BStringView("status", "");
	MakeLabelFlexible(fStatusLabel);

	BStringView* hint = new BStringView("detail hint",
		B_TRANSLATE("Select a unit to see its status and log."));
	hint->SetAlignment(B_ALIGN_CENTER);
	hint->SetExplicitAlignment(BAlignment(B_ALIGN_CENTER,
		B_ALIGN_MIDDLE));
	MakeLabelFlexible(hint);

	BStringView* labels[4];
	const char* const names[4] = {
		B_TRANSLATE("Load:"), B_TRANSLATE("Active:"), B_TRANSLATE("Sub:"),
		B_TRANSLATE("Enabled:")
	};
	for (int32 i = 0; i < 4; i++) {
		labels[i] = new BStringView("label", names[i]);
		labels[i]->SetAlignment(B_ALIGN_RIGHT);
		labels[i]->SetExplicitAlignment(BAlignment(B_ALIGN_RIGHT,
			B_ALIGN_TOP));
	}

	BView* content = new BView("detail content", 0);
	BLayoutBuilder::Group<>(content, B_VERTICAL, B_USE_SMALL_SPACING)
		.SetInsets(B_USE_DEFAULT_SPACING)
		.Add(fDetailTitle)
		.Add(fDetailDescription)
		.AddGrid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING)
			.Add(labels[0], 0, 0).Add(fLoadValue, 1, 0)
			.Add(labels[1], 0, 1).Add(fActiveValue, 1, 1)
			.Add(labels[2], 0, 2).Add(fSubValue, 1, 2)
			.Add(labels[3], 0, 3).Add(fEnabledValue, 1, 3)
		.End()
		.Add(journalScroll, 1.0f);

	BView* detail = new BView("detail", 0);
	fDetailCards = new BCardLayout();
	detail->SetLayout(fDetailCards);
	fDetailCards->AddView(hint);
	fDetailCards->AddView(content);
	fDetailCards->SetVisibleItem((int32)0);

	BSplitView* split = new BSplitView(B_VERTICAL, B_USE_DEFAULT_SPACING);
	BLayoutBuilder::Split<>(split)
		.Add(fList, 3.0f)
		.Add(detail, 2.0f);
	split->SetCollapsible(false);

	BLayoutBuilder::Group<>(this, B_VERTICAL, 0)
		.Add(fMenuBar)
		.AddGroup(B_VERTICAL, B_USE_DEFAULT_SPACING)
			.SetInsets(B_USE_WINDOW_INSETS)
			.AddGroup(B_HORIZONTAL, B_USE_DEFAULT_SPACING)
				.Add(new BStringView("manager label",
					B_TRANSLATE("Manager:")))
				.Add(fSystemRadio)
				.Add(fUserRadio)
				.AddGlue()
				.Add(fAllUnitsCheck)
			.End()
			.Add(fFilterControl)
			.AddGroup(B_HORIZONTAL, B_USE_SMALL_SPACING)
				.Add(fStartButton)
				.Add(fStopButton)
				.Add(fRestartButton)
				.AddStrut(button_gap())
				.Add(fEnableButton)
				.Add(fDisableButton)
				.AddGlue()
			.End()
			.Add(split, 1.0f)
			.Add(fStatusLabel)
		.End();

	fFilterControl->MakeFocus(true);
}


void
ServicesWindow::_Reload()
{
	fUsesUser = fUserRadio->Value() == B_CONTROL_ON;
	fUnits.MakeEmpty();
	fLoading = true;
	fList->SetState(kListLoading);
	_RebuildList();
	_ShowSelectedDetail(false);
	_SetStatus(B_TRANSLATE("Loading units" B_UTF8_ELLIPSIS));
	_UpdateActionButtons();

	// Always reconnect so Retry also recovers from a failed connect.
	BMessage connect(kMsgSetManager);
	connect.AddString("manager", fUsesUser ? "user" : "system");
	fWorker->PostMessage(&connect);
}


void
ServicesWindow::_SwitchManager()
{
	_Reload();
}


void
ServicesWindow::_ApplyFilter()
{
	fFilterText = fFilterControl->Text();
	_RebuildList();
}


void
ServicesWindow::_RebuildList()
{
	fList->SetUnits(fUnits, fFilterText, fUnitFilter);
}


void
ServicesWindow::_ShowSelectedDetail(bool loadJournal)
{
	ServicesUnit unit = fList->SelectedUnit();
	if (unit.fName.Length() == 0) {
		fDetailCards->SetVisibleItem((int32)0);
		fJournalView->SetText("");
		return;
	}

	fDetailCards->SetVisibleItem((int32)1);
	fDetailTitle->SetText(unit.fName.String());
	fDetailDescription->SetText(value_text(unit.fDescription));
	fLoadValue->SetText(value_text(unit.fLoadState));
	fActiveValue->SetText(value_text(unit.fActiveState));
	fSubValue->SetText(value_text(unit.fSubState));
	fEnabledValue->SetText(value_text(unit.fUnitFileState));

	if (!loadJournal)
		return;

	fJournalView->SetText("");
	BMessage journal(kMsgLoadJournal);
	journal.AddString("unit", unit.fName.String());
	journal.AddBool("user", fUsesUser);
	fWorker->PostMessage(&journal);
}


void
ServicesWindow::_PostUnitAction(uint32 what)
{
	ServicesUnit unit = fList->SelectedUnit();
	if (unit.fName.Length() == 0 || fBusy || fLoading)
		return;

	BMessage request;
	int32 verb;
	switch (what) {
		case kMsgStart:		request.what = kMsgStartUnit; verb = 0; break;
		case kMsgStop:		request.what = kMsgStopUnit; verb = 1; break;
		case kMsgRestart:	request.what = kMsgRestartUnit; verb = 2; break;
		case kMsgEnable:	request.what = kMsgEnableUnit; verb = 3; break;
		case kMsgDisable:	request.what = kMsgDisableUnit; verb = 4; break;
		default:
			return;
	}
	request.AddString("unit", unit.fName.String());
	fWorker->PostMessage(&request);

	fBusy = true;
	_UpdateActionButtons();
	_SetStatus(progress_text(verb, unit.fName.String()).String());
}


void
ServicesWindow::_SetStatus(const char* text)
{
	fStatusLabel->SetText(text != NULL ? text : "");
}


void
ServicesWindow::_ShowCountStatus()
{
	BString status(B_TRANSLATE("%count% units, %manager%"));
	BString count;
	count << fUnits.CountItems();
	status.ReplaceFirst("%count%", count);
	status.ReplaceFirst("%manager%", fUsesUser
		? B_TRANSLATE("user manager") : B_TRANSLATE("system manager"));
	_SetStatus(status.String());
}


void
ServicesWindow::_HandleListFailure(const char* detail)
{
	fLoading = false;
	fUnits.MakeEmpty();
	_RebuildList();
	fList->SetState(kListError, detail);
	_ShowSelectedDetail(false);
	_SetStatus(B_TRANSLATE("Can't reach the service manager."));
	_UpdateActionButtons();
}


void
ServicesWindow::_ShowError(BMessage* message)
{
	if (message->GetBool("cancelled", false)) {
		fBusy = false;
		_ShowCountStatus();
		_UpdateActionButtons();
		return;
	}

	const char* operation = "";
	const char* detail = "";
	const char* unit = "";
	const char* verb = NULL;
	message->FindString("operation", &operation);
	message->FindString("detail", &detail);
	message->FindString("unit", &unit);
	message->FindString("verb", &verb);

	if (strcmp(operation, "connect") == 0 || strcmp(operation, "list") == 0) {
		_HandleListFailure(detail);
		return;
	}

	if (strcmp(operation, "journal") == 0) {
		BString text(B_TRANSLATE("Couldn't read the journal."));
		text << "\n" << detail;
		fJournalView->SetText(text.String());
		return;
	}

	// Denied / access errors are expected for unprivileged system units.
	fBusy = false;
	BString title = failure_text(verb_index(verb), unit);
	_SetStatus(title.String());
	_UpdateActionButtons();

	BString text(title);
	text << "\n" << detail;
	BAlert* alert = new BAlert("services error", text.String(),
		B_TRANSLATE("OK"), NULL, NULL, B_WIDTH_AS_USUAL, B_WARNING_ALERT);
	alert->Go(NULL);
}


void
ServicesWindow::_HandleUnitsBatch(BMessage* message)
{
	BObjectList<ServicesUnit, true>* incoming = NULL;
	if (message->FindPointer("units", (void**)&incoming) != B_OK
			|| incoming == NULL)
		return;

	for (int32 i = 0; i < incoming->CountItems(); i++) {
		ServicesUnit* unit = incoming->ItemAt(i);
		if (unit == NULL)
			continue;
		fUnits.AddItem(new ServicesUnit(*unit));
		fList->UpdateUnit(*unit);
	}
	incoming->MakeEmpty();
	delete incoming;
}


void
ServicesWindow::_HandleUnitsReady(BMessage* message)
{
	bool user = false;
	message->FindBool("user", &user);
	fUsesUser = user;

	// Final pass so any filter change mid-load is applied once.
	fLoading = false;
	fList->SetState(kListReady);
	_RebuildList();
	_ShowSelectedDetail(false);
	_UpdateActionButtons();
	_ShowCountStatus();
}


void
ServicesWindow::_HandleUnitUpdated(BMessage* message)
{
	ServicesUnit unit;
	if (!ServicesUnit::FromMessage(message, &unit))
		return;

	for (int32 i = 0; i < fUnits.CountItems(); i++) {
		ServicesUnit* existing = fUnits.ItemAt(i);
		if (existing != NULL && existing->fName == unit.fName) {
			*existing = unit;
			if (!fLoading)
				fList->UpdateUnit(unit);
			_ShowSelectedDetail(false);
			_UpdateActionButtons();
			return;
		}
	}

	fUnits.AddItem(new ServicesUnit(unit));
	if (fLoading)
		return;

	// Only touch the visible list for units the filter accepts; a
	// non-matching unit must not trigger a full rebuild.
	if (unit.MatchesFilter(fUnitFilter) && unit.MatchesText(fFilterText))
		fList->UpdateUnit(unit);

	_ShowCountStatus();
	_UpdateActionButtons();
}


void
ServicesWindow::_HandleUnitRemoved(BMessage* message)
{
	const char* name = "";
	if (message->FindString("unit", &name) != B_OK || name == NULL)
		return;

	for (int32 i = 0; i < fUnits.CountItems(); i++) {
		ServicesUnit* existing = fUnits.ItemAt(i);
		if (existing != NULL && existing->fName == name) {
			fUnits.RemoveItem(existing);
			break;
		}
	}
	fList->RemoveUnit(name);
	_ShowSelectedDetail(false);
	_ShowCountStatus();
	_UpdateActionButtons();
}


void
ServicesWindow::_HandleJournal(BMessage* message)
{
	const char* text = "";
	message->FindString("text", &text);
	if (text == NULL || text[0] == '\0')
		text = B_TRANSLATE("No log entries.");
	fJournalView->SetText(text);
}


void
ServicesWindow::_HandleActionDone(BMessage* message)
{
	const char* unit = "";
	const char* verb = "";
	message->FindString("unit", &unit);
	message->FindString("verb", &verb);

	fBusy = false;
	_SetStatus(done_text(verb_index(verb), unit).String());

	// Selection may have changed active state; refresh the detail pane.
	_ShowSelectedDetail(true);
	_UpdateActionButtons();
}


void
ServicesWindow::_UpdateActionButtons()
{
	ServicesUnit unit = fList->SelectedUnit();
	bool usable = fList->HasSelection() && !fLoading && !fBusy;
	bool active = unit.fActiveState == "active";
	bool inactive = unit.fActiveState == "inactive";

	bool start = usable && !active;
	bool stop = usable && !inactive;

	fStartButton->SetEnabled(start);
	fStopButton->SetEnabled(stop);
	fRestartButton->SetEnabled(usable);
	fEnableButton->SetEnabled(usable);
	fDisableButton->SetEnabled(usable);

	fStartItem->SetEnabled(start);
	fStopItem->SetEnabled(stop);
	fRestartItem->SetEnabled(usable);
	fEnableItem->SetEnabled(usable);
	fDisableItem->SetEnabled(usable);
	fRefreshItem->SetEnabled(!fLoading);
}
