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

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
#include <Messenger.h>
#include <MessengerPrivate.h>
#include <Node.h>
#include <NodeMonitor.h>
#include <Notification.h>
#include <Path.h>
#include <PropertyInfo.h>
#include <String.h>
#include <VolumeRoster.h>

#include "MountServer.h"

#include "Utilities.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "AutoMounter"


static const uint32 kMountFlagsReply = 'mflr';

static const char* kAutoCreatedMarker = "_HaikuAutoCreated";
static const char* kMountServerSettings = "mount_server";
static const char* kMountFlagsKeyExtension = " mount flags";

#ifndef __VOS__
static const char* kInitialMountEvent = "initial_volumes_mounted";
#endif


static uid_t
session_owner()
{
	static uid_t sOwner = (uid_t)-2;
	if (sOwner != (uid_t)-2)
		return sOwner;

	sOwner = (uid_t)-1;
	const char* sudoUid = getenv("SUDO_UID");
	if (sudoUid != NULL && isdigit((unsigned char)*sudoUid)) {
		char* end;
		unsigned long value = strtoul(sudoUid, &end, 10);
		if (*end == '\0' && value != (unsigned long)(uid_t)-1)
			sOwner = (uid_t)value;
	}

	return sOwner;
}


// Root and the session owner may change or read the automounter settings.
static bool
sender_is_privileged(BMessage* message)
{
	uid_t sender = message->SenderUid();
	if (sender == (uid_t)-1)
		return false;
	return sender == 0 || sender == session_owner();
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
	if (mode == kNoVolumes || partition->IsMounted()
		|| !partition->ContainsFileSystem()) {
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

	// Before _SuggestMountFlags() below, which can put up an alert.
	uid_t owner = session_owner();
	if (owner == (uid_t)-1) {
		// Would be root-owned; Tracker's Mount menu still works.
		return false;
	}

	uint32 mountFlags;
	if (!fInitialRescan || fAskFlags) {
		// Ask the user about mount flags if this is not the
		// initial scan.
		fMounter->_MountPartition(partition, owner, false);
		return false;
	} else {
		BString mountFlagsKey(path.Path());
		mountFlagsKey << kMountFlagsKeyExtension;
		if (fPrevious.FindInt32(mountFlagsKey.String(),
				(int32*)&mountFlags) < B_OK) {
			mountFlags = 0;
		}
	}

	if (partition->Mount(NULL, mountFlags, NULL, owner) != B_OK) {
		// TODO: Error to syslog
	}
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

	uid_t owner = session_owner();
	if (owner == (uid_t)-1)
		return;

	uint32 mountFlags = fArchived.GetUInt32("mountFlags", 0);
	BPartition* partition = fDevices.PartitionWithID(fBestID);
	if (partition != NULL)
		partition->Mount(NULL, mountFlags, NULL, owner);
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
	fEjectWhenUnmounting(true)
{
	set_thread_priority(Thread(), B_LOW_PRIORITY);

	// Reachable from every session namespace.
	BMessenger self(this);
	_kern_port_set_visible(BMessenger::Private(self).Port(), 1);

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
			_MountVolume(message);
			break;

		case kUnmountVolume:
			_UnmountAndEjectVolume(message);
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
			if (message->FindInt32("event", &event) != B_OK
				|| (event != B_DEVICE_MEDIA_CHANGED
					&& event != B_DEVICE_ADDED))
				break;

			partition_id deviceID;
			if (message->FindUInt64("id", (uint64*)&deviceID) != B_OK)
				break;

			_MountVolumes(kNoVolumes, fRemovableMode, false, deviceID);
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
	// Kernel-attested uid, stamped by nexus on the originally-delivered
	// message. (uid_t)-1 means it never crossed a port, so reject rather
	// than mount as unowned/root-owned.
	uid_t owner = message->SenderUid();
	if (owner == (uid_t)-1) {
		_NotifyMountError(B_TRANSLATE("volume"), B_PERMISSION_DENIED);
		return;
	}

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

	_MountPartition(partition, owner, true);
}


void
AutoMounter::_MountPartition(BPartition* partition, uid_t owner, bool notify)
{
	uint32 mountFlags;
	if (_SuggestMountFlags(partition, &mountFlags)) {
		BMessage* reply = new BMessage(kMountFlagsReply);
		reply->AddInt64("id", partition->ID());
		reply->AddUInt32("owner", owner);
		reply->AddBool("notify", notify);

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

	_DoMount(partition, mountFlags, owner, notify);
}


void
AutoMounter::_MountFlagsReply(BMessage* message)
{
	int32 which;
	int64 rawId;
	uint32 owner;
	bool notify = false;
	if (message->FindInt32("which", &which) != B_OK
		|| message->FindInt64("id", &rawId) != B_OK
		|| message->FindUInt32("owner", &owner) != B_OK) {
		return;
	}
	message->FindBool("notify", &notify);

	if (which == 1)
		return;

	BDiskDeviceRoster roster;
	BPartition* partition;
	BDiskDevice device;
	status_t status = roster.GetPartitionWithID((partition_id)rawId, &device,
		&partition);
	if (status != B_OK) {
		if (notify)
			_NotifyMountError(B_TRANSLATE("volume"), status);
		return;
	}
	if (partition->IsMounted())
		return;

	_DoMount(partition, which == 2 ? B_MOUNT_READ_ONLY : 0, (uid_t)owner,
		notify);
}


void
AutoMounter::_DoMount(BPartition* partition, uint32 mountFlags, uid_t owner,
	bool notify)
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

	status_t status = partition->Mount(NULL, mountFlags, NULL, owner);
	if (status < B_OK && notify)
		_NotifyMountError(volumeName.String(), status);
}


/*static*/ void
AutoMounter::_NotifyMountError(const char* volumeName, status_t status)
{
	// mount_server has no app_server connection, so route failures through
	// notification_server instead of a BAlert.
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


void
AutoMounter::_SendUnmountReply(BMessage* request, status_t error,
	const char* name, const char* mountPoint)
{
	// mount_server has no app_server connection, so the requester
	// (Tracker, DriveSetup) asks the user about a busy volume.
	BMessage reply(kUnmountVolumeReply);
	reply.AddInt32("error", error);
	if (name != NULL && name[0] != '\0')
		reply.AddString("name", name);
	if (mountPoint != NULL && mountPoint[0] != '\0')
		reply.AddString("mountPoint", mountPoint);

	// echo the correlation fields so the requester can retry with force
	int64 rawId;
	if (request->FindInt64("id", &rawId) == B_OK)
		reply.AddInt64("id", rawId);
	int64 rawDevice;
	if (request->FindInt64("device_id", &rawDevice) == B_OK)
		reply.AddInt64("device_id", rawDevice);

	if (error == B_BUSY)
		_AppendBusyProcesses(mountPoint, &reply);

	request->SendReply(&reply);
}


static bool
_PathUnderMount(const char* path, const char* mountPoint)
{
	if (path == NULL || mountPoint == NULL || mountPoint[0] == '\0')
		return false;

	size_t length = strlen(mountPoint);
	while (length > 1 && mountPoint[length - 1] == '/')
		length--;

	if (strncmp(path, mountPoint, length) != 0)
		return false;

	return path[length] == '\0' || path[length] == '/';
}


void
AutoMounter::_AppendBusyProcesses(const char* mountPoint, BMessage* reply)
{
	// cheap scan: cwd, root and open fds. Runs as root, so every
	// process is readable; maps are skipped to keep this bounded.
	if (mountPoint == NULL || mountPoint[0] == '\0')
		return;

	DIR* dir = opendir("/proc");
	if (dir == NULL)
		return;

	char path[PATH_MAX];
	char target[PATH_MAX];

	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (entry->d_name[0] < '1' || entry->d_name[0] > '9')
			continue;

		pid_t pid = (pid_t)atoi(entry->d_name);
		bool busy = false;

		snprintf(path, sizeof(path), "/proc/%d/cwd", pid);
		ssize_t length = readlink(path, target, sizeof(target) - 1);
		if (length > 0) {
			target[length] = '\0';
			if (_PathUnderMount(target, mountPoint))
				busy = true;
		}

		if (!busy) {
			snprintf(path, sizeof(path), "/proc/%d/root", pid);
			length = readlink(path, target, sizeof(target) - 1);
			if (length > 0) {
				target[length] = '\0';
				if (_PathUnderMount(target, mountPoint))
					busy = true;
			}
		}

		if (!busy) {
			snprintf(path, sizeof(path), "/proc/%d/fd", pid);
			DIR* fdDir = opendir(path);
			if (fdDir != NULL) {
				struct dirent* fdEntry;
				while (!busy
					&& (fdEntry = readdir(fdDir)) != NULL) {
					if (fdEntry->d_name[0] < '0'
						|| fdEntry->d_name[0] > '9')
						continue;

					snprintf(path, sizeof(path),
						"/proc/%d/fd/%s", pid, fdEntry->d_name);
					length = readlink(path, target,
						sizeof(target) - 1);
					if (length > 0) {
						target[length] = '\0';
						if (_PathUnderMount(target,
								mountPoint))
							busy = true;
					}
				}
				closedir(fdDir);
			}
		}

		if (!busy)
			continue;

		char name[64];
		name[0] = '\0';
		snprintf(path, sizeof(path), "/proc/%d/comm", pid);
		int fd = open(path, O_RDONLY);
		if (fd >= 0) {
			ssize_t readLength = read(fd, name, sizeof(name) - 1);
			close(fd);
			if (readLength > 0) {
				name[readLength] = '\0';
				char* newline = strchr(name, '\n');
				if (newline != NULL)
					*newline = '\0';
			}
		}
		if (name[0] == '\0')
			snprintf(name, sizeof(name), "pid %d", pid);

		BString line;
		line.SetToFormat("%d: %s", pid, name);
		reply->AddString("busyProcesses", line.String());
	}

	closedir(dir);
}


status_t
AutoMounter::_UnmountAndEjectVolume(BPartition* partition, BPath& mountPoint,
	uint32 unmountFlags)
{
	status_t status;
	if (partition != NULL)
		status = partition->Unmount(unmountFlags);
	else
		status = fs_unmount_volume(mountPoint.Path(), unmountFlags);

	if (status != B_OK)
		return status;

	BDiskDevice* device = partition != NULL ? partition->Device() : NULL;
	if (fEjectWhenUnmounting && device != NULL) {
		// eject device if it doesn't have any mounted partitions left
		class IsMountedVisitor : public BDiskDeviceVisitor {
		public:
			IsMountedVisitor()
				:
				fHasMounted(false)
			{
			}

			virtual bool Visit(BDiskDevice* device)
			{
				return Visit(device, 0);
			}

			virtual bool Visit(BPartition* partition, int32 level)
			{
				if (partition->IsMounted()) {
					fHasMounted = true;
					return true;
				}

				return false;
			}

			bool HasMountedPartitions() const
			{
				return fHasMounted;
			}

		private:
			bool	fHasMounted;
		} visitor;

		device->VisitEachDescendant(&visitor);

		if (!visitor.HasMountedPartitions())
			device->Eject();
	}

	// only remove mount points that BPartition::Mount() created
	if (dev_for_path(mountPoint.Path()) == dev_for_path("/")) {
		BPath markerPath(mountPoint.Path(), kAutoCreatedMarker);
		if (markerPath.InitCheck() == B_OK
			&& BEntry(markerPath.Path()).Exists()) {
			rmdir(markerPath.Path());
			rmdir(mountPoint.Path());
		}
	}

	return B_OK;
}


void
AutoMounter::_UnmountAndEjectVolume(BMessage* message)
{
	// See _MountVolume(): "id" is an Int64 partition_id; FindInt64()
	// needs an exact int64*, so read into a local then narrow.
	BDiskDevice deviceStorage;
	BPartition* partition = NULL;
	BPath path;
	BString name;
	status_t status = B_BAD_VALUE;

	int64 rawId;
	if (message->FindInt64("id", &rawId) == B_OK) {
		partition_id id = (partition_id)rawId;
		BDiskDeviceRoster roster;
		status = roster.GetPartitionWithID(id, &deviceStorage, &partition);
		if (status == B_OK)
			status = partition->GetMountPoint(&path);
		if (status == B_OK) {
			name = partition->ContentName();
			if (name.IsEmpty())
				name = partition->Name();
		}
	} else {
		// see if we got a dev_t; Tracker posts device_id as Int64
		int64 rawDevice;
		if (message->FindInt64("device_id", &rawDevice) == B_OK) {
			dev_t device = (dev_t)rawDevice;
			BVolume volume(device);
			status = volume.InitCheck();

			char volumeName[B_FILE_NAME_LENGTH];
			if (status == B_OK)
				status = volume.GetName(volumeName);
			if (status == B_OK)
				name = volumeName;
			else
				name.SetToFormat("device:%lld", (long long)device);

			if (status == B_OK) {
				BDirectory mountPoint;
				status = volume.GetRootDirectory(&mountPoint);
				if (status == B_OK)
					status = path.SetTo(&mountPoint, ".");
			}
		}
	}

	if (status != B_OK) {
		_SendUnmountReply(message, status, name.String(), "");
		return;
	}

	if (name.IsEmpty())
		name = B_TRANSLATE("volume");

	// Kernel-attested sender: root, the session owner and whoever owns the
	// mounted volume may unmount it, and the boot volume is never unmounted.
	uid_t sender = message->SenderUid();
	struct stat mountStat;
	bool known = stat(path.Path(), &mountStat) == 0;
	bool allowed = sender != (uid_t)-1
		&& (sender == 0 || sender == session_owner()
			|| (known && mountStat.st_uid == sender));
	if (!allowed) {
		_SendUnmountReply(message, B_PERMISSION_DENIED, name.String(), "");
		return;
	}
	if (dev_for_path(path.Path()) == dev_for_path("/")) {
		_SendUnmountReply(message, B_NOT_ALLOWED, name.String(), "");
		return;
	}

	// Force only on requester's say-so: mount_server cannot ask.
	bool force = false;
	message->FindBool("force", &force);

	status = _UnmountAndEjectVolume(partition, path,
		force ? B_FORCE_UNMOUNT : 0);
	_SendUnmountReply(message, status, name.String(), path.Path());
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


