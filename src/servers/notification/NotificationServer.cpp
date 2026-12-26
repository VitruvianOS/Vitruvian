/*
 * Copyright 2010-2017, Haiku, Inc. All Rights Reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Pier Luigi Fiorini, pierluigi.fiorini@gmail.com
 */


#include "NotificationServer.h"

#include <stdlib.h>

#include <Alert.h>
#include <Beep.h>
#include <Bitmap.h>
#include <MessagePrivate.h>
#include <NodeInfo.h>
#include <OS.h>
#include <Path.h>
#include <Notification.h>
#include <Notifications.h>
#include <PropertyInfo.h>
#include <Roster.h>

#include "AccessibilitySettings.h"
#include "NotificationWindow.h"


static const uint32 kMsgSyncSettings = 'a11y';


// Replace the sender identity claimed inside the message with the one of
// the team that really sent it.
static void
stamp_sender(BMessage* message)
{
	team_id team = BMessage::Private(message).SenderTeam();

	// The D-Bus bridge sends from this team for its clients.
	if (team == be_app->Team())
		return;

	message->RemoveName("_signature");
	message->RemoveName("_appname");

	app_info info;
	if (team >= 0 && be_roster->GetRunningAppInfo(team, &info) == B_OK) {
		message->AddString("_signature", info.signature);
		BPath path(&info.ref);
		if (path.InitCheck() == B_OK)
			message->AddString("_appname", path.Leaf());

		if (!message->HasMessage("_icon")) {
			BBitmap bitmap(BRect(0, 0, B_LARGE_ICON - 1, B_LARGE_ICON - 1),
				0, B_RGBA32);
			BMessage archive;
			if (BNodeInfo::GetTrackerIcon(&info.ref, &bitmap, B_LARGE_ICON)
					== B_OK && bitmap.Archive(&archive) == B_OK)
				message->AddMessage("_icon", &archive);
		}
		return;
	}

	// Not a registered app: identify by executable name, no signature.
	team_info teamInfo;
	if (team >= 0 && get_team_info(team, &teamInfo) == B_OK) {
		BPath path(teamInfo.args);
		message->AddString("_appname",
			path.InitCheck() == B_OK ? path.Leaf() : teamInfo.args);
	}
}


const char* kSoundNames[] = {
	"Notification information",
	"Notification important",
	"Notification error",
	"Notification progress",
	NULL
};


NotificationServer::NotificationServer(status_t& error)
	:
	BServer(kNotificationServerSignature, true, &error),
	fWindow(NULL),
	fSettingsRunner(NULL),
	fMonoApplied(false)
{
}


NotificationServer::~NotificationServer()
{
	delete fSettingsRunner;
}


void
NotificationServer::ReadyToRun()
{
	fWindow = new NotificationWindow();

	// The mono downmix is a PipeWire module owned by the process that
	// loads it, so this long-lived server holds it for the session.
	BMessage tick(kMsgSyncSettings);
	fSettingsRunner = new BMessageRunner(BMessenger(this), &tick, 1000000);
	_SyncMonoAudio();
}


void
NotificationServer::_SyncMonoAudio()
{
	accessibility_settings settings;
	accessibility_load_settings(settings);
	if (settings.mono_audio == fMonoApplied)
		return;

	if (settings.mono_audio) {
		BMediaGraph* graph = BMediaGraph::Instance();
		media_client_id id = 0;
		if (graph == NULL || graph->GetDefaultAudioOutput(&id) != B_OK
			|| id == 0 || graph->SetDeviceMono(id, true) != B_OK)
			return;	// retried on the next tick
	} else {
		BMediaGraph* graph = BMediaGraph::Instance();
		if (graph == NULL || graph->SetDeviceMono(0, false) != B_OK)
			return;
	}
	fMonoApplied = settings.mono_audio;
}


void
NotificationServer::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgSyncSettings:
			_SyncMonoAudio();
			break;

		case kNotificationMessage:
		{
			// Skip this message if we don't have the window
			if (!fWindow)
				return;

			stamp_sender(message);

			// Emit a sound unless accessibility visual alerts replace it.
			// Progress notifications only emit a sound if the visible percentage changed
			int32 type = 0;
			if (message->FindInt32("_type", &type) == B_OK) {
				const int32 soundCount
					= sizeof(kSoundNames) / sizeof(const char*);
				if (type >= 0 && type < soundCount
					&& type != B_PROGRESS_NOTIFICATION
					&& !accessibility_visual_alerts_enabled())
					system_beep(kSoundNames[type]);
			}

			// Let the notification window handle this message
			BMessenger(fWindow).SendMessage(message);
			break;
		}
		default:
			BApplication::MessageReceived(message);
	}
}


status_t
NotificationServer::GetSupportedSuites(BMessage* msg)
{
	msg->AddString("suites", "suite/x-vnd.vos-notification_server");

	BPropertyInfo info(main_prop_list);
	msg->AddFlat("messages", &info);

	return BApplication::GetSupportedSuites(msg);
}


BHandler*
NotificationServer::ResolveSpecifier(BMessage* msg, int32 index,
	BMessage* spec, int32 from, const char* prop)
{
	BPropertyInfo info(main_prop_list);

	if (strcmp(prop, "message") == 0) {
		BMessenger messenger(fWindow);
		messenger.SendMessage(msg, fWindow);
		return NULL;
	}

	return BApplication::ResolveSpecifier(msg, index, spec, from, prop);
}


// #pragma mark -


int
main(int argc, char* argv[])
{
	int32 i = 0;

	// Add system sounds
	while (kSoundNames[i] != NULL)
		add_system_beep_event(kSoundNames[i++], 0);

	// Start!
	status_t error;
	NotificationServer server(error);
	if (error == B_OK)
		server.Run();

	return error == B_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
