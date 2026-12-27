/*
 * Copyright 2007-2009, Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _MOUNT_SERVER_H
#define _MOUNT_SERVER_H

#include <SupportDefs.h>


const uint32 kMountVolume 			= 'mntv';
const uint32 kMountAllNow			= 'mntn';
const uint32 kSetAutomounterParams 	= 'pmst';
const uint32 kGetAutomounterParams 	= 'gpms';
const uint32 kVolumeMounted			= 'vmtd';
const uint32 kUnmountVolume			= 'umnt';
// Reply to kUnmountVolume: "error", "name", "mountPoint", "busyProcesses"
// ("pid: name", when busy), and the request's "id"/"device_id" echoed.
const uint32 kUnmountVolumeReply		= 'umnr';

#define kMountServerSignature "application/x-vnd.vos-mount_server"

// The root mount daemon's port. It takes kMountVolume ("id",
// "mountFlags"; replies "error") and kUnmountVolume (plus "eject").
#define kMountServerPortName "system:janus_mount"


#endif // _MOUNT_SERVER_H
