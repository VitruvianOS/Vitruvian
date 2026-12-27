/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "ShareWorker.h"

#include <Messenger.h>
#include <PolicyKit.h>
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


using BPrivate::PrivilegedHelper;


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

	PrivilegedHelper helper(kHelper);
	helper.AddArg(job->fCommand.String());

	// One argument per unit-separated field, empty ones included.
	const char* p = job->fArgs.String();
	while (true) {
		const char* end = strchr(p, '\x1f');
		int32 length = end != NULL ? (int32)(end - p) : (int32)strlen(p);
		helper.AddArg(BString(p, length).String());
		if (end == NULL)
			break;
		p = end + 1;
	}

	// The helper always reads stdin: the password, or EOF when there is none.
	// stderr carries the helper's reason when it fails.
	BString errorText;
	int exitCode = -1;
	status_t helperStatus = helper.Run(job->fStdinData.String(),
		job->fStdinData.Length(), NULL, &errorText, &exitCode);
	if (helperStatus == B_OK) {
		if (exitCode != 0)
			helperStatus = B_ERROR;
	} else {
		fprintf(stderr, "Network shares: pkexec failed: %s\n",
			strerror(-helperStatus));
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
