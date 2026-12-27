/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include <PolicyKit.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <systemd/sd-bus.h>

#include <Message.h>
#include <MessagePrivate.h>


namespace BPrivate {


static const bigtime_t kCheckTimeout = 120 * 1000000LL;
static const uint32 kAllowUserInteraction = 1;


// Start time of pid in clock ticks, field 22 of /proc/<pid>/stat.
static bool
process_start_time(pid_t pid, uint64* _start)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	char buffer[1024];
	ssize_t length = read(fd, buffer, sizeof(buffer) - 1);
	close(fd);
	if (length <= 0)
		return false;
	buffer[length] = '\0';

	// comm may hold spaces and parentheses: count from the last ')'.
	char* field = strrchr(buffer, ')');
	if (field == NULL)
		return false;
	field++;
	for (int i = 3; i <= 22; i++) {
		while (*field == ' ')
			field++;
		if (i == 22)
			break;
		while (*field != '\0' && *field != ' ')
			field++;
	}
	unsigned long long start;
	if (sscanf(field, "%llu", &start) != 1)
		return false;
	*_start = start;
	return true;
}


PolicySubject::PolicySubject()
	:
	fTeam(-1),
	fUid((uid_t)-1),
	fStartTime(0)
{
}


/*static*/ status_t
PolicySubject::FromMessage(const BMessage* message, PolicySubject* subject)
{
	if (message == NULL || subject == NULL)
		return B_BAD_VALUE;

	BMessage* mutableMessage = const_cast<BMessage*>(message);
	pid_t team = BMessage::Private(mutableMessage).SenderTeam();
	uid_t uid = message->SenderUid();
	uint64 start;
	if (uid == (uid_t)-1 || team <= 0 || !process_start_time(team, &start))
		return B_ENTRY_NOT_FOUND;

	subject->fTeam = team;
	subject->fUid = uid;
	subject->fStartTime = start;
	return B_OK;
}


/*static*/ status_t
PolicyAuthority::Check(const PolicySubject& subject, const char* actionId,
	bool allowInteraction)
{
	if (actionId == NULL || subject.Team() <= 0)
		return B_BAD_VALUE;

	sd_bus* bus = NULL;
	int result = sd_bus_open_system(&bus);
	if (result < 0)
		return result == -ENOMEM ? B_NO_MEMORY : B_ERROR;

	sd_bus_message* call = NULL;
	sd_bus_message* reply = NULL;
	sd_bus_error error = SD_BUS_ERROR_NULL;
	status_t status = B_ERROR;
	int authorized = 0;

	result = sd_bus_message_new_method_call(bus, &call,
		"org.freedesktop.PolicyKit1", "/org/freedesktop/PolicyKit1/Authority",
		"org.freedesktop.PolicyKit1.Authority", "CheckAuthorization");
	if (result < 0)
		goto out;

	// Subject: ("unix-process", {pid, start-time, uid}).
	result = sd_bus_message_open_container(call, 'r', "sa{sv}");
	if (result >= 0)
		result = sd_bus_message_append(call, "s", "unix-process");
	if (result >= 0)
		result = sd_bus_message_open_container(call, 'a', "{sv}");
	if (result >= 0) {
		result = sd_bus_message_append(call, "{sv}", "pid", "u",
			(uint32_t)subject.Team());
	}
	if (result >= 0) {
		result = sd_bus_message_append(call, "{sv}", "start-time", "t",
			(uint64_t)subject.StartTime());
	}
	if (result >= 0) {
		result = sd_bus_message_append(call, "{sv}", "uid", "i",
			(int32_t)subject.Uid());
	}
	if (result >= 0)
		result = sd_bus_message_close_container(call);
	if (result >= 0)
		result = sd_bus_message_close_container(call);
	if (result < 0)
		goto out;

	// Action, no details, flags, no cancellation id.
	result = sd_bus_message_append(call, "s", actionId);
	if (result >= 0)
		result = sd_bus_message_append(call, "a{ss}", 0);
	if (result >= 0) {
		result = sd_bus_message_append(call, "us",
			allowInteraction ? kAllowUserInteraction : 0U, "");
	}
	if (result < 0)
		goto out;

	result = sd_bus_call(bus, call, kCheckTimeout, &error, &reply);
	if (result < 0)
		goto out;

	// Result: (is_authorized, is_challenge, details).
	result = sd_bus_message_enter_container(reply, 'r', "bba{ss}");
	if (result >= 0)
		result = sd_bus_message_read(reply, "b", &authorized);
	if (result < 0)
		goto out;
	status = authorized != 0 ? B_OK : B_NOT_ALLOWED;

out:
	if (status == B_ERROR && result == -ENOMEM)
		status = B_NO_MEMORY;
	sd_bus_error_free(&error);
	sd_bus_message_unref(call);
	sd_bus_message_unref(reply);
	sd_bus_unref(bus);
	return status;
}


//	#pragma mark - PrivilegedHelper


static const char* kPkexecPath = "/usr/bin/pkexec";


static void
close_fd(int& fd)
{
	if (fd >= 0) {
		close(fd);
		fd = -1;
	}
}


PrivilegedHelper::PrivilegedHelper(const char* helperPath)
	:
	fHelperPath(helperPath),
	fEnvironment(NULL),
	fPid(-1),
	fInput(-1),
	fOutput(-1),
	fError(-1)
{
}


PrivilegedHelper::~PrivilegedHelper()
{
	close_fd(fInput);
	close_fd(fOutput);
	close_fd(fError);
	if (fPid > 0) {
		kill(fPid, SIGKILL);
		while (waitpid(fPid, NULL, 0) < 0 && errno == EINTR)
			;
	}
}


status_t
PrivilegedHelper::AddArg(const char* argument)
{
	return fArgs.Add(argument != NULL ? argument : "") ? B_OK : B_NO_MEMORY;
}


void
PrivilegedHelper::SetEnvironment(const char* const* environment)
{
	fEnvironment = environment;
}


status_t
PrivilegedHelper::Start(uint32 flags)
{
	if (fPid > 0)
		return B_NOT_ALLOWED;

	int inPipe[2] = { -1, -1 };
	int outPipe[2] = { -1, -1 };
	int errPipe[2] = { -1, -1 };
	status_t status = B_OK;

	bool wantOutput = (flags & (kOutput | kErrorToOutput)) != 0;
	if ((flags & kInput) != 0 && pipe2(inPipe, O_CLOEXEC) != 0)
		status = B_ERROR;
	if (status == B_OK && wantOutput && pipe2(outPipe, O_CLOEXEC) != 0)
		status = B_ERROR;
	if (status == B_OK && (flags & kError) != 0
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
		else if ((flags & kNullInput) != 0) {
			posix_spawn_file_actions_addopen(&actions, STDIN_FILENO,
				"/dev/null", O_RDONLY, 0);
		}
		if (outPipe[1] >= 0) {
			posix_spawn_file_actions_adddup2(&actions, outPipe[1], 1);
			if ((flags & kErrorToOutput) != 0)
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


void
PrivilegedHelper::CloseInput()
{
	close_fd(fInput);
}


void
PrivilegedHelper::Signal(int signal)
{
	if (fPid > 0)
		kill(fPid, signal);
}


status_t
PrivilegedHelper::Wait(int* _exitCode, int* _signal, bigtime_t killAfter)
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
		while (true) {
			pid_t result = waitpid(fPid, &status, WNOHANG);
			if (result == fPid)
				break;
			if (result < 0 && errno != EINTR)
				break;
			if (deadline > 0 && system_time() >= deadline) {
				kill(fPid, SIGKILL);
				deadline = 0;
				continue;
			}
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
PrivilegedHelper::Run(const char* input, size_t inputLength, BString* _output,
	BString* _error, int* _exitCode, bool errorToOutput, size_t maxCapture,
	bigtime_t timeout)
{
	uint32 flags = 0;
	if (input != NULL)
		flags |= kInput;
	if (_output != NULL)
		flags |= kOutput;
	if (_error != NULL && !errorToOutput)
		flags |= kError;
	if (errorToOutput)
		flags |= kErrorToOutput;

	if (_exitCode != NULL)
		*_exitCode = 127;
	status_t status = Start(flags);
	if (status != B_OK)
		return status;

	if (_output != NULL)
		_output->SetTo("");
	if (_error != NULL)
		_error->SetTo("");

	if (fInput >= 0) {
		while (inputLength > 0) {
			ssize_t written = write(fInput, input, inputLength);
			if (written < 0 && errno == EINTR)
				continue;
			if (written <= 0)
				break;
			input += written;
			inputLength -= written;
		}
		close_fd(fInput);
	}

	bigtime_t deadline = timeout == B_INFINITE_TIMEOUT
		? B_INFINITE_TIMEOUT : system_time() + timeout;
	bool timedOut = false;
	char buffer[4096];

	while (fOutput >= 0 || fError >= 0) {
		int waitMs = -1;
		if (deadline != B_INFINITE_TIMEOUT) {
			bigtime_t left = deadline - system_time();
			if (left <= 0) {
				timedOut = true;
				break;
			}
			waitMs = left / 1000 > 200 ? 200 : (int)(left / 1000) + 1;
		}

		struct pollfd fds[2];
		int count = 0;
		int outIndex = -1;
		int errIndex = -1;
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

	if (timedOut && fPid > 0)
		kill(fPid, SIGKILL);

	int exitCode = -1;
	Wait(&exitCode);
	if (_exitCode != NULL)
		*_exitCode = exitCode;
	return timedOut ? B_TIMED_OUT : B_OK;
}


}	// namespace BPrivate
