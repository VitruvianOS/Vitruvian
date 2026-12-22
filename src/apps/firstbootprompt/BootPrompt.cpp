/*
 * Copyright 2010, Stephan Aßmus <superstippi@gmx.de>
 * Copyright 2020, Panagiotis "Ivory" Vasilopoulos <git@n0toose.net>
 * Copyright 2026, Dario Casalinuovo <b.vitruvio@gmail.com>.
 * All rights reserved. Distributed under the terms of the MIT License.
 */


#include "BootPrompt.h"

#include <stdlib.h>
#include <string.h>
#include <syslog.h>

#include <Alert.h>
#include <Entry.h>
#include <String.h>

#ifndef __VOS__
#include <LaunchRoster.h>
#else
#include <kernel/util/KMessage.h>
#include <LaunchDaemonDefs.h>
#endif
#include <Roster.h>
#include <RosterPrivate.h>


static int sExitValue;


int
main(int, char **)
{
	BootPromptApp app;
	app.Run();
	return sExitValue;
}


// #pragma mark -


const char* kAppSignature = "application/x-vnd.vos-FirstBootPrompt";
const char* kDeskbarSignature = "application/x-vnd.Be-TSKB";


BootPromptApp::BootPromptApp()
	:
	BApplication(kAppSignature)
{
}


void
BootPromptApp::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case MSG_BOOT_DESKTOP:
		{
#ifdef __VOS__
			port_id janusPort = find_port(B_LAUNCH_DAEMON_PORT_NAME);
			if (janusPort >= 0) {
				BPrivate::KMessage msg(BPrivate::B_JANUS_LOGIN_OK);
				msg.AddString("user", "vos-live");
				msg.AddString("mode", "live");
				BPrivate::KMessage reply;
				msg.SendTo(janusPort, -1, &reply,
					2000000LL, 5000000LL, getpid());
			}
#else
			BLaunchRoster().Target("desktop");
#endif
			sExitValue = 1;
			PostMessage(B_QUIT_REQUESTED);
			break;
		}
		case MSG_RUN_INSTALLER:
		{
			if (!_LaunchInstaller(0, NULL))
				break;
			sExitValue = 0;
			PostMessage(B_QUIT_REQUESTED);
			break;
		}
		case MSG_SETUP_INSTALL:
		{
			// The installer in account-only mode, converting this root.
			char* args[] = { (char*)"Installer", (char*)"--setup-account",
				NULL };
			if (!_LaunchInstaller(2, args))
				break;
			sExitValue = 0;
			PostMessage(B_QUIT_REQUESTED);
			break;
		}
		case MSG_REBOOT_REQUESTED:
		{
			BRoster::Private().ShutDown(true, false, false);
			sExitValue = -1;
			break;
		}

		default:
			BApplication::MessageReceived(message);
	}
}


bool
BootPromptApp::_LaunchInstaller(int32 argc, char** args)
{
	const char* signature = "application/x-vnd.vos-Installer";
	status_t status = be_roster->Launch(signature, argc, args);
	if (status != B_OK && status != B_ALREADY_RUNNING) {
		syslog(LOG_ERR, "FirstBootPrompt: launching %s failed: %s",
			signature, strerror(status));
		// The type database may not know the signature.
		entry_ref ref;
		if (get_ref_for_path("/system/apps/Installer", &ref) == B_OK) {
			status = be_roster->Launch(&ref, argc, args);
			if (status != B_OK && status != B_ALREADY_RUNNING) {
				syslog(LOG_ERR, "FirstBootPrompt: launching "
					"/system/apps/Installer failed: %s", strerror(status));
			}
		}
	}
	if (status == B_OK || status == B_ALREADY_RUNNING)
		return true;

	BString text("The Installer could not be started.\n\n");
	text << strerror(status);
	BAlert* alert = new BAlert("Installer", text.String(), "OK", NULL, NULL,
		B_WIDTH_AS_USUAL, B_STOP_ALERT);
	alert->Go(NULL);
	return false;
}


void
BootPromptApp::ReadyToRun()
{
	new BootPromptWindow();
}


bool
BootPromptApp::QuitRequested()
{
	// Skip the window's reboot prompt: we got here from a button, not close.
	return true;
}
