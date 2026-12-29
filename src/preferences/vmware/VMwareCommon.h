// Copyright 2026, Angelo Scarnà. All rights reserved.
// Distributed under the terms of the MIT License.

// What the preferences window and the Deskbar icon share.
#ifndef VMWARE_COMMON_H
#define VMWARE_COMMON_H


#include <AboutWindow.h>
#include <Catalog.h>
#include <Entry.h>
#include <Message.h>
#include <Messenger.h>

#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>


static const char* const kSignature = "application/x-vnd.vos-VMware";
static const char* const kDeskbarItemName = "VMwareTray";


inline std::string
home_directory()
{
	const char* home = getenv("HOME");
	return home != NULL ? home : "";
}


inline bool
succeeds(const char* command)
{
	int status = system(command);
	return status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}


// The controls of a feature appear only where it is installed.
inline bool
has_clipboard()
{
	return access("/system/servers/vmware_clipboard", X_OK) == 0;
}


inline bool
has_drag_and_drop()
{
	return access("/usr/lib/x86_64-linux-gnu/open-vm-tools/plugins/vmusr/"
		"libdndcpVos.so", F_OK) == 0;
}


// Starts and stops the agents after a change of the settings.
inline void
apply_settings()
{
	succeeds("/bin/sh /system/boot/StartGuestAgents apply");
}


// Mounts the host's shared folders if needed, and shows them in Tracker.
inline bool
open_shared_folders()
{
	apply_settings();

	// The same name as in StartGuestAgents.
	std::string path = home_directory() + "/Shared Folders";
	entry_ref ref;
	if (!succeeds("mountpoint -q \"$HOME/Shared Folders\"")
		|| BEntry(path.c_str()).GetRef(&ref) != B_OK) {
		return false;
	}

	BMessage message(B_REFS_RECEIVED);
	message.AddRef("refs", &ref);
	return BMessenger("application/x-vnd.Be-TRAK").SendMessage(&message)
		== B_OK;
}


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "VMwareAbout"


// Opened from the preferences and from the Deskbar icon.
inline void
show_about()
{
	BAboutWindow* about = new BAboutWindow(
		B_TRANSLATE_SYSTEM_NAME("VMware"), kSignature);

	const char* authors[] = { "Angelo Scarnà", NULL };
	const char* builtWith[] = {
		B_TRANSLATE("The VMware backdoor, for the shared clipboard"),
		B_TRANSLATE("open-vm-tools: vmtoolsd, for drag and drop and time"),
		B_TRANSLATE("vmhgfs-fuse, for the shared folders"),
		B_TRANSLATE("The VitruvianOS and Haiku interface kit"),
		NULL
	};

	about->AddDescription(B_TRANSLATE(
		"Integration of VitruvianOS as a VMware guest."));
	about->AddCopyright(2026, "Angelo Scarnà");
	about->AddAuthors(authors);
	about->AddText(B_TRANSLATE("Built with:"), builtWith);
	about->Show();
}


#endif	// VMWARE_COMMON_H
