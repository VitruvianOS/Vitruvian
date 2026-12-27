/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include "NvidiaDriver.h"

#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#include <Entry.h>
#include <FindDirectory.h>
#include <Message.h>
#include <OS.h>
#include <Path.h>
#include <PolicyKit.h>
#include <String.h>

#include <GLRendererSelect.h>


extern char** environ;

using BPrivate::PrivilegedHelper;

static const char* kHelper = "/usr/libexec/vos-nvidia-enable";
static const char* kDecide = "/usr/libexec/nvidia-decide.sh";
static const char* kEnabledMarker = "/etc/vos/nvidia.conf";
static const size_t kMaxOutput = 4096;


struct NvidiaJob {
	BMessenger	target;
	bool		enable;
	bool		acceptRealtime;
};


bool
NvidiaDriverEnabled()
{
	return access(kEnabledMarker, F_OK) == 0;
}


bool
NvidiaDriverAvailable()
{
	if (NvidiaDriverEnabled())
		return true;
	if (access(kDecide, X_OK) != 0)
		return false;

	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null",
		O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null",
		O_WRONLY, 0);

	char* argv[] = { (char*)kDecide, (char*)"check", NULL };
	pid_t pid = -1;
	int status = -1;
	if (posix_spawn(&pid, kDecide, &actions, NULL, argv, environ) == 0) {
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
	}
	posix_spawn_file_actions_destroy(&actions);
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}


bool
NvidiaKernelIsRealtime()
{
	FILE* file = fopen("/sys/kernel/realtime", "r");
	if (file != NULL) {
		int value = 0;
		bool realtime = fscanf(file, "%d", &value) == 1 && value == 1;
		fclose(file);
		if (realtime)
			return true;
	}

	struct utsname name;
	return uname(&name) == 0 && strstr(name.release, "-rt") != NULL;
}


static int32
_ApplyThread(void* data)
{
	NvidiaJob* job = (NvidiaJob*)data;

	PrivilegedHelper helper(kHelper);
	if (!job->enable)
		helper.AddArg("--disable");
	else if (job->acceptRealtime)
		helper.AddArg("--accept-rt");

	// stdin reads /dev/null; stdout and stderr share the captured text.
	BString output;
	int exitCode = -1;
	if (helper.Start(PrivilegedHelper::kNullInput
			| PrivilegedHelper::kErrorToOutput) == B_OK) {
		char buffer[512];
		ssize_t bytes;
		while ((bytes = read(helper.OutputFd(), buffer, sizeof(buffer)))
				> 0) {
			output.Append(buffer, bytes);
			if ((size_t)output.Length() > 2 * kMaxOutput)
				output.Remove(0, output.Length() - kMaxOutput);
		}
		helper.Wait(&exitCode);
	}

	bool ok = exitCode == 0;
	// pkexec exits 126 when the prompt is dismissed and 127 when not authorized.
	bool cancelled = exitCode == 126 || exitCode == 127;

	if ((size_t)output.Length() > kMaxOutput)
		output.Remove(0, output.Length() - kMaxOutput);

	BMessage result(kMsgNvidiaDriverResult);
	result.AddBool("ok", ok);
	result.AddBool("cancelled", cancelled);
	result.AddString("text", output.String());
	job->target.SendMessage(&result);

	delete job;
	return B_OK;
}


status_t
NvidiaDriverApplyAsync(bool enable, bool acceptRealtime,
	const BMessenger& replyTo)
{
	if (!replyTo.IsValid())
		return B_BAD_VALUE;

	NvidiaJob* job = new NvidiaJob;
	job->target = replyTo;
	job->enable = enable;
	job->acceptRealtime = acceptRealtime;

	thread_id thread = spawn_thread(_ApplyThread, "hardware:nvidia",
		B_NORMAL_PRIORITY, job);
	if (thread < 0) {
		delete job;
		return thread;
	}

	resume_thread(thread);
	return B_OK;
}


void
NvidiaDriverForgetRendererSelection()
{
	BPath path;
	if (find_directory(B_USER_SETTINGS_DIRECTORY, &path) != B_OK
			|| path.Append(GLRendererSelect::kSelectionPath) != B_OK) {
		return;
	}
	BEntry(path.Path()).Remove();
}
