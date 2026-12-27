/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _POLICY_KIT_H
#define _POLICY_KIT_H


#include <sys/types.h>

#include <OS.h>
#include <SupportDefs.h>


class BMessage;


namespace BPrivate {


// The process that sent a message, identified by pid, start time and uid.
class PolicySubject {
public:
								PolicySubject();

	static	status_t			FromMessage(const BMessage* message,
									PolicySubject* subject);

			pid_t				Team() const	{ return fTeam; }
			uid_t				Uid() const		{ return fUid; }
			uint64				StartTime() const { return fStartTime; }

private:
			pid_t				fTeam;
			uid_t				fUid;
			uint64				fStartTime;
};


class PolicyAuthority {
public:
	// B_OK when allowed, B_NOT_ALLOWED when denied. Blocks while the
	// session's agent prompts if allowInteraction is set.
	static	status_t			Check(const PolicySubject& subject,
									const char* actionId,
									bool allowInteraction);
};


}	// namespace BPrivate


#endif	// _POLICY_KIT_H
