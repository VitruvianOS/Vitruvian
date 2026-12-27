/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include <PrivilegedProcess.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>


static const char* kPkexecPath = "/usr/bin/pkexec";


static void
close_fd(int& fd)
{
	if (fd >= 0) {
		close(fd);
		fd = -1;
	}
}


// write() that never raises SIGPIPE in the caller: the signal is blocked
// for the call and a pending one that we caused is consumed.
static ssize_t
write_no_sigpipe(int fd, const void* data, size_t length)
{
	sigset_t pipeSet;
	sigemptyset(&pipeSet);
	sigaddset(&pipeSet, SIGPIPE);

	sigset_t pending;
	sigemptyset(&pending);
	sigpending(&pending);
	bool wasPending = sigismember(&pending, SIGPIPE) == 1;

	sigset_t oldSet;
	pthread_sigmask(SIG_BLOCK, &pipeSet, &oldSet);
	ssize_t written = write(fd, data, length);
	int savedErrno = errno;
	if (written < 0 && savedErrno == EPIPE && !wasPending) {
		struct timespec none = { 0, 0 };
		while (sigtimedwait(&pipeSet, NULL, &none) < 0 && errno == EINTR)
			;
	}
	pthread_sigmask(SIG_SETMASK, &oldSet, NULL);
	errno = savedErrno;
	return written;
}


BPrivilegedProcess::BPrivilegedProcess(const char* helperPath)
	:
	fHelperPath(helperPath),
	fEnvironment(NULL),
	fPid(-1),
	fInput(-1),
	fOutput(-1),
	fError(-1)
{
	memset(_reserved, 0, sizeof(_reserved));
}


BPrivilegedProcess::~BPrivilegedProcess()
{
	close_fd(fInput);
	close_fd(fOutput);
	close_fd(fError);
	if (fPid > 0) {
		// A helper running as root may ignore the kill; never block here.
		kill(fPid, SIGKILL);
		pid_t result;
		while ((result = waitpid(fPid, NULL, WNOHANG)) < 0 && errno == EINTR)
			;
	}
}


status_t
BPrivilegedProcess::AddArg(const char* argument)
{
	return fArgs.Add(argument != NULL ? argument : "") ? B_OK : B_NO_MEMORY;
}


void
BPrivilegedProcess::SetEnvironment(const char* const* environment)
{
	fEnvironment = environment;
}


status_t
BPrivilegedProcess::Start(uint32 flags)
{
	if (fPid > 0)
		return B_NOT_ALLOWED;

	int inPipe[2] = { -1, -1 };
	int outPipe[2] = { -1, -1 };
	int errPipe[2] = { -1, -1 };
	status_t status = B_OK;

	bool wantOutput = (flags & (B_PIPE_OUTPUT | B_ERROR_TO_OUTPUT)) != 0;
	if ((flags & B_PIPE_INPUT) != 0 && pipe2(inPipe, O_CLOEXEC) != 0)
		status = B_ERROR;
	if (status == B_OK && wantOutput && pipe2(outPipe, O_CLOEXEC) != 0)
		status = B_ERROR;
	if (status == B_OK && (flags & B_PIPE_ERROR) != 0
			&& pipe2(errPipe, O_CLOEXEC) != 0) {
		status = B_ERROR;
	}

	// pkexec re-execs the helper as argv[1]; posix_spawn, not fork(), so no
	// fork handlers run in a multithreaded caller.
	int32 count = fArgs.CountStrings();
	char** argv = (char**)calloc(count + 3, sizeof(char*));
	if (argv == NULL && status == B_OK)
		status = B_NO_MEMORY;

	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	if (status == B_OK) {
		argv[0] = (char*)"pkexec";
		argv[1] = (char*)fHelperPath.String();
		for (int32 i = 0; i < count; i++)
			argv[i + 2] = (char*)fArgs.StringAt(i).String();

		if (inPipe[0] >= 0)
			posix_spawn_file_actions_adddup2(&actions, inPipe[0], 0);
		else if ((flags & B_NULL_INPUT) != 0) {
			posix_spawn_file_actions_addopen(&actions, STDIN_FILENO,
				"/dev/null", O_RDONLY, 0);
		}
		if (outPipe[1] >= 0) {
			posix_spawn_file_actions_adddup2(&actions, outPipe[1], 1);
			if ((flags & B_ERROR_TO_OUTPUT) != 0)
				posix_spawn_file_actions_adddup2(&actions, outPipe[1], 2);
		}
		if (errPipe[1] >= 0)
			posix_spawn_file_actions_adddup2(&actions, errPipe[1], 2);

		char* const* environment = fEnvironment != NULL
			? (char* const*)fEnvironment : environ;
		pid_t pid = -1;
		int error = posix_spawn(&pid, kPkexecPath, &actions, NULL, argv,
			environment);
		if (error == ENOENT) {
			error = posix_spawnp(&pid, "pkexec", &actions, NULL, argv,
				environment);
		}
		if (error != 0)
			status = error > 0 ? -error : B_ERROR;
		else
			fPid = pid;
	}
	posix_spawn_file_actions_destroy(&actions);
	free(argv);

	close_fd(inPipe[0]);
	close_fd(outPipe[1]);
	close_fd(errPipe[1]);

	if (status != B_OK) {
		close_fd(inPipe[1]);
		close_fd(outPipe[0]);
		close_fd(errPipe[0]);
		return status;
	}

	fInput = inPipe[1];
	fOutput = outPipe[0];
	fError = errPipe[0];
	return B_OK;
}


status_t
BPrivilegedProcess::InitCheck() const
{
	return fHelperPath.Length() > 0 ? B_OK : B_BAD_VALUE;
}


pid_t
BPrivilegedProcess::ProcessID() const
{
	return fPid;
}


int
BPrivilegedProcess::InputFD() const
{
	return fInput;
}


int
BPrivilegedProcess::OutputFD() const
{
	return fOutput;
}


int
BPrivilegedProcess::ErrorFD() const
{
	return fError;
}


void
BPrivilegedProcess::CloseInput()
{
	close_fd(fInput);
}


void
BPrivilegedProcess::Signal(int signal)
{
	if (fPid > 0)
		kill(fPid, signal);
	// The helper may run as root, in which case the call is refused.
}


status_t
BPrivilegedProcess::Wait(int* _exitCode, int* _signal, bigtime_t killAfter)
{
	if (fPid <= 0)
		return B_BAD_VALUE;

	close_fd(fInput);
	close_fd(fOutput);
	close_fd(fError);

	int status = 0;
	if (killAfter == B_INFINITE_TIMEOUT) {
		while (waitpid(fPid, &status, 0) < 0 && errno == EINTR)
			;
	} else {
		bigtime_t deadline = system_time() + killAfter;
		bool killed = false;
		while (true) {
			pid_t result = waitpid(fPid, &status, WNOHANG);
			if (result == fPid)
				break;
			if (result < 0 && errno != EINTR)
				break;
			if (!killed && system_time() >= deadline) {
				// Allow a second for the kill to take effect. A helper
				// running as root cannot be killed by us: give up and
				// leave it to be reaped later, the pid is kept.
				killed = true;
				if (kill(fPid, SIGKILL) != 0)
					return B_TIMED_OUT;
				deadline = system_time() + 1000000;
			} else if (killed && system_time() >= deadline)
				return B_TIMED_OUT;
			snooze(10000);
		}
	}
	fPid = -1;

	if (_exitCode != NULL)
		*_exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	if (_signal != NULL)
		*_signal = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
	return B_OK;
}


static void
append_capped(BString* text, const char* data, ssize_t length,
	size_t maxCapture)
{
	if (text == NULL)
		return;
	text->Append(data, length);
	if (maxCapture > 0 && text->Length() > (int32)maxCapture)
		text->Remove(0, text->Length() - maxCapture);
}


status_t
BPrivilegedProcess::Run(const char* input, size_t inputLength, BString* _output,
	BString* _error, int* _exitCode, bool errorToOutput, size_t maxCapture,
	bigtime_t timeout)
{
	uint32 flags = 0;
	if (input != NULL)
		flags |= B_PIPE_INPUT;
	if (_output != NULL)
		flags |= B_PIPE_OUTPUT;
	if (_error != NULL && !errorToOutput)
		flags |= B_PIPE_ERROR;
	if (errorToOutput)
		flags |= B_ERROR_TO_OUTPUT;

	if (_exitCode != NULL)
		*_exitCode = 127;
	status_t status = Start(flags);
	if (status != B_OK)
		return status;

	if (_output != NULL)
		_output->SetTo("");
	if (_error != NULL)
		_error->SetTo("");

	bigtime_t deadline = timeout == B_INFINITE_TIMEOUT
		? B_INFINITE_TIMEOUT : system_time() + timeout;
	bool timedOut = false;
	char buffer[4096];

	if (fInput >= 0) {
		if (inputLength == 0)
			close_fd(fInput);
		else
			fcntl(fInput, F_SETFL, fcntl(fInput, F_GETFL) | O_NONBLOCK);
	}

	while (fOutput >= 0 || fError >= 0 || fInput >= 0) {
		int waitMs = -1;
		if (deadline != B_INFINITE_TIMEOUT) {
			bigtime_t left = deadline - system_time();
			if (left <= 0) {
				timedOut = true;
				break;
			}
			waitMs = left / 1000 > 200 ? 200 : (int)(left / 1000) + 1;
		}

		struct pollfd fds[3];
		int count = 0;
		int inIndex = -1;
		int outIndex = -1;
		int errIndex = -1;
		if (fInput >= 0) {
			inIndex = count;
			fds[count].fd = fInput;
			fds[count].events = POLLOUT;
			fds[count++].revents = 0;
		}
		if (fOutput >= 0) {
			outIndex = count;
			fds[count].fd = fOutput;
			fds[count].events = POLLIN;
			fds[count++].revents = 0;
		}
		if (fError >= 0) {
			errIndex = count;
			fds[count].fd = fError;
			fds[count].events = POLLIN;
			fds[count++].revents = 0;
		}
		if (poll(fds, count, waitMs) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}

		for (int i = 0; i < count; i++) {
			if (i == inIndex) {
				if ((fds[i].revents & (POLLOUT | POLLHUP | POLLERR)) == 0)
					continue;
				ssize_t written = write_no_sigpipe(fInput, input,
					inputLength);
				if (written > 0) {
					input += written;
					inputLength -= written;
				}
				// EPIPE or any hard error: the helper stopped reading.
				if (inputLength == 0 || (written < 0 && errno != EINTR
						&& errno != EAGAIN)) {
					close_fd(fInput);
				}
				continue;
			}
			if ((fds[i].revents & (POLLIN | POLLHUP | POLLERR)) == 0)
				continue;
			int& fd = i == errIndex ? fError : fOutput;
			ssize_t length = read(fd, buffer, sizeof(buffer));
			if (length > 0) {
				append_capped(i == outIndex ? _output : _error, buffer,
					length, maxCapture);
			} else if (length == 0 || (errno != EINTR && errno != EAGAIN))
				close_fd(fd);
		}
	}

	// Our pipe ends go in every case; a helper that ignores the kill is
	// left to be reaped later.
	if (timedOut && fPid > 0) {
		close_fd(fInput);
		close_fd(fOutput);
		close_fd(fError);
	}

	bigtime_t left = B_INFINITE_TIMEOUT;
	if (timedOut)
		left = 0;
	else if (deadline != B_INFINITE_TIMEOUT) {
		left = deadline - system_time();
		if (left < 0)
			left = 0;
	}

	int exitCode = -1;
	if (Wait(&exitCode, NULL, left) == B_TIMED_OUT)
		timedOut = true;
	if (_exitCode != NULL)
		*_exitCode = exitCode;
	return timedOut ? B_TIMED_OUT : B_OK;
}


void BPrivilegedProcess::_ReservedPrivilegedProcess1() {}
void BPrivilegedProcess::_ReservedPrivilegedProcess2() {}
void BPrivilegedProcess::_ReservedPrivilegedProcess3() {}
void BPrivilegedProcess::_ReservedPrivilegedProcess4() {}
