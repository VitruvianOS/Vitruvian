/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "ShareWorker.h"

#include <Messenger.h>
#include <String.h>

#include <errno.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <vector>

#include "NetworkSharesWindow.h"


extern char** environ;


static const char* kHelper = "/usr/libexec/vos-network-shares-helper";


class HelperJob {
public:
					HelperJob(const BString& command, const BString& args,
						const BString& stdinData, const BMessenger& reply)
			:
			fCommand(command),
			fArgs(args),
			fStdinData(stdinData),
			fReply(reply)
	{
	}

	BString		fCommand;
	BString		fArgs;
	BString		fStdinData;
	BMessenger	fReply;
};


static status_t
_HelperThread(void* data)
{
	HelperJob* job = (HelperJob*)data;

	std::vector<BString*> tokens;
	tokens.push_back(new BString("pkexec"));
	tokens.push_back(new BString(kHelper));
	tokens.push_back(new BString(job->fCommand));

	// One argument per unit-separated field, empty ones included.
	const char* p = job->fArgs.String();
	while (true) {
		const char* end = strchr(p, '\x1f');
		int32 length = end != NULL ? (int32)(end - p) : (int32)strlen(p);
		tokens.push_back(new BString(p, length));
		if (end == NULL)
			break;
		p = end + 1;
	}

	std::vector<char*> cargv;
	for (size_t i = 0; i < tokens.size(); i++)
		cargv.push_back(const_cast<char*>(tokens[i]->String()));
	cargv.push_back(NULL);

	// The helper always reads stdin: the password, or EOF when there is none.
	int stdinPipe[2] = { -1, -1 };
	if (pipe2(stdinPipe, O_CLOEXEC) != 0)
		stdinPipe[0] = stdinPipe[1] = -1;

	// stderr carries the helper's reason when it fails.
	int errPipe[2] = { -1, -1 };
	if (pipe2(errPipe, O_CLOEXEC) != 0)
		errPipe[0] = errPipe[1] = -1;

	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	if (stdinPipe[0] >= 0)
		posix_spawn_file_actions_adddup2(&actions, stdinPipe[0], 0);
	if (errPipe[1] >= 0)
		posix_spawn_file_actions_adddup2(&actions, errPipe[1], 2);

	pid_t pid = -1;
	int err = posix_spawnp(&pid, "pkexec", &actions, NULL, &cargv[0], environ);
	posix_spawn_file_actions_destroy(&actions);

	if (stdinPipe[0] >= 0)
		close(stdinPipe[0]);
	if (errPipe[1] >= 0)
		close(errPipe[1]);

	if (err == 0 && stdinPipe[1] >= 0) {
		const char* data = job->fStdinData.String();
		size_t len = job->fStdinData.Length();
		while (len > 0) {
			ssize_t wrote = write(stdinPipe[1], data, len);
			if (wrote < 0 && errno == EINTR)
				continue;
			if (wrote <= 0)
				break;
			data += wrote;
			len -= (size_t)wrote;
		}
	}
	if (stdinPipe[1] >= 0)
		close(stdinPipe[1]);

	BString errorText;
	if (errPipe[0] >= 0) {
		char buffer[512];
		ssize_t got;
		while ((got = read(errPipe[0], buffer, sizeof(buffer))) != 0) {
			if (got < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			errorText.Append(buffer, got);
		}
		close(errPipe[0]);
	}

	int helperStatus = B_OK;
	if (err == 0) {
		int status = 0;
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
			;
		if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
			helperStatus = B_ERROR;
	} else {
		fprintf(stderr, "Network shares: pkexec failed: %s\n", strerror(err));
		helperStatus = -err;
	}

	BMessage done(kMsgHelperDone);
	done.AddInt32("status", helperStatus);
	done.AddString("command", job->fCommand);
	// Keep the helper's last "vos-network-shares-helper: reason" line.
	int32 tag = errorText.FindLast("vos-network-shares-helper: ");
	if (tag >= 0) {
		BString reason;
		errorText.CopyInto(reason, tag + 27, errorText.Length());
		reason.Trim();
		done.AddString("error", reason);
	} else if (helperStatus != B_OK) {
		// pkexec's own complaint, e.g. no agent or not authorized.
		errorText.Trim();
		int32 lastLine = errorText.FindLast('\n');
		if (lastLine >= 0)
			errorText.Remove(0, lastLine + 1);
		if (errorText.Length() > 0)
			done.AddString("error", errorText);
	}
	job->fReply.SendMessage(&done);

	for (size_t i = 0; i < tokens.size(); i++)
		delete tokens[i];
	delete job;
	return B_OK;
}


/*static*/ bool
ShareWorker::Post(const char* command, const BString& args,
	const BMessenger& reply, const BString& stdinData)
{
	HelperJob* job = new HelperJob(command, args, stdinData, reply);
	thread_id thread = spawn_thread(_HelperThread, "network shares helper",
		B_NORMAL_PRIORITY, job);
	if (thread < B_OK) {
		delete job;
		return false;
	}
	return resume_thread(thread) == B_OK;
}
