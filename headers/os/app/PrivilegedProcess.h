/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _PRIVILEGED_PROCESS_H
#define _PRIVILEGED_PROCESS_H


#include <sys/types.h>

#include <OS.h>
#include <String.h>
#include <StringList.h>
#include <SupportDefs.h>


// Runs a helper binary as root once the user is authorized. Exit codes 126
// and 127 belong to the launcher: dismissed prompt, and not authorized or
// not found.
class BPrivilegedProcess {
public:
	enum {
		B_PIPE_INPUT		= 1 << 0,	// pipe to the helper's stdin
		B_PIPE_OUTPUT		= 1 << 1,	// pipe from the helper's stdout
		B_PIPE_ERROR		= 1 << 2,	// pipe from the helper's stderr
		B_ERROR_TO_OUTPUT	= 1 << 3,	// stderr shares the output pipe
		B_NULL_INPUT		= 1 << 4	// stdin reads /dev/null
	};

								BPrivilegedProcess(const char* helperPath);
	virtual						~BPrivilegedProcess();

			status_t			InitCheck() const;

			status_t			AddArg(const char* argument);

	// NULL-terminated list, or NULL to inherit the caller's environment.
	// The array and its strings must stay valid until Run or Start returns.
			void				SetEnvironment(const char* const* environment);

			status_t			Start(uint32 flags);

			pid_t				ProcessID() const;
			int					InputFD() const;
			int					OutputFD() const;
			int					ErrorFD() const;
			void				CloseInput();

			void				Signal(int signal);

	// Waits for the helper and closes its pipes. The exit code is -1 when
	// it was killed by a signal, which is then stored in _signal. With
	// killAfter set, the helper is sent SIGKILL once that time passed and
	// B_TIMED_OUT is returned if it still has not exited a second later
	// (a helper running as root cannot be killed by the caller); its pid
	// is then kept and it is left to be reaped later.
			status_t			Wait(int* _exitCode, int* _signal = NULL,
									bigtime_t killAfter = B_INFINITE_TIMEOUT);

	// Starts, feeds input, collects output and waits. Capture keeps only
	// the last maxCapture bytes when that is non-zero. Input is written
	// while output is read, so a helper that fills its output before
	// reading cannot deadlock the call; a helper that stops reading just
	// ends the input. On timeout the pipes are closed, the helper is
	// killed and B_TIMED_OUT returned; a helper that survives the kill is
	// left behind. A spawn failure returns its error with the exit code
	// set to 127.
			status_t			Run(const char* input, size_t inputLength,
									BString* _output, BString* _error,
									int* _exitCode, bool errorToOutput = false,
									size_t maxCapture = 0,
									bigtime_t timeout = B_INFINITE_TIMEOUT);

private:
	virtual	void				_ReservedPrivilegedProcess1();
	virtual	void				_ReservedPrivilegedProcess2();
	virtual	void				_ReservedPrivilegedProcess3();
	virtual	void				_ReservedPrivilegedProcess4();

								BPrivilegedProcess(const BPrivilegedProcess&);
			BPrivilegedProcess&	operator=(const BPrivilegedProcess&);

			BString				fHelperPath;
			BStringList			fArgs;
			const char* const*	fEnvironment;
			pid_t				fPid;
			int					fInput;
			int					fOutput;
			int					fError;
			uint32				_reserved[4];
};


#endif	// _PRIVILEGED_PROCESS_H
