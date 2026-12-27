// Copyright 2026, Angelo Scarnà. All rights reserved.
// Distributed under the terms of the MIT License.

// Keeps the system clipboard and the VMware host clipboard in step. Text only.
// open-vm-tools does this through X11, which V\OS does not have.

#include <Application.h>
#include <Clipboard.h>
#include <Message.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#if defined(__x86_64__) || defined(__i386__)
#	include <cpuid.h>
#endif

#include "VMwareClipboard.h"


static const bigtime_t kPollInterval = 250000;

// Set VMWARE_CLIPBOARD_DEBUG to trace the traffic on stderr.
static const bool sDebug = getenv("VMWARE_CLIPBOARD_DEBUG") != NULL;

#define TRACE(...) \
	do { \
		if (sDebug) \
			fprintf(stderr, "vmware_clipboard: " __VA_ARGS__); \
	} while (0)


// Must hold before any backdoor access: elsewhere the port read faults.
static bool
running_under_vmware()
{
#if defined(__x86_64__) || defined(__i386__)
	unsigned int eax, ebx, ecx, edx;
	if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx) || (ecx & (1U << 31)) == 0)
		return false;

	__cpuid(0x40000000, eax, ebx, ecx, edx);
	// "VMwareVMware"
	return ebx == 0x61774d56 && ecx == 0x4d566572 && edx == 0x65726177;
#else
	return false;
#endif
}


static uint32_t
backdoor_call(uint16_t command, uint32_t argument, void*)
{
#if defined(__x86_64__) || defined(__i386__)
	uint32_t eax, ebx, ecx, edx;
	asm volatile("inl %%dx, %%eax"
		: "=a" (eax), "=b" (ebx), "=c" (ecx), "=d" (edx)
		: "a" (0x564d5868), "b" (argument), "c" ((uint32_t)command),
			"d" (0x5658)
		: "esi", "edi", "memory");
	return eax;
#else
	return 0;
#endif
}


class ClipboardAgent : public BApplication {
public:
								ClipboardAgent();

	virtual	void				ReadyToRun();
	virtual	void				Pulse();
	virtual	void				MessageReceived(BMessage* message);

private:
			void				_SendToHost();
			void				_CheckPointer();

			// Last text on both sides, so it is not echoed back.
			std::string			fLastText;
			bool				fPointerInGuest;
};


ClipboardAgent::ClipboardAgent()
	:
	BApplication("application/x-vnd.vos-vmware_clipboard"),
	fPointerInGuest(true)
{
}


void
ClipboardAgent::ReadyToRun()
{
	status_t status = be_clipboard->StartWatching(be_app_messenger);
	TRACE("watching the clipboard: %s\n", strerror(status));
	SetPulseRate(kPollInterval);
}


void
ClipboardAgent::Pulse()
{
	_CheckPointer();

	std::string text;
	if (!VMware::ReadHostClipboard(backdoor_call, NULL, text)
		|| text == fLastText || !be_clipboard->Lock()) {
		return;
	}

	TRACE("%zu bytes from the host\n", text.size());
	fLastText = text;
	be_clipboard->Clear();
	BMessage* data = be_clipboard->Data();
	if (data != NULL) {
		data->AddData("text/plain", B_MIME_TYPE, text.data(), text.size());
		be_clipboard->Commit();
	}
	be_clipboard->Unlock();
}


void
ClipboardAgent::MessageReceived(BMessage* message)
{
	if (message->what == B_CLIPBOARD_CHANGED)
		_SendToHost();
	else
		BApplication::MessageReceived(message);
}


void
ClipboardAgent::_SendToHost()
{
	if (!be_clipboard->Lock())
		return;

	std::string text;
	const void* buffer;
	ssize_t length;
	BMessage* data = be_clipboard->Data();
	if (data != NULL && data->FindData("text/plain", B_MIME_TYPE, &buffer,
			&length) == B_OK && length > 0) {
		text.assign((const char*)buffer, length);
	}
	be_clipboard->Unlock();

	if (text.empty() || text == fLastText)
		return;

	if (VMware::WriteHostClipboard(backdoor_call, NULL, text)) {
		TRACE("%zu bytes to the host\n", text.size());
		fLastText = text;
	}
}


// The host may only pick the text up as the pointer leaves the guest, so
// hand it over again then.
void
ClipboardAgent::_CheckPointer()
{
	bool inGuest = VMware::IsPointerInGuest(backdoor_call, NULL);
	if (inGuest == fPointerInGuest)
		return;

	fPointerInGuest = inGuest;
	TRACE("pointer %s the guest\n", inGuest ? "entered" : "left");
	if (!inGuest && !fLastText.empty()
		&& VMware::WriteHostClipboard(backdoor_call, NULL, fLastText)) {
		TRACE("%zu bytes to the host again\n", fLastText.size());
	}
}


int
main()
{
	if (!running_under_vmware())
		return 0;

	ClipboardAgent app;
	app.Run();
	return 0;
}
