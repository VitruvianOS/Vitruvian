/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 */

#ifndef _JUNO_CLIENT_H
#define _JUNO_CLIENT_H

#include <Looper.h>
#include <Messenger.h>
#include <String.h>


// Requests carry their arguments as BMessage fields. Replies, stream
// frames and daemon events come back to the window as M_JUNO_* messages.
enum {
	M_JUNO_CREATE_SESSION	= 'JcSs',	// "cwd"
	M_JUNO_SEND_PROMPT	= 'JpTt',	// "text"
	M_JUNO_ASK		= 'Jask',	// "text"
	M_JUNO_STOP		= 'Jstp',
	M_JUNO_APPROVE		= 'Japv',	// "approval", "decision"
	M_JUNO_LIST_SESSIONS	= 'Jlst',
	M_JUNO_ATTACH		= 'Jatt',	// "session"
	M_JUNO_DETACH		= 'Jdtc',	// "session"

	M_JUNO_SESSION_CREATED	= 'Jscr',	// "session"+"cwd" or "error"
	M_JUNO_PROMPT_STATUS	= 'Jpst',	// absent "error" = accepted
	M_JUNO_ASK_EVENT	= 'JasE',	// "event", "text", "command"
	M_JUNO_SESSIONS		= 'Jsls',	// parallel string/bool arrays
	M_JUNO_ATTACHED		= 'Jatd',	// "session", optional "error"
	M_JUNO_DETACHED		= 'Jdtd',	// "session"
	M_JUNO_EVENT		= 'Jevt',	// "event", "data", "dropped"
	M_JUNO_ERROR		= 'Jerr'	// "where", "error"
};


// Owns every junocode daemon connection. All socket I/O happens on this
// looper's thread (or on the stream reader threads it starts); the window
// only posts requests and receives M_JUNO_* replies.
class JunoClient : public BLooper {
public:
							JunoClient(const BMessenger& target);
	virtual						~JunoClient();

	virtual	void					MessageReceived(BMessage* message);
	virtual	void					Quit();

private:
	// framing: u32 host-order length + UTF-8 JSON body
	status_t				_WriteFrame(int fd, const BString& body);
	status_t				_ReadFrame(int fd, BString& body, uint32 limit);

	// daemon lifecycle (protocol.md: hello first, spawn when no listener)
	int					_EnsureControl();
	int					_Dial();
	void					_SpawnDaemon();
	void					_ResetControl();
	status_t				_SendHello(int fd);
	status_t				_Call(const BString& request, BMessage& reply,
						BString* error = NULL);
	static	void				_JsonString(BString& out, const char* value);
	static	BString				_SocketPath();

	// operations
	void					_CreateSession(const char* cwd);
	void					_SendPrompt(const char* text);
	void					_Ask(const char* text);
	void					_Stop();
	void					_Approve(const char* approval, const char* decision);
	void					_ListSessions();
	void					_Attach(const char* sid);
	void					_Detach(const char* sid);

	// streams
	void					_OpenEvents(const char* sid);
	void					_CloseEvents();
	void					_CloseAsk();
	void					_EventsLoop(int fd);
	void					_AskLoop(int fd);

	BMessenger				fTarget;
	int					fControlFd;
	int					fEventsFd;
	int					fAskFd;
	thread_id				fEventsThread;
	thread_id				fAskThread;
	int64					fNextId;
	BString					fSessionId;
};


#endif // _JUNO_CLIENT_H
