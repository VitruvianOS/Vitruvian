/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Copyright 2007-2018, Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Stephan Aßmus, superstippi@gmx.de
 *		Axel Dörfler, axeld@pinc-software.de
 */


#include "AutoMounter.h"

#include <new>
#include <set>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <systemd/sd-bus.h>
#include <systemd/sd-login.h>

#include <NexusNamespace.h>
#include <syscalls.h>
#include <driver_settings.h>

#include <Alert.h>
#include <Invoker.h>
#include <AutoLocker.h>
#include <Catalog.h>
#include <Debug.h>
#include <Directory.h>
#include <File.h>
#include <DiskDevice.h>
#include <DiskDeviceRoster.h>
#include <DiskDeviceList.h>
#include <DiskDeviceTypes.h>
#include <DiskSystem.h>
#include <Entry.h>
#include <FindDirectory.h>
#include <fs_info.h>
#include <fs_volume.h>
#include <LaunchRoster.h>
#include <Locale.h>
#include <Message.h>
#include <MessagePrivate.h>
#include <MessageRunner.h>
#include <Messenger.h>
#include <MessengerPrivate.h>
#include <Node.h>
#include <NodeMonitor.h>
#include <Notification.h>
#include <Path.h>
#include <PropertyInfo.h>
#include <String.h>
#include <Volume.h>
#include <VolumeRoster.h>

#include "MountServer.h"

#include "Utilities.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "AutoMounter"


static const uint32 kMountFlagsReply = 'mflr';
static const uint32 kDeviceUnmounted = 'devu';
static const uint32 kLockPoll = 'lkpl';

static const char* kMountServerSettings = "mount_server";
static const char* kMountFlagsKeyExtension = " mount flags";

#ifndef __VOS__
static const char* kInitialMountEvent = "initial_volumes_mounted";
#endif


// The root mount daemon, or an invalid messenger when it is not running.
static BMessenger
mount_daemon()
{
	BMessenger daemon;
	port_id port = find_port(kMountServerPortName);
	port_info info;
	if (port >= 0 && get_port_info(port, &info) == B_OK)
		BMessenger::Private(daemon).SetTo(info.team, port, B_PREFERRED_TOKEN);
	return daemon;
}


// Asks the root mount daemon to mount a partition for this session's user.
static status_t
request_mount(partition_id id, uint32 mountFlags)
{
	BMessenger daemon = mount_daemon();
	if (!daemon.IsValid())
		return B_NAME_NOT_FOUND;

	BMessage request(kMountVolume);
	request.AddInt64("id", id);
	request.AddUInt32("mountFlags", mountFlags);
	BMessage reply;
	status_t status = daemon.SendMessage(&request, &reply);
	if (status == B_OK)
		status = reply.GetInt32("error", B_ERROR);
	return status;
}


// True when logind reports this session as locked, or cannot say.
static bool
session_locked()
{
	char* session = NULL;
	if (sd_pid_get_session(getpid(), &session) < 0)
		return false;

	bool locked = true;
	sd_bus* bus = NULL;
	char* path = NULL;
	if (sd_bus_open_system(&bus) >= 0
		&& sd_bus_path_encode("/org/freedesktop/login1/session", session,
			&path) >= 0) {
		sd_bus_error error = SD_BUS_ERROR_NULL;
		int hint = 1;
		if (sd_bus_get_property_trivial(bus, "org.freedesktop.login1", path,
				"org.freedesktop.login1.Session", "LockedHint", &error, 'b',
				&hint) >= 0) {
			locked = hint != 0;
		}
		sd_bus_error_free(&error);
	}
	free(path);
	sd_bus_unref(bus);
	free(session);
	return locked;
}


// Root and the session user, from this session's own namespace: a cell
// below it runs as the same user but must not reach the root daemon
// through here.
static bool
sender_is_privileged(BMessage* message)
{
	uid_t sender = message->SenderUid();
	if (sender != 0 && sender != getuid())
		return false;

	nexus_ns_info self;
	nexus_ns_info peer;
	if (_kern_ns_team_info(0, &self) != B_OK
		|| _kern_ns_team_info(BMessage::Private(message).SenderTeam(),
			&peer) != B_OK)
		return false;
	return peer.ns_id == self.ns_id;
}


static void
deny_request(BMessage* message)
{
	if (!message->IsSourceWaiting())
		return;

	BMessage reply(B_REPLY);
	reply.AddInt32("error", B_NOT_ALLOWED);
	message->SendReply(&reply);
}


class MountVisitor : public BDiskDeviceVisitor {
public:
								MountVisitor(mount_mode normalMode,
									mount_mode removableMode,
									bool initialRescan, BMessage& previous,
									partition_id deviceID,
									AutoMounter* mounter, bool askFlags);
	virtual						~MountVisitor()
									{}

	virtual	bool				Visit(BDiskDevice* device);
	virtual	bool				Visit(BPartition* partition, int32 level);

private:
			bool				_WasPreviouslyMounted(const BPath& path,
									const BPartition* partition);

private:
			mount_mode			fNormalMode;
			mount_mode			fRemovableMode;
			bool				fInitialRescan;
			BMessage&			fPrevious;
			partition_id		fOnlyOnDeviceID;
			AutoMounter*		fMounter;
			bool				fAskFlags;
};


class MountArchivedVisitor : public BDiskDeviceVisitor {
public:
								MountArchivedVisitor(
									const BDiskDeviceList& devices,
									const BMessage& archived);
	virtual						~MountArchivedVisitor();

	virtual	bool				Visit(BDiskDevice* device);
	virtual	bool				Visit(BPartition* partition, int32 level);

private:
		enum {
			MATCHES_VOLUME_NAME	= (1 << 0),
			MATCHES_DEVICE_NAME	= (1 << 1),
			MATCHES_FS_NAME		= (1 << 2),
			MATCHES_BLOCK_SIZE	= (1 << 3),
			MATCHES_CAPACITY	= (1 << 4),
		};

			int					_Score(BPartition* partition);

private:
			const BDiskDeviceList& fDevices;
			const BMessage&		fArchived;
			int					fBestScore;
			partition_id		fBestID;
};


static bool
BootedInSafeMode()
{
	char buffer[32];
	size_t size = sizeof(buffer);
	return _kern_get_safemode_option(B_SAFEMODE_SAFE_MODE, buffer, &size)
		== B_OK;
}


class ArchiveVisitor : public BDiskDeviceVisitor {
public:
								ArchiveVisitor(BMessage& message);
	virtual						~ArchiveVisitor();

	virtual	bool				Visit(BDiskDevice* device);
	virtual	bool				Visit(BPartition* partition, int32 level);

private:
			BMessage&			fMessage;
};


// #pragma mark - MountVisitor


MountVisitor::MountVisitor(mount_mode normalMode, mount_mode removableMode,
		bool initialRescan, BMessage& previous, partition_id deviceID,
		AutoMounter* mounter, bool askFlags)
	:
	fNormalMode(normalMode),
	fRemovableMode(removableMode),
	fInitialRescan(initialRescan),
	fPrevious(previous),
	fOnlyOnDeviceID(deviceID),
	fMounter(mounter),
	fAskFlags(askFlags)
{
}


bool
MountVisitor::Visit(BDiskDevice* device)
{
	return Visit(device, 0);
}


bool
MountVisitor::Visit(BPartition* partition, int32 level)
{
	if (fOnlyOnDeviceID >= 0) {
		// only mount partitions on the given device id
		// or if the partition ID is already matched
		BPartition* device = partition;
		while (device->Parent() != NULL) {
			if (device->ID() == fOnlyOnDeviceID) {
				// we are happy
				break;
			}
			device = device->Parent();
		}
		if (device->ID() != fOnlyOnDeviceID)
			return false;
	}

	mount_mode mode = !fInitialRescan && partition->Device()->IsRemovableMedia()
		? fRemovableMode : fNormalMode;
	// A partitioned disk is offered through its partitions only.
	if (mode == kNoVolumes || partition->IsMounted()
		|| !partition->ContainsFileSystem()
		|| partition->CountChildren() > 0) {
		return false;
	}

	BPath path;
	if (partition->GetPath(&path) != B_OK)
		return false;

	if (mode == kRestorePreviousVolumes) {
		// mount all volumes that were stored in the settings file
		if (!_WasPreviouslyMounted(path, partition))
			return false;
	} else if (mode == kOnlyBFSVolumes) {
		if (partition->ContentType() == NULL
			|| strcmp(partition->ContentType(), kPartitionTypeBFS))
			return false;
	}

	uint32 mountFlags;
	if (!fInitialRescan || fAskFlags) {
		// Ask the user about mount flags if this is not the
		// initial scan.
		fMounter->_MountPartition(partition, false);
		return false;
	} else {
		BString mountFlagsKey(path.Path());
		mountFlagsKey << kMountFlagsKeyExtension;
		if (fPrevious.FindInt32(mountFlagsKey.String(),
				(int32*)&mountFlags) < B_OK) {
			mountFlags = 0;
		}
	}

	request_mount(partition->ID(), mountFlags);
	return false;
}


bool
MountVisitor::_WasPreviouslyMounted(const BPath& path,
	const BPartition* partition)
{
	// We only check the legacy config data here; the current method
	// is implemented in ArchivedVolumeVisitor -- this can be removed
	// some day.
	BString volumeName;
	if (fPrevious.FindString(path.Path(), &volumeName) != B_OK
		|| volumeName != partition->ContentName())
		return false;

	return true;
}


// #pragma mark - MountArchivedVisitor


MountArchivedVisitor::MountArchivedVisitor(const BDiskDeviceList& devices,
		const BMessage& archived)
	:
	fDevices(devices),
	fArchived(archived),
	fBestScore(-1),
	fBestID(-1)
{
}


MountArchivedVisitor::~MountArchivedVisitor()
{
	// At least these fields, plus one other besides, must match for us to auto-mount.
	const int requiredMatches = MATCHES_FS_NAME | MATCHES_CAPACITY | MATCHES_BLOCK_SIZE;
	if ((fBestScore & requiredMatches) != requiredMatches)
		return;
	if ((fBestScore & ~requiredMatches) == 0)
		return;

	request_mount(fBestID, fArchived.GetUInt32("mountFlags", 0));
}


bool
MountArchivedVisitor::Visit(BDiskDevice* device)
{
	return Visit(device, 0);
}


bool
MountArchivedVisitor::Visit(BPartition* partition, int32 level)
{
	if (partition->IsMounted() || !partition->ContainsFileSystem())
		return false;

	int score = _Score(partition);
	if (score > fBestScore) {
		fBestScore = score;
		fBestID = partition->ID();
	}

	return false;
}


int
MountArchivedVisitor::_Score(BPartition* partition)
{
	BPath path;
	if (partition->GetPath(&path) != B_OK)
		return 0;

	int score = 0;

	BString volumeName = fArchived.GetString("volumeName");
	if (volumeName == partition->ContentName())
		score |= MATCHES_VOLUME_NAME;

	BString deviceName = fArchived.GetString("deviceName");
	if (deviceName == path.Path())
		score |= MATCHES_DEVICE_NAME;

	BString fsName = fArchived.FindString("fsName");
	if (fsName == partition->ContentType())
		score |= MATCHES_FS_NAME;

	int64 capacity = fArchived.GetInt64("capacity", 0);
	if (capacity == partition->ContentSize())
		score |= MATCHES_CAPACITY;

	uint32 blockSize = fArchived.GetUInt32("blockSize", 0);
	if (blockSize == partition->BlockSize())
		score |= MATCHES_BLOCK_SIZE;

	return score;
}


// #pragma mark - ArchiveVisitor


ArchiveVisitor::ArchiveVisitor(BMessage& message)
	:
	fMessage(message)
{
}


ArchiveVisitor::~ArchiveVisitor()
{
}


bool
ArchiveVisitor::Visit(BDiskDevice* device)
{
	return Visit(device, 0);
}


bool
ArchiveVisitor::Visit(BPartition* partition, int32 level)
{
	if (!partition->ContainsFileSystem())
		return false;

	BPath path;
	if (partition->GetPath(&path) != B_OK)
		return false;

	BMessage info;
	info.AddUInt32("blockSize", partition->BlockSize());
	info.AddInt64("capacity", partition->ContentSize());
	info.AddString("deviceName", path.Path());
	info.AddString("volumeName", partition->ContentName());
	info.AddString("fsName", partition->ContentType());
	BVolume volume;
	partition->GetVolume(&volume);
	fs_info fsInfo;
	if (fs_stat_dev(volume.Device(), &fsInfo) == 0) {
		if ((fsInfo.flags & B_FS_IS_READONLY) != 0)
			info.AddUInt32("mountFlags", B_MOUNT_READ_ONLY);
		else
			info.AddUInt32("mountFlags", 0);
	}

	fMessage.AddMessage("info", &info);
	return false;
}


// #pragma mark -


AutoMounter::AutoMounter()
	:
	BServer(kMountServerSignature, false, NULL),
	fNormalMode(kRestorePreviousVolumes),
	fRemovableMode(kAllVolumes),
	fEjectWhenUnmounting(true),
	fLockRunner(NULL)
{
	set_thread_priority(Thread(), B_LOW_PRIORITY);

	if (!BootedInSafeMode()) {
		_ReadSettings();
	} else {
		// defeat automounter in safe mode, don't even care about the settings
		fNormalMode = kNoVolumes;
		fRemovableMode = kNoVolumes;
	}

	BDiskDeviceRoster().StartWatching(this,
		B_DEVICE_REQUEST_DEVICE | B_DEVICE_REQUEST_DEVICE_LIST);
#ifndef __VOS__
	BLaunchRoster().RegisterEvent(this, kInitialMountEvent, B_STICKY_EVENT);
#endif
}


AutoMounter::~AutoMounter()
{
	delete fLockRunner;
#ifndef __VOS__
	BLaunchRoster().UnregisterEvent(this, kInitialMountEvent);
#endif
	BDiskDeviceRoster().StopWatching(this);
}


void
AutoMounter::ReadyToRun()
{
	// Do initial scan
	_MountVolumes(fNormalMode, fRemovableMode, true);
#ifndef __VOS__
	BLaunchRoster().NotifyEvent(this, kInitialMountEvent);
#endif
}


void
AutoMounter::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMountVolume:
			if (!sender_is_privileged(message)) {
				deny_request(message);
				break;
			}
			_MountVolume(message);
			break;

		case kUnmountVolume:
			if (!sender_is_privileged(message)) {
				BMessage reply(kUnmountVolumeReply);
				reply.AddInt32("error", B_NOT_ALLOWED);
				message->SendReply(&reply);
				break;
			}
			_UnmountVolume(message);
			break;

		case kSetAutomounterParams:
		{
			if (!sender_is_privileged(message)) {
				deny_request(message);
				break;
			}

			bool rescanNow = false;
			message->FindBool("rescanNow", &rescanNow);

			_UpdateSettingsFromMessage(message);
			_GetSettings(&fSettings);
			_WriteSettings();

			if (rescanNow)
				_MountVolumes(fNormalMode, fRemovableMode);
			break;
		}

		case kGetAutomounterParams:
		{
			if (!sender_is_privileged(message)) {
				deny_request(message);
				break;
			}

			BMessage reply;
			_GetSettings(&reply);
			message->SendReply(&reply);
			break;
		}

		case kMountAllNow:
			if (!sender_is_privileged(message)) {
				deny_request(message);
				break;
			}

			_MountVolumes(kAllVolumes, kAllVolumes, true, B_INVALID_DEV, true);
			break;

		case kMountFlagsReply:
			_MountFlagsReply(message);
			break;

		case B_DEVICE_UPDATE:
		{
			int32 event;
			if (message->FindInt32("event", &event) != B_OK)
				break;

			partition_id deviceID;
			if (message->FindUInt64("id", (uint64*)&deviceID) != B_OK)
				break;

			if (event == B_DEVICE_REMOVED || event == B_DEVICE_MEDIA_CHANGED) {
				fUnmountedDevices.erase(deviceID);
				fLockedDevices.erase(deviceID);
			}
			if (event == B_DEVICE_REMOVED)
				break;
			if (event != B_DEVICE_MEDIA_CHANGED && event != B_DEVICE_ADDED)
				break;

			// Unmounted here: stays unmounted until the device is replugged
			// or gets new media.
			if (fUnmountedDevices.count(deviceID) != 0)
				break;

			// A locked session gets no question; offered after unlock.
			if (session_locked()) {
				fLockedDevices.insert(deviceID);
				if (fLockRunner == NULL) {
					BMessage poll(kLockPoll);
					fLockRunner = new(std::nothrow) BMessageRunner(
						BMessenger(this), &poll, 2000000);
				}
				break;
			}

			_MountVolumes(kNoVolumes, fRemovableMode, false, deviceID);
			break;
		}

		case kLockPoll:
			if (!fLockedDevices.empty() && session_locked())
				break;
			if (!fLockedDevices.empty()) {
				std::set<partition_id> devices;
				devices.swap(fLockedDevices);
				for (std::set<partition_id>::iterator it = devices.begin();
						it != devices.end(); ++it) {
					_MountVolumes(kNoVolumes, fRemovableMode, false, *it);
				}
			}
			delete fLockRunner;
			fLockRunner = NULL;
			break;

		case kDeviceUnmounted:
		{
			uint64 id;
			if (message->FindUInt64("id", &id) == B_OK)
				fUnmountedDevices.insert((partition_id)id);
			break;
		}

#if 0
		case B_NODE_MONITOR:
		{
			int32 opcode;
			if (message->FindInt32("opcode", &opcode) != B_OK)
				break;

			switch (opcode) {
				//	The name of a mount point has changed
				case B_ENTRY_MOVED: {
					WRITELOG(("*** Received Mount Point Renamed Notification"));

					const char* newName;
					if (message->FindString("name", &newName) != B_OK
						|| newName == NULL || newName[0] == '\0') {
						WRITELOG(("ERROR: Missing or empty 'name' field "
							"in update message"));
						break;
					}

					entry_ref toDirectory;
					if (message->FindRef("virtual:to directory", &toDirectory)
						!= B_OK) {
						WRITELOG(("ERROR: Couldn't find 'to directory' field "
							"in update message"));
						break;
					}

					entry_ref fromDirectory;
					if (message->FindRef("virtual:from directory",
							&fromDirectory) != B_OK
						|| !(fromDirectory == toDirectory)) {
						WRITELOG(("ERROR: cross-directory move ignored; "
							"mount-point rename must stay in place"));
						break;
					}

					entry_ref root_entry(toDirectory.vdevice(), toDirectory.vdirectory(),
						newName);

					BNode entryNode(&root_entry);
					if (entryNode.InitCheck() != B_OK) {
						WRITELOG(("ERROR: Couldn't create mount point entry "
							"node: %s/n", strerror(entryNode.InitCheck())));
						break;
					}

					node_ref mountPointNode;
					if (entryNode.GetNodeRef(&mountPointNode) != B_OK) {
						WRITELOG(("ERROR: Couldn't get node ref for new mount "
							"point"));
						break;
					}

					WRITELOG(("Attempt to rename device %li to %s",
						mountPointNode.device(), newName));

					Partition *partition = FindPartition(mountPointNode.device());
					if (partition != NULL) {
						WRITELOG(("Found device, changing name."));

						BVolume mountVolume(partition->VolumeDeviceID());
						BDirectory mountDir;
						mountVolume.GetRootDirectory(&mountDir);
						BPath dirPath(&mountDir, 0);

						partition->SetMountedAt(dirPath.Path());
						partition->SetVolumeName(newName);
						break;
					} else {
						WRITELOG(("ERROR: Device %li does not appear to be "
							"present", mountPointNode.device()));
					}
				}
			}
			break;
		}
#endif

		default:
			BLooper::MessageReceived(message);
			break;
	}
}


bool
AutoMounter::QuitRequested()
{
	if (!BootedInSafeMode()) {
		// Don't write out settings in safe mode - this would overwrite the
		// normal, non-safe mode settings.
		_WriteSettings();
	}

	return true;
}


// #pragma mark - private methods


void
AutoMounter::_MountVolumes(mount_mode normal, mount_mode removable,
	bool initialRescan, partition_id deviceID, bool askFlags)
{
	if (normal == kNoVolumes && removable == kNoVolumes)
		return;

	BDiskDeviceList devices;
	status_t status = devices.Fetch();
	if (status != B_OK)
		return;

	if (normal == kRestorePreviousVolumes) {
		BMessage archived;
		for (int32 index = 0;
				fSettings.FindMessage("info", index, &archived) == B_OK;
				index++) {
			MountArchivedVisitor visitor(devices, archived);
			devices.VisitEachPartition(&visitor);
		}
	}

	MountVisitor visitor(normal, removable, initialRescan, fSettings, deviceID,
		this, askFlags);
	devices.VisitEachPartition(&visitor);
}


void
AutoMounter::_MountVolume(const BMessage* message)
{
	// partition_id is dev_t (8 bytes); read via a local int64 to match
	// FindInt64's exact-type requirement, then narrow.
	int64 rawId;
	if (message->FindInt64("id", &rawId) != B_OK)
		return;
	partition_id id = (partition_id)rawId;

	BDiskDeviceRoster roster;
	BPartition *partition;
	BDiskDevice device;
	status_t lookupStatus = roster.GetPartitionWithID(id, &device, &partition);
	if (lookupStatus != B_OK) {
		// Report the actual status, not a hardcoded B_DEVICE_NOT_FOUND.
		_NotifyMountError(B_TRANSLATE("volume"), lookupStatus);
		return;
	}

	_MountPartition(partition, true);
}


void
AutoMounter::_MountPartition(BPartition* partition, bool notify)
{
	uint32 mountFlags;
	if (_SuggestMountFlags(partition, &mountFlags)) {
		BPath devicePath;
		if (partition->GetPath(&devicePath) != B_OK)
			devicePath.SetTo("");
		BString pathString(devicePath.Path());
		if (!fAlertPartitions.insert(pathString).second)
			return;

		BMessage* reply = new BMessage(kMountFlagsReply);
		reply->AddInt64("id", partition->ID());
		reply->AddBool("notify", notify);
		reply->AddString("path", pathString);

		BString string;
		string.SetToFormat(B_TRANSLATE("Mounting volume '%s'\n\n"),
			partition->ContentName().String());
		string << B_TRANSLATE("The file system on this volume is not the "
			"Be file system. It is recommended to mount it in read-only "
			"mode, to prevent unintentional data loss because of bugs "
			"in V\\OS.");

		BAlert* alert = new BAlert(B_TRANSLATE("Mount warning"),
			string.String(), B_TRANSLATE("Mount read/write"),
			B_TRANSLATE("Cancel"), B_TRANSLATE("Mount read-only"),
			B_WIDTH_FROM_WIDEST, B_WARNING_ALERT);
		alert->SetShortcut(1, B_ESCAPE);
		alert->Go(new BInvoker(reply, this));
		return;
	}

	_DoMount(partition, mountFlags, notify);
}


void
AutoMounter::_MountFlagsReply(BMessage* message)
{
	int32 which;
	int64 rawId;
	bool notify = false;
	if (message->FindInt32("which", &which) != B_OK
		|| message->FindInt64("id", &rawId) != B_OK) {
		return;
	}
	message->FindBool("notify", &notify);
	BString pathString;
	message->FindString("path", &pathString);
	fAlertPartitions.erase(pathString);

	if (which == 1)
		return;

	BDiskDeviceRoster roster;
	BPartition* partition;
	BDiskDevice device;
	status_t status = B_ENTRY_NOT_FOUND;
	if (pathString.Length() > 0) {
		status = roster.GetPartitionForPath(pathString.String(), &device,
			&partition);
	}
	if (status != B_OK) {
		status = roster.GetPartitionWithID((partition_id)rawId, &device,
			&partition);
	}
	if (status != B_OK) {
		if (notify)
			_NotifyMountError(B_TRANSLATE("volume"), status);
		return;
	}
	if (partition->IsMounted())
		return;

	_DoMount(partition, which == 2 ? B_MOUNT_READ_ONLY : 0, notify);
}


void
AutoMounter::_DoMount(BPartition* partition, uint32 mountFlags, bool notify)
{
	BString volumeName = partition->ContentName();
	if (volumeName.IsEmpty())
		volumeName = partition->Name();
	if (volumeName.IsEmpty()) {
		BPath path;
		if (partition->GetPath(&path) == B_OK)
			volumeName = path.Path();
	}
	if (volumeName.IsEmpty())
		volumeName = B_TRANSLATE("volume");

	status_t status = request_mount(partition->ID(), mountFlags);
	if (status < B_OK && notify)
		_NotifyMountError(volumeName.String(), status);
}


/*static*/ void
AutoMounter::_NotifyMountError(const char* volumeName, status_t status)
{
	// Automatic mounts have no window to attach an alert to.
	BNotification notification(B_ERROR_NOTIFICATION);
	notification.SetGroup(B_TRANSLATE("Disk & Volumes"));
	notification.SetTitle(B_TRANSLATE("Mount failed"));

	char text[512];
	snprintf(text, sizeof(text),
		B_TRANSLATE("Could not mount \"%s\": %s"), volumeName,
		strerror(status));
	notification.SetContent(text);

	notification.Send();
}


// Unmount runs in the root daemon, which may wait on a polkit prompt; a
// thread relays its reply so this looper stays free.
struct UnmountRequest {
	BMessage*	request;
	bool		eject;
	partition_id	device;
	BMessenger	looper;
};


/*static*/ status_t
AutoMounter::_UnmountThread(void* data)
{
	UnmountRequest* unmount = (UnmountRequest*)data;
	BMessage* request = unmount->request;

	BMessage forward(kUnmountVolume);
	int64 value;
	if (request->FindInt64("id", &value) == B_OK)
		forward.AddInt64("id", value);
	if (request->FindInt64("device_id", &value) == B_OK)
		forward.AddInt64("device_id", value);
	forward.AddBool("force", request->GetBool("force", false));
	forward.AddBool("eject", unmount->eject);

	BMessage reply;
	status_t status = mount_daemon().SendMessage(&forward, &reply);
	if (status != B_OK) {
		reply.MakeEmpty();
		reply.what = kUnmountVolumeReply;
		reply.AddInt32("error", status);
	}
	request->SendReply(&reply);

	if (reply.GetInt32("error", B_ERROR) == B_OK
		&& unmount->device != B_INVALID_DEV) {
		BMessage done(kDeviceUnmounted);
		done.AddUInt64("id", (uint64)unmount->device);
		unmount->looper.SendMessage(&done);
	}

	delete request;
	delete unmount;
	return B_OK;
}


void
AutoMounter::_UnmountVolume(BMessage* message)
{
	int64 value;
	BDiskDeviceRoster roster;
	BDiskDevice device;
	BPartition* partition = NULL;
	status_t found = B_ERROR;
	if (message->FindInt64("id", &value) == B_OK) {
		found = roster.GetPartitionWithID((partition_id)value, &device,
			&partition);
	} else if (message->FindInt64("device_id", &value) == B_OK) {
		found = roster.FindPartitionByVolume(BVolume((dev_t)value), &device,
			&partition);
	}

	DetachCurrentMessage();
	UnmountRequest* unmount = new(std::nothrow) UnmountRequest;
	thread_id thread = B_NO_MEMORY;
	if (unmount != NULL) {
		unmount->request = message;
		unmount->eject = fEjectWhenUnmounting;
		unmount->device = found == B_OK ? device.ID() : B_INVALID_DEV;
		unmount->looper = BMessenger(this);
		thread = spawn_thread(_UnmountThread, "unmount", B_NORMAL_PRIORITY,
			unmount);
	}
	if (thread >= 0 && resume_thread(thread) != B_OK) {
		kill_thread(thread);
		thread = B_ERROR;
	}
	if (thread < 0) {
		BMessage reply(kUnmountVolumeReply);
		reply.AddInt32("error", thread);
		message->SendReply(&reply);
		delete message;
		delete unmount;
	}
}


void
AutoMounter::_FromMode(mount_mode mode, bool& all, bool& bfs, bool& restore)
{
	all = bfs = restore = false;

	switch (mode) {
		case kAllVolumes:
			all = true;
			break;
		case kOnlyBFSVolumes:
			bfs = true;
			break;
		case kRestorePreviousVolumes:
			restore = true;
			break;

		default:
			break;
	}
}


mount_mode
AutoMounter::_ToMode(bool all, bool bfs, bool restore)
{
	if (all)
		return kAllVolumes;
	if (bfs)
		return kOnlyBFSVolumes;
	if (restore)
		return kRestorePreviousVolumes;

	return kNoVolumes;
}


void
AutoMounter::_ReadSettings()
{
	BPath directoryPath;
	if (find_directory(B_USER_SETTINGS_DIRECTORY, &directoryPath, true)
		!= B_OK) {
		return;
	}

	BPath path(directoryPath);
	path.Append(kMountServerSettings);
	fPrefsFile.SetTo(path.Path(), O_RDWR);

	if (fPrefsFile.InitCheck() != B_OK) {
		// no prefs file yet, create a new one

		BDirectory dir(directoryPath.Path());
		dir.CreateFile(kMountServerSettings, &fPrefsFile);
		return;
	}

	ssize_t settingsSize = (ssize_t)fPrefsFile.Seek(0, SEEK_END);
	if (settingsSize == 0)
		return;

	ASSERT(settingsSize != 0);
	char *buffer = new(std::nothrow) char[settingsSize];
	if (buffer == NULL) {
		PRINT(("error writing automounter settings, out of memory\n"));
		return;
	}

	fPrefsFile.Seek(0, 0);
	if (fPrefsFile.Read(buffer, (size_t)settingsSize) != settingsSize) {
		PRINT(("error reading automounter settings\n"));
		delete [] buffer;
		return;
	}

	BMessage message('stng');
	status_t result = message.Unflatten(buffer);
	if (result != B_OK) {
		PRINT(("error %s unflattening automounter settings, size %" B_PRIdSSIZE "\n",
			strerror(result), settingsSize));
		delete [] buffer;
		return;
	}

	delete [] buffer;

	// update flags and modes from the message
	_UpdateSettingsFromMessage(&message);
	// copy the previously mounted partitions
	fSettings = message;
}


void
AutoMounter::_WriteSettings()
{
	if (fPrefsFile.InitCheck() != B_OK)
		return;

	BMessage message('stng');
	_GetSettings(&message);

	ssize_t settingsSize = message.FlattenedSize();

	char* buffer = new(std::nothrow) char[settingsSize];
	if (buffer == NULL) {
		PRINT(("error writing automounter settings, out of memory\n"));
		return;
	}

	status_t result = message.Flatten(buffer, settingsSize);
	if (result != B_OK) {
		delete[] buffer;
		return;
	}

	BPath path;
	if (find_directory(B_USER_SETTINGS_DIRECTORY, &path, true) == B_OK
		&& path.Append(kMountServerSettings) == B_OK) {
		BString tempPath(path.Path());
		tempPath << ".tmp";

		BFile file;
		result = file.SetTo(tempPath.String(),
			B_CREATE_FILE | B_ERASE_FILE | B_WRITE_ONLY);
		if (result == B_OK) {
			ssize_t written = file.Write(buffer, (size_t)settingsSize);
			result = written == settingsSize ? B_OK
				: (written < 0 ? (status_t)written : B_IO_ERROR);
		}
		if (result == B_OK)
			result = file.Sync();
		file.Unset();

		if (result == B_OK && rename(tempPath.String(), path.Path()) != 0)
			result = -errno;
		if (result == B_OK) {
			// the old handle points at the replaced file
			fPrefsFile.SetTo(path.Path(), O_RDWR);
		} else
			unlink(tempPath.String());
	}

	if (result != B_OK)
		PRINT(("error writing automounter settings, %s\n", strerror(result)));

	delete [] buffer;
}


void
AutoMounter::_UpdateSettingsFromMessage(BMessage* message)
{
	// auto mounter settings

	bool all, bfs, restore;
	if (message->FindBool("autoMountAll", &all) != B_OK)
		all = true;
	if (message->FindBool("autoMountAllBFS", &bfs) != B_OK)
		bfs = false;

	fRemovableMode = _ToMode(all, bfs, false);

	// initial mount settings

	if (message->FindBool("initialMountAll", &all) != B_OK)
		all = false;
	if (message->FindBool("initialMountAllBFS", &bfs) != B_OK)
		bfs = false;
	if (message->FindBool("initialMountRestore", &restore) != B_OK)
		restore = true;

	fNormalMode = _ToMode(all, bfs, restore);

	// eject settings
	bool eject;
	if (message->FindBool("ejectWhenUnmounting", &eject) == B_OK)
		fEjectWhenUnmounting = eject;
}


void
AutoMounter::_GetSettings(BMessage *message)
{
	message->MakeEmpty();

	bool all, bfs, restore;

	_FromMode(fNormalMode, all, bfs, restore);
	message->AddBool("initialMountAll", all);
	message->AddBool("initialMountAllBFS", bfs);
	message->AddBool("initialMountRestore", restore);

	_FromMode(fRemovableMode, all, bfs, restore);
	message->AddBool("autoMountAll", all);
	message->AddBool("autoMountAllBFS", bfs);

	message->AddBool("ejectWhenUnmounting", fEjectWhenUnmounting);

	// Save mounted volumes so we can optionally mount them on next
	// startup
	ArchiveVisitor visitor(*message);
	BDiskDeviceRoster().VisitEachMountedPartition(&visitor);
}


// Returns true when the user has to be asked; otherwise *_flags is final.
/*static*/ bool
AutoMounter::_SuggestMountFlags(const BPartition* partition, uint32* _flags)
{
	uint32 mountFlags = 0;

	bool askReadOnly = true;

	if (partition->ContentType() != NULL
		&& strcmp(partition->ContentType(), kPartitionTypeBFS) == 0) {
		askReadOnly = false;
	}

	BDiskSystem diskSystem;
	status_t status = partition->GetDiskSystem(&diskSystem);
	if (status == B_OK && !diskSystem.SupportsWriting())
		askReadOnly = false;

	if (partition->IsReadOnly())
		askReadOnly = false;

	if (askReadOnly && ((BServer*)be_app)->InitGUIContext() != B_OK) {
		// Mount read-only, just to be safe.
		mountFlags |= B_MOUNT_READ_ONLY;
		askReadOnly = false;
	}

	*_flags = mountFlags;
	return askReadOnly;
}


// #pragma mark -


int
main(int argc, char* argv[])
{
	AutoMounter app;

	app.Run();
	return 0;
}


