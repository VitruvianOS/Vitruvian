/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _AUTHORIZATION_H
#define _AUTHORIZATION_H


#include <sys/types.h>

#include <Messenger.h>
#include <String.h>
#include <SupportDefs.h>


class BMessage;


// Asks the system's policy authority whether a process may perform an
// action. The session's authentication agent prompts when the policy wants
// the user to confirm.
class BAuthorization {
public:
								BAuthorization(const char* action);
	virtual						~BAuthorization();

			status_t			InitCheck() const;

			const char*			Action() const;

	// The subject is the process that sent the message.
			status_t			SetSubject(const BMessage* request);

	// B_OK when allowed, B_NOT_ALLOWED when denied, B_TIMED_OUT when the
	// authority did not answer. Blocks while the user is prompted.
			status_t			Check(bool interactive = true);

	// Runs the check on its own thread and sends replyTo a message with
	// the what code, the "be:action" string and the "be:result" int32.
			status_t			CheckAsync(BMessenger replyTo, uint32 what,
									bool interactive = true);

	// Checks the calling process.
	static	status_t			CheckSelf(const char* action,
									bool interactive = true);

private:
	virtual	void				_ReservedAuthorization1();
	virtual	void				_ReservedAuthorization2();
	virtual	void				_ReservedAuthorization3();
	virtual	void				_ReservedAuthorization4();

								BAuthorization(const BAuthorization&);
			BAuthorization&		operator=(const BAuthorization&);

			BString				fAction;
			pid_t				fTeam;
			uid_t				fUid;
			uint64				fStartTime;
			uint64				fSerial;
			status_t			fInitStatus;
			uint32				_reserved[2];
};


#endif	// _AUTHORIZATION_H
