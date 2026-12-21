/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 */

#ifndef _CODER_WINDOW_H
#define _CODER_WINDOW_H

#include <Messenger.h>
#include <ObjectList.h>
#include <String.h>
#include <Window.h>


class BButton;
class BFilePanel;
class BStringView;
class BTextControl;
class CoderItem;
class ConversationView;


enum {
	M_OPEN_FOLDER		= 'COpF',
	M_FOLDER_SELECTED	= 'CFoRs',
	M_SEND_PROMPT		= 'CSend',
	M_ASK_PROMPT		= 'CAsk',
	M_STOP			= 'CStop',
	M_SHOW_SESSIONS		= 'CSsLs',
	M_SESSION_PICK		= 'CSsPk',
	M_DETACH_SESSION	= 'CDtch'
};


// Main window: folder picker, prompt entry, streamed conversation with
// tool rows, approval alerts, session list.
class CoderWindow : public BWindow {
public:
					CoderWindow(BRect frame);
	virtual				~CoderWindow();

	virtual	void			MessageReceived(BMessage* message);
	virtual	bool			QuitRequested();

	void				SetJunoClient(const BMessenger& client);

private:
	void				_BuildInterface();
	void				_OpenFolderPanel();
	void				_SendPrompt();
	void				_SendAsk();
	void				_Stop();
	void				_ShowSessions();
	void				_ShowApproval(const BString& approval,
					const BString& text);
	void				_SetStatus(const BString& text);
	void				_UpdateButtons();
	CoderItem*			_EnsureTextItem();
	void				_HandleEvent(BMessage* message);
	void				_HandleAskEvent(BMessage* message);
	void				_HandleSessions(BMessage* message);
	void				_ResetConversation();

	ConversationView*		fConversation;
	BTextControl*			fPromptControl;
	BButton*			fSendButton;
	BButton*			fAskButton;
	BButton*			fStopButton;
	BButton*			fSessionsButton;
	BButton*			fOpenButton;
	BStringView*			fFolderLabel;
	BStringView*			fStatusLabel;

	BMessenger			fJuno;
	BFilePanel*			fFilePanel;
	BString				fFolderPath;
	BString				fSessionId;

	CoderItem*			fCurrentText;	// streaming assistant text
	CoderItem*			fCurrentAsk;	// streaming ask answer
	CoderItem*			fCurrentTool;	// running tool row
	bool				fTurnRunning;
};


#endif // _CODER_WINDOW_H
