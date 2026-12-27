/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "SystemUpdates.h"

#include <Alert.h>
#include <Application.h>
#include <Catalog.h>
#include <Invoker.h>
#include <Message.h>
#include <Roster.h>
#include <String.h>

#include <package/PackageInfo.h>

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "SystemUpdates"


UpdateChecker::UpdateChecker(const BMessenger& target)
	:
	BLooper("update checker"),
	fTarget(target),
	fRoster(NULL)
{
}


UpdateChecker::~UpdateChecker()
{
	delete fRoster;
}


status_t
UpdateChecker::Start()
{
	Run();
	fRoster = new VPackageRoster();
	return fRoster->GetUpgradable(BMessenger(this));
}


void
UpdateChecker::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kVMsgPackageListReply:
		{
			BMessage reply(kMsgUpdatesChecked);
			reply.AddInt32("status", B_OK);

			int32 count = 0;
			void* pointer = NULL;
			for (int32 i = 0; message->FindPointer("package", i, &pointer)
					== B_OK; i++) {
				VPackageInfoRef ref((VPackageInfo*)pointer, true);
				reply.AddString("name", ref->Name());
				reply.AddString("installed",
					ref->InstalledVersion().String());
				reply.AddString("candidate",
					ref->CandidateVersion().String());
				count++;
			}
			reply.AddInt32("count", count);
			fTarget.SendMessage(&reply);
			Quit();
			break;
		}

		case kVMsgQueryError:
		{
			BMessage reply(kMsgUpdatesChecked);
			int32 error = V_PACKAGE_ERROR_UNKNOWN;
			message->FindInt32("error", &error);
			reply.AddInt32("status", error);
			reply.AddInt32("count", 0);
			BString detail;
			if (message->FindString("detail", &detail) == B_OK)
				reply.AddString("detail", detail);
			fTarget.SendMessage(&reply);
			Quit();
			break;
		}

		default:
			BLooper::MessageReceived(message);
			break;
	}
}


void
StartSystemUpdateCheck()
{
	UpdateChecker* checker = new UpdateChecker(BMessenger(be_app));
	if (checker->Start() != B_OK) {
		checker->Lock();
		checker->Quit();
	}
}


bool
HandleSystemUpdateMessage(BMessage* message)
{
	switch (message->what) {
		case kMsgUpdatesChecked:
		{
			int32 status = B_OK;
			int32 count = 0;
			message->FindInt32("status", &status);
			message->FindInt32("count", &count);
			if (status != B_OK || count <= 0)
				return true;

			BString text;
			if (count == 1)
				text = B_TRANSLATE("1 system update is available. Update now?");
			else {
				text = B_TRANSLATE("%count% system updates are available. "
					"Update now?");
				BString number;
				number << count;
				text.ReplaceAll("%count%", number.String());
			}

			BAlert* alert = new BAlert(B_TRANSLATE("System updates"),
				text.String(), B_TRANSLATE("Later"), B_TRANSLATE("Update"),
				NULL, B_WIDTH_AS_USUAL, B_INFO_ALERT);
			alert->SetShortcut(0, B_ESCAPE);
			alert->Go(new BInvoker(new BMessage(kMsgUpdatePromptDone),
				BMessenger(be_app)));
			return true;
		}

		case kMsgUpdatePromptDone:
		{
			int32 which = 0;
			if (message->FindInt32("which", &which) == B_OK && which == 1)
				be_roster->Launch(kSystemUpdaterSignature);
			return true;
		}
	}
	return false;
}
