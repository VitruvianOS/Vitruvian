/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _POLICY_KIT_H
#define _POLICY_KIT_H


#include <sys/types.h>

#include <OS.h>
#include <String.h>
#include <StringList.h>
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


// Runs a helper binary as root through pkexec. Exit codes 126 and 127 are
// pkexec's own: dismissed prompt and not authorized or not found.
class PrivilegedHelper {
public:
	enum {
		kInput			= 1 << 0,	// pipe to the helper's stdin
		kOutput			= 1 << 1,	// pipe from the helper's stdout
		kError			= 1 << 2,	// pipe from the helper's stderr
		kErrorToOutput	= 1 << 3,	// stderr shares the output pipe
		kNullInput		= 1 << 4	// stdin reads /dev/null
	};

								PrivilegedHelper(const char* helperPath);
								~PrivilegedHelper();

			status_t			AddArg(const char* argument);

	// NULL-terminated list, or NULL to inherit the caller's environment.
			void				SetEnvironment(const char* const* environment);

			status_t			Start(uint32 flags);

			pid_t				Pid() const		{ return fPid; }
			int					InputFd() const	{ return fInput; }
			int					OutputFd() const { return fOutput; }
			int					ErrorFd() const	{ return fError; }
			void				CloseInput();

			void				Signal(int signal);

	// Waits for the helper and closes its pipes. The exit code is -1 when
	// it was killed by a signal, which is then stored in _signal. With
	// killAfter set, the helper is sent SIGKILL once that time passed.
			status_t			Wait(int* _exitCode, int* _signal = NULL,
									bigtime_t killAfter = B_INFINITE_TIMEOUT);

	// Starts, feeds input, collects output and waits. Capture keeps only
	// the last maxCapture bytes when that is non-zero. On timeout the
	// helper is killed and B_TIMED_OUT returned. A spawn failure returns
	// its error with the exit code set to 127.
			status_t			Run(const char* input, size_t inputLength,
									BString* _output, BString* _error,
									int* _exitCode, bool errorToOutput = false,
									size_t maxCapture = 0,
									bigtime_t timeout = B_INFINITE_TIMEOUT);

private:
			BString				fHelperPath;
			BStringList			fArgs;
			const char* const*	fEnvironment;
			pid_t				fPid;
			int					fInput;
			int					fOutput;
			int					fError;
};


}	// namespace BPrivate


#endif	// _POLICY_KIT_H
