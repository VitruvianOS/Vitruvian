/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "HardwareHelperClient.h"

#include <OS.h>
#include <PolicyKit.h>
#include <String.h>

#include "HardwareMessages.h"


using BPrivate::PrivilegedHelper;

static const char* kHelperPath = "/usr/libexec/vos-hardware-helper";


static int32
_HelperThread(void* data)
{
	BMessenger* replyTo = static_cast<BMessenger*>(data);

	BString text;

	// pkexec exits 126/127 when the dialog was dismissed or the helper is
	// missing; any non-zero exit keeps the unprivileged view without an
	// error box.
	PrivilegedHelper helper(kHelperPath);
	int exitCode = -1;
	bool ok = helper.Run(NULL, 0, &text, NULL, &exitCode) == B_OK
		&& exitCode == 0;

	BMessage result(kMsgHelperResult);
	result.AddBool("ok", ok);
	if (ok && text.Length() > 0)
		result.AddString("text", text.String());

	replyTo->SendMessage(&result);
	delete replyTo;
	return 0;
}


status_t
HardwareHelperRunAsync(const BMessenger& replyTo)
{
	if (!replyTo.IsValid())
		return B_BAD_VALUE;

	BMessenger* target = new BMessenger(replyTo);

	thread_id thread = spawn_thread(_HelperThread, "hardware:helper",
		B_NORMAL_PRIORITY, target);
	if (thread < 0) {
		delete target;
		return thread;
	}

	resume_thread(thread);
	return B_OK;
}
