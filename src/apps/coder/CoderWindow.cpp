/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 */

#include "CoderWindow.h"

#include <stdio.h>
#include <stdlib.h>

#include <Alert.h>
#include <AppDefs.h>
#include <Button.h>
#include <Catalog.h>
#include <Entry.h>
#include <FilePanel.h>
#include <GroupLayout.h>
#include <InterfaceDefs.h>
#include <Messenger.h>
#include <Menu.h>
#include <MenuBar.h>
#include <MenuItem.h>
#include <Message.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <SeparatorItem.h>
#include <StringView.h>
#include <TextControl.h>
#include <View.h>

#include "ConversationView.h"
#include "JunoClient.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "CoderWindow"


static void
_ExtractDetails(BMessage& data, BString& out)
{
	BString head;
	if (data.FindString("head", &head) == B_OK) {
		out = head;
	} else {
		BMessage lines;
		if (data.FindMessage("head", &lines) == B_OK) {
			for (int32 i = 0; i < 60; i++) {
				char key[16];
				snprintf(key, sizeof(key), "%ld", (long)i);
				BString line;
				if (lines.FindString(key, &line) != B_OK)
					break;
				if (i > 0)
					out << "\n";
				out << line;
			}
		}
	}
	out.Truncate(4000, true);
}


CoderWindow::CoderWindow(BRect frame)
	:
	BWindow(frame, B_TRANSLATE_SYSTEM_NAME("Coder"), B_TITLED_WINDOW,
		B_AUTO_UPDATE_SIZE_LIMITS | B_ASYNCHRONOUS_CONTROLS
			| B_QUIT_ON_WINDOW_CLOSE),
	fFilePanel(NULL),
	fTurnRunning(false)
{
	_BuildInterface();
}


CoderWindow::~CoderWindow()
{
	delete fFilePanel;
}


void
CoderWindow::_BuildInterface()
{
	BGroupLayout* layout = new BGroupLayout(B_VERTICAL, 0);
	SetLayout(layout);

	// menu bar
	BMenuBar* menuBar = new BMenuBar("menubar");
	BMenu* fileMenu = new BMenu(B_TRANSLATE("File"));
	fileMenu->AddItem(new BMenuItem(B_TRANSLATE("Open Folder…"),
		new BMessage(M_OPEN_FOLDER), 'O'));
	fileMenu->AddItem(new BSeparatorItem());
	fileMenu->AddItem(new BMenuItem(B_TRANSLATE("Quit"),
		new BMessage(B_QUIT_REQUESTED), 'Q'));
	menuBar->AddItem(fileMenu);
	layout->AddView(0, menuBar, 0.0f);

	// toolbar row
	BView* toolbar = new BView("toolbar", B_WILL_DRAW);
	toolbar->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	BGroupLayout* toolbarLayout = new BGroupLayout(B_HORIZONTAL, 8);
	toolbar->SetLayout(toolbarLayout);
	toolbarLayout->SetInsets(8, 6, 8, 6);

	fFolderLabel = new BStringView("folder",
		B_TRANSLATE("No folder selected"));
	fOpenButton = new BButton("open", B_TRANSLATE("Open Folder…"),
		new BMessage(M_OPEN_FOLDER));
	fSessionsButton = new BButton("sessions", B_TRANSLATE("Sessions"),
		new BMessage(M_SHOW_SESSIONS));
	fStopButton = new BButton("stop", B_TRANSLATE("Stop"),
		new BMessage(M_STOP));
	fStopButton->SetEnabled(false);

	toolbarLayout->AddView(fFolderLabel, 1.0f);
	toolbarLayout->AddView(fOpenButton, 0.0f);
	toolbarLayout->AddView(fSessionsButton, 0.0f);
	toolbarLayout->AddView(fStopButton, 0.0f);
	layout->AddView(1, toolbar, 0.0f);

	// the conversation fills the window
	fConversation = new ConversationView("conversation");
	layout->AddView(2, fConversation, 1.0f);

	// prompt row
	BView* promptBar = new BView("promptbar", B_WILL_DRAW);
	promptBar->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	BGroupLayout* promptLayout = new BGroupLayout(B_HORIZONTAL, 8);
	promptBar->SetLayout(promptLayout);
	promptLayout->SetInsets(8, 6, 8, 6);

	fPromptControl = new BTextControl("prompt", B_TRANSLATE("Prompt"), "",
		new BMessage(M_SEND_PROMPT));
	fSendButton = new BButton("send", B_TRANSLATE("Send"),
		new BMessage(M_SEND_PROMPT));
	fAskButton = new BButton("ask", B_TRANSLATE("Ask"),
		new BMessage(M_ASK_PROMPT));
	fSendButton->SetEnabled(false);
	fAskButton->SetEnabled(false);

	promptLayout->AddView(fPromptControl, 1.0f);
	promptLayout->AddView(fSendButton, 0.0f);
	promptLayout->AddView(fAskButton, 0.0f);
	layout->AddView(3, promptBar, 0.0f);

	// status line
	BView* statusRow = new BView("statusrow", B_WILL_DRAW);
	statusRow->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
	BGroupLayout* statusLayout = new BGroupLayout(B_HORIZONTAL, 0);
	statusRow->SetLayout(statusLayout);
	statusLayout->SetInsets(8, 0, 8, 4);
	fStatusLabel = new BStringView("status",
		B_TRANSLATE("Choose a folder to begin."));
	statusLayout->AddView(fStatusLabel, 1.0f);
	layout->AddView(4, statusRow, 0.0f);
}


void
CoderWindow::SetJunoClient(const BMessenger& client)
{
	fJuno = client;
}


void
CoderWindow::_UpdateButtons()
{
	bool hasSession = !fSessionId.IsEmpty();
	fSendButton->SetEnabled(hasSession);
	fAskButton->SetEnabled(hasSession);
	fStopButton->SetEnabled(fTurnRunning || fCurrentAsk != NULL);
}


void
CoderWindow::_SetStatus(const BString& status)
{
	BString text(status);
	text.Truncate(100, true);
	fStatusLabel->SetText(text.String());
}


void
CoderWindow::_ResetConversation()
{
	fCurrentText = NULL;
	fCurrentAsk = NULL;
	fCurrentTool = NULL;
	fTurnRunning = false;
	fConversation->MakeEmpty();
	_UpdateButtons();
}


void
CoderWindow::_OpenFolderPanel()
{
	if (fFilePanel == NULL) {
		fFilePanel = new BFilePanel(B_OPEN_PANEL, new BMessenger(this),
			NULL, B_DIRECTORY_NODE, false,
			new BMessage(M_FOLDER_SELECTED), NULL, true);
		fFilePanel->Window()->SetTitle(B_TRANSLATE("Choose a folder"));
	}
	fFilePanel->Show();
}


void
CoderWindow::_SendPrompt()
{
	BString text(fPromptControl->Text());
	text.Trim();
	if (text.IsEmpty())
		return;
	if (fSessionId.IsEmpty()) {
		fConversation->AddError(B_TRANSLATE("Choose a folder first."));
		return;
	}

	fConversation->AddPrompt(text);
	fPromptControl->SetText("");
	fCurrentText = NULL;

	BMessage send(M_JUNO_SEND_PROMPT);
	send.AddString("text", text);
	fJuno.SendMessage(&send);

	fTurnRunning = true;
	_SetStatus(B_TRANSLATE("sending…"));
	_UpdateButtons();
}


void
CoderWindow::_SendAsk()
{
	BString text(fPromptControl->Text());
	text.Trim();
	if (text.IsEmpty())
		return;
	if (fSessionId.IsEmpty()) {
		fConversation->AddError(B_TRANSLATE("Choose a folder first."));
		return;
	}

	fConversation->AddPrompt(BString(B_TRANSLATE("[ask] ")) << text);
	fPromptControl->SetText("");
	fCurrentAsk = fConversation->AddAsk();

	BMessage send(M_JUNO_ASK);
	send.AddString("text", text);
	fJuno.SendMessage(&send);

	_SetStatus(B_TRANSLATE("asking…"));
	_UpdateButtons();
}


void
CoderWindow::_Stop()
{
	BMessage stop(M_JUNO_STOP);
	fJuno.SendMessage(&stop);
	_SetStatus(B_TRANSLATE("stopping…"));
}


void
CoderWindow::_ShowSessions()
{
	BMessage list(M_JUNO_LIST_SESSIONS);
	fJuno.SendMessage(&list);
}


void
CoderWindow::_ShowApproval(const BString& approval, const BString& text)
{
	BAlert* alert = new BAlert(B_TRANSLATE("Approval required"),
		text.String(), B_TRANSLATE("Allow once"), B_TRANSLATE("Deny"),
		B_TRANSLATE("Always"), B_WIDTH_AS_USUAL, B_STOP_ALERT);
	int32 which = alert->Go();

	const char* decision = "deny";
	if (which == 0)
		decision = "approve";
	else if (which == 2)
		decision = "always";

	BMessage approve(M_JUNO_APPROVE);
	approve.AddString("approval", approval);
	approve.AddString("decision", decision);
	fJuno.SendMessage(&approve);
}


CoderItem*
CoderWindow::_EnsureTextItem()
{
	if (fCurrentText == NULL)
		fCurrentText = fConversation->AddText("");
	return fCurrentText;
}


void
CoderWindow::_HandleEvent(BMessage* message)
{
	BString event;
	message->FindString("event", &event);

	int32 dropped = 0;
	if (message->FindInt32("dropped", &dropped) == B_OK && dropped > 0) {
		BString note;
		note << dropped << " events dropped";
		_SetStatus(note);
	}

	BMessage data;
	bool hasData = message->FindMessage("data", &data) == B_OK;

	if (event == "agent.delta") {
		BString text;
		if (hasData)
			data.FindString("text", &text);
		if (!text.IsEmpty())
			fConversation->AppendTo(_EnsureTextItem(), text);
	} else if (event == "agent.assistant") {
		BString text;
		if (hasData && data.FindString("text", &text) == B_OK
			&& !text.IsEmpty()) {
			fConversation->AppendTo(_EnsureTextItem(), text);
		}
		fCurrentText = NULL;
	} else if (event == "agent.tool_call") {
		BString name;
		if (hasData)
			data.FindString("name", &name);
		if (name.IsEmpty())
			name = "tool";
		fCurrentTool = fConversation->AddTool(name);
		_SetStatus(B_TRANSLATE("running tool…"));
	} else if (event == "agent.tool_result") {
		bool ok = true;
		BString summary;
		BString details;
		if (hasData) {
			data.FindBool("ok", &ok);
			data.FindString("summary", &summary);
			_ExtractDetails(data, details);
		}
		if (fCurrentTool == NULL)
			fCurrentTool = fConversation->AddTool(B_TRANSLATE("tool"));
		fCurrentTool->SetToolResult(ok, summary, details);
		fConversation->RefreshItem(fCurrentTool);
		fCurrentTool = NULL;
	} else if (event == "agent.approval") {
		BString id;
		BString tool;
		BString summary;
		BString diff;
		if (hasData) {
			data.FindString("id", &id);
			data.FindString("tool", &tool);
			data.FindString("summary", &summary);
			data.FindString("diff", &diff);
		}
		BString text;
		text << B_TRANSLATE("The agent wants to run: ")
			<< (tool.IsEmpty() ? "?" : tool.String());
		if (!summary.IsEmpty())
			text << "\n\n" << summary;
		if (!diff.IsEmpty())
			text << "\n\n" << diff;
		text.Truncate(900, true);
		_ShowApproval(id, text);
	} else if (event == "agent.decision") {
		BString decision;
		BString by;
		if (hasData) {
			data.FindString("decision", &decision);
			data.FindString("by", &by);
		}
		BString note(B_TRANSLATE("approval: "));
		note << decision;
		if (!by.IsEmpty())
			note << " (" << by << ")";
		_SetStatus(note);
	} else if (event == "agent.turn_end") {
		BString reason;
		if (hasData)
			data.FindString("reason", &reason);
		fCurrentText = NULL;
		fCurrentTool = NULL;
		fTurnRunning = false;
		if (reason.IsEmpty())
			_SetStatus(B_TRANSLATE("turn ended"));
		else {
			BString note(B_TRANSLATE("turn ended: "));
			note << reason;
			_SetStatus(note);
		}
		_UpdateButtons();
	} else if (event == "agent.error") {
		BString text;
		if (hasData) {
			if (data.FindString("message", &text) != B_OK)
				data.FindString("msg", &text);
			if (text.IsEmpty())
				data.FindString("error", &text);
		}
		if (text.IsEmpty())
			text = B_TRANSLATE("agent error");
		fConversation->AddError(text);
		fCurrentText = NULL;
		fCurrentTool = NULL;
		fTurnRunning = false;
		_SetStatus(B_TRANSLATE("agent error"));
		_UpdateButtons();
	} else if (event == "agent.thinking") {
		_SetStatus(B_TRANSLATE("thinking…"));
	} else if (event == "agent.restart") {
		_SetStatus(B_TRANSLATE("model restart"));
	}
}


void
CoderWindow::_HandleAskEvent(BMessage* message)
{
	BString error;
	if (message->FindString("error", &error) == B_OK) {
		fConversation->AddError(error);
		fCurrentAsk = NULL;
		_SetStatus(B_TRANSLATE("ask failed"));
		_UpdateButtons();
		return;
	}

	BString event;
	message->FindString("event", &event);

	if (event == "ask.delta") {
		BString text;
		message->FindString("text", &text);
		if (!text.IsEmpty()) {
			if (fCurrentAsk == NULL)
				fCurrentAsk = fConversation->AddAsk();
			fConversation->AppendTo(fCurrentAsk, text);
		}
	} else if (event == "ask.restart") {
		if (fCurrentAsk != NULL) {
			fCurrentAsk->SetText("");
			fConversation->RefreshItem(fCurrentAsk);
		} else
			fCurrentAsk = fConversation->AddAsk();
	} else if (event == "ask.done") {
		fCurrentAsk = NULL;
		_SetStatus(B_TRANSLATE("ask complete"));
	} else if (event == "ask.cancelled") {
		fCurrentAsk = NULL;
		_SetStatus(B_TRANSLATE("ask stopped"));
	}
	_UpdateButtons();
}


void
CoderWindow::_HandleSessions(BMessage* message)
{
	BString error;
	if (message->FindString("error", &error) == B_OK) {
		fConversation->AddError(error);
		return;
	}

	BPopUpMenu menu(B_TRANSLATE("Sessions"));
	bool any = false;
	for (int32 i = 0; ; i++) {
		BString id;
		if (message->FindString("ids", i, &id) != B_OK)
			break;
		BString state;
		BString cwd;
		message->FindString("states", i, &state);
		message->FindString("cwds", i, &cwd);

		BString label;
		if (!state.IsEmpty())
			label << state << "  ";
		label << cwd;
		if (id == fSessionId)
			label << " *";
		label.Truncate(60, true);

		BMessage pick(M_SESSION_PICK);
		pick.AddString("session", id);
		menu.AddItem(new BMenuItem(label.String(), new BMessage(pick)));
		any = true;
	}
	if (!any) {
		BMenuItem* empty = new BMenuItem(B_TRANSLATE("No sessions"), NULL);
		empty->SetEnabled(false);
		menu.AddItem(empty);
	}
	if (!fSessionId.IsEmpty()) {
		menu.AddItem(new BSeparatorItem());
		menu.AddItem(new BMenuItem(B_TRANSLATE("Detach"),
			new BMessage(M_DETACH_SESSION)));
	}

	BPoint where = fSessionsButton->ConvertToScreen(
		BPoint(0, fSessionsButton->Bounds().bottom));
	BMenuItem* selected = menu.Go(where, false, false, false);
	if (selected != NULL && selected->Message() != NULL) {
		BMessage pick(*selected->Message());
		PostMessage(&pick);
	}
}


void
CoderWindow::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case M_OPEN_FOLDER:
			_OpenFolderPanel();
			break;

		case M_FOLDER_SELECTED:
		{
			entry_ref ref;
			if (message->FindRef("refs", &ref) != B_OK)
				break;
			BEntry entry(&ref);
			BPath path;
			if (entry.GetPath(&path) != B_OK)
				break;

			fFolderPath = path.Path();
			BString label(B_TRANSLATE("Folder: "));
			label << fFolderPath;
			label.Truncate(64, true);
			fFolderLabel->SetText(label.String());

			BString note(B_TRANSLATE("folder: "));
			note << fFolderPath;
			_ResetConversation();
			fConversation->AddStatus(note);

			// switch sessions: release the old one, open the new one
			if (!fSessionId.IsEmpty()) {
				BMessage detach(M_JUNO_DETACH);
				detach.AddString("session", fSessionId);
				fJuno.SendMessage(&detach);
			}
			BMessage create(M_JUNO_CREATE_SESSION);
			create.AddString("cwd", fFolderPath);
			fJuno.SendMessage(&create);
			_SetStatus(B_TRANSLATE("opening session…"));
			break;
		}

		case M_SEND_PROMPT:
			_SendPrompt();
			break;

		case M_ASK_PROMPT:
			_SendAsk();
			break;

		case M_STOP:
			_Stop();
			break;

		case M_SHOW_SESSIONS:
			_ShowSessions();
			break;

		case M_SESSION_PICK:
		{
			BString sid;
			message->FindString("session", &sid);
			if (!sid.IsEmpty()) {
				BMessage attach(M_JUNO_ATTACH);
				attach.AddString("session", sid);
				fJuno.SendMessage(&attach);
				_SetStatus(B_TRANSLATE("attaching…"));
			}
			break;
		}

		case M_DETACH_SESSION:
			if (!fSessionId.IsEmpty()) {
				BMessage detach(M_JUNO_DETACH);
				detach.AddString("session", fSessionId);
				fJuno.SendMessage(&detach);
				_SetStatus(B_TRANSLATE("detaching…"));
			}
			break;

		case M_JUNO_SESSION_CREATED:
		{
			BString error;
			if (message->FindString("error", &error) == B_OK) {
				fConversation->AddError(BString(
					B_TRANSLATE("cannot open session: ")) << error);
				_SetStatus(B_TRANSLATE("no session"));
				_UpdateButtons();
				break;
			}
			BString sid;
			message->FindString("session", &sid);
			fSessionId = sid;
			BString note(B_TRANSLATE("session ready: "));
			note << sid;
			fConversation->AddStatus(note);
			_SetStatus(B_TRANSLATE("ready — type a prompt"));
			_UpdateButtons();
			break;
		}

		case M_JUNO_PROMPT_STATUS:
		{
			BString error;
			if (message->FindString("error", &error) == B_OK) {
				fConversation->AddError(error);
				fTurnRunning = false;
				_SetStatus(B_TRANSLATE("not sent"));
			} else
				_SetStatus(B_TRANSLATE("turn running…"));
			_UpdateButtons();
			break;
		}

		case M_JUNO_ASK_EVENT:
			_HandleAskEvent(message);
			break;

		case M_JUNO_SESSIONS:
			_HandleSessions(message);
			break;

		case M_JUNO_ATTACHED:
		{
			BString sid;
			message->FindString("session", &sid);
			fSessionId = sid;
			fCurrentText = NULL;
			fCurrentAsk = NULL;
			fCurrentTool = NULL;
			fTurnRunning = false;
			BString note(B_TRANSLATE("attached: "));
			note << sid;
			_SetStatus(note);
			_UpdateButtons();
			break;
		}

		case M_JUNO_DETACHED:
			fSessionId = "";
			fCurrentText = NULL;
			fCurrentAsk = NULL;
			fCurrentTool = NULL;
			fTurnRunning = false;
			_SetStatus(B_TRANSLATE("detached"));
			_UpdateButtons();
			break;

		case M_JUNO_EVENT:
			_HandleEvent(message);
			break;

		case M_JUNO_ERROR:
		{
			BString where;
			BString error;
			message->FindString("where", &where);
			message->FindString("error", &error);
			BString text;
			if (!where.IsEmpty())
				text << where << ": ";
			text << error;
			fConversation->AddError(text);
			break;
		}

		default:
			BWindow::MessageReceived(message);
			break;
	}
}


bool
CoderWindow::QuitRequested()
{
	// detach only: an agent session has no terminal and the daemon must
	// outlive the window
	if (!fSessionId.IsEmpty() && fJuno.IsValid()) {
		BMessage detach(M_JUNO_DETACH);
		detach.AddString("session", fSessionId);
		BMessage reply;
		fJuno.SendMessage(&detach, &reply, 3000000);
	}
	return true;
}
