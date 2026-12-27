/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "UpdateWorker.h"

#include <Message.h>

#include "PackageErrors.h"


UpdateWorker::UpdateWorker(const BMessenger& owner)
	:
	BLooper("update worker"),
	fOwner(owner)
{
}


void
UpdateWorker::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgWorkerRefresh:
		case kMsgWorkerUpgrade:
			_Run(message->what);
			break;

		default:
			BLooper::MessageReceived(message);
			break;
	}
}


void
UpdateWorker::_Progress(int32 percent, const char* text, const char* package,
	void* cookie)
{
	UpdateWorker* worker = (UpdateWorker*)cookie;
	BMessage progress(kMsgWorkerProgress);
	progress.AddInt32("percent", percent);
	progress.AddString("text", text);
	worker->fOwner.SendMessage(&progress);
}


void
UpdateWorker::_Run(uint32 job)
{
	fBackend.SetProgressHook(_Progress, this);
	status_t status = job == kMsgWorkerRefresh ? fBackend.Update()
		: fBackend.Upgrade(true);
	fBackend.SetProgressHook(NULL, NULL);

	BMessage done(kMsgWorkerDone);
	done.AddInt32("job", (int32)job);
	done.AddInt32("status", status);
	if (status != B_OK) {
		BString error = PackageErrorText(fBackend.LastError());
		if (fBackend.LastErrorDetail().Length() > 0)
			error << "\n" << fBackend.LastErrorDetail();
		done.AddString("error", error);
	}
	fOwner.SendMessage(&done);
}
