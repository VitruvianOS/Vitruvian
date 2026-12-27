/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <systemd/sd-bus.h>
#include <systemd/sd-login.h>

#include <Autolock.h>
#include <Directory.h>
#include <DiskDevice.h>
#include <DiskDeviceRoster.h>
#include <DiskDeviceVisitor.h>
#include <fs_info.h>
#include <fs_volume.h>
#include <Locker.h>
#include <Looper.h>
#include <Message.h>
#include <Messenger.h>
#include <MessagePrivate.h>
#include <OS.h>
#include <Partition.h>
#include <Path.h>
#include <String.h>
#include <Volume.h>

#include <NexusNamespace.h>

#include "MountServer.h"


extern char** environ;

static const char* kMountAction = "org.vitruvian.mount";

// Disk operations run one at a time; polkit checks run in parallel.
static BLocker sOperationLock("mount operations");


// Start time of pid in clock ticks, field 22 of /proc/<pid>/stat.
static bool
process_start_time(pid_t pid, unsigned long long* _start)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/stat", pid);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	char buffer[1024];
	ssize_t length = read(fd, buffer, sizeof(buffer) - 1);
	close(fd);
	if (length <= 0)
		return false;
	buffer[length] = '\0';

	// comm may hold spaces and parentheses: count from the last ')'.
	char* field = strrchr(buffer, ')');
	if (field == NULL)
		return false;
	field++;
	for (int i = 3; i <= 22; i++) {
		while (*field == ' ')
			field++;
		if (i == 22)
			break;
		while (*field != '\0' && *field != ' ')
			field++;
	}
	return sscanf(field, "%llu", _start) == 1;
}


// Ask polkit whether the sending process may do kMountAction; the agent
// in the sender's session prompts when the policy wants a password.
static bool
sender_authorized(BMessage* message)
{
	uid_t uid = message->SenderUid();
	if (uid == 0)
		return true;
	pid_t pid = BMessage::Private(message).SenderTeam();
	unsigned long long start;
	if (uid == (uid_t)-1 || pid <= 0 || !process_start_time(pid, &start))
		return false;

	char subject[96];
	snprintf(subject, sizeof(subject), "%d,%llu,%u", pid, start,
		(unsigned)uid);
	const char* argv[] = { "pkcheck", "--action-id", kMountAction,
		"--process", subject, "--allow-user-interaction", NULL };

	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
	pid_t child;
	int error = posix_spawn(&child, "/usr/bin/pkcheck", &actions, NULL,
		(char* const*)argv, environ);
	posix_spawn_file_actions_destroy(&actions);
	if (error != 0)
		return false;

	int status;
	while (waitpid(child, &status, 0) < 0) {
		if (errno != EINTR)
			return false;
	}
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}


// Whether the logind session pid belongs to is locked. A process outside
// any session is not; an unanswered query counts as locked.
static bool
session_locked(pid_t pid)
{
	char* session = NULL;
	if (sd_pid_get_session(pid, &session) < 0)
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


static bool
path_under_mount(const char* path, const char* mountPoint)
{
	size_t length = strlen(mountPoint);
	while (length > 1 && mountPoint[length - 1] == '/')
		length--;
	if (strncmp(path, mountPoint, length) != 0)
		return false;
	return path[length] == '\0' || path[length] == '/';
}


static bool
link_under_mount(const char* link, const char* mountPoint)
{
	char target[PATH_MAX];
	ssize_t length = readlink(link, target, sizeof(target) - 1);
	if (length <= 0)
		return false;
	target[length] = '\0';
	return path_under_mount(target, mountPoint);
}


// Processes whose cwd, root or an open fd is under mountPoint, as
// "pid: name". Maps are skipped to keep the scan bounded.
static void
append_busy_processes(const char* mountPoint, BMessage* reply)
{
	if (mountPoint == NULL || mountPoint[0] == '\0')
		return;
	DIR* dir = opendir("/proc");
	if (dir == NULL)
		return;

	char path[PATH_MAX];
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (!isdigit((unsigned char)entry->d_name[0]))
			continue;
		pid_t pid = (pid_t)atoi(entry->d_name);

		snprintf(path, sizeof(path), "/proc/%d/cwd", pid);
		bool busy = link_under_mount(path, mountPoint);
		if (!busy) {
			snprintf(path, sizeof(path), "/proc/%d/root", pid);
			busy = link_under_mount(path, mountPoint);
		}
		if (!busy) {
			snprintf(path, sizeof(path), "/proc/%d/fd", pid);
			DIR* fdDir = opendir(path);
			struct dirent* fdEntry;
			while (fdDir != NULL && !busy
				&& (fdEntry = readdir(fdDir)) != NULL) {
				if (!isdigit((unsigned char)fdEntry->d_name[0]))
					continue;
				snprintf(path, sizeof(path), "/proc/%d/fd/%s", pid,
					fdEntry->d_name);
				busy = link_under_mount(path, mountPoint);
			}
			if (fdDir != NULL)
				closedir(fdDir);
		}
		if (!busy)
			continue;

		char name[64] = "";
		snprintf(path, sizeof(path), "/proc/%d/comm", pid);
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd >= 0) {
			ssize_t length = read(fd, name, sizeof(name) - 1);
			close(fd);
			name[length > 0 ? length : 0] = '\0';
			char* newline = strchr(name, '\n');
			if (newline != NULL)
				*newline = '\0';
		}
		BString line;
		if (name[0] != '\0')
			line.SetToFormat("%d: %s", pid, name);
		else
			line.SetToFormat("%d: pid %d", pid, pid);
		reply->AddString("busyProcesses", line.String());
	}
	closedir(dir);
}


static void
send_unmount_reply(BMessage* request, status_t error, const char* name,
	const char* mountPoint)
{
	BMessage reply(kUnmountVolumeReply);
	reply.AddInt32("error", error);
	if (name != NULL && name[0] != '\0')
		reply.AddString("name", name);
	if (mountPoint != NULL && mountPoint[0] != '\0')
		reply.AddString("mountPoint", mountPoint);

	int64 value;
	if (request->FindInt64("id", &value) == B_OK)
		reply.AddInt64("id", value);
	if (request->FindInt64("device_id", &value) == B_OK)
		reply.AddInt64("device_id", value);

	if (error == B_BUSY)
		append_busy_processes(mountPoint, &reply);

	request->SendReply(&reply);
}


static void
handle_mount(BMessage* message)
{
	BMessage reply(B_REPLY);
	int64 id;
	status_t status = message->FindInt64("id", &id);
	uint32 flags = message->GetUInt32("mountFlags", 0);
	uid_t owner = message->SenderUid();

	if (status == B_OK && !sender_authorized(message))
		status = B_PERMISSION_DENIED;
	// Nothing new gets mounted behind a lock screen.
	if (status == B_OK && owner != 0
		&& session_locked(BMessage::Private(message).SenderTeam()))
		status = B_NOT_ALLOWED;

	if (status == B_OK) {
		BAutolock locker(sOperationLock);
		BDiskDeviceRoster roster;
		BDiskDevice device;
		BPartition* partition;
		status = roster.GetPartitionWithID((partition_id)id, &device,
			&partition);
		if (status == B_OK && !partition->IsMounted())
			status = partition->Mount(NULL, flags, NULL, owner);
	}

	reply.AddInt32("error", status);
	message->SendReply(&reply);
}


class IsMountedVisitor : public BDiskDeviceVisitor {
public:
	IsMountedVisitor() : fHasMounted(false) {}

	virtual bool Visit(BDiskDevice* device)
	{
		return Visit(device, 0);
	}

	virtual bool Visit(BPartition* partition, int32 level)
	{
		fHasMounted = partition->IsMounted();
		return fHasMounted;
	}

	bool fHasMounted;
};


static status_t
unmount_and_eject(BPartition* partition, BPath& mountPoint, uint32 flags,
	bool eject)
{
	status_t status = partition != NULL ? partition->Unmount(flags)
		: fs_unmount_volume(mountPoint.Path(), flags);
	if (status != B_OK)
		return status;

	BDiskDevice* device = partition != NULL ? partition->Device() : NULL;
	if (eject && device != NULL) {
		IsMountedVisitor visitor;
		device->VisitEachDescendant(&visitor);
		if (!visitor.fHasMounted)
			device->Eject();
	}
	return B_OK;
}


static void
handle_unmount(BMessage* message)
{
	BAutolock locker(sOperationLock);
	BDiskDevice deviceStorage;
	BPartition* partition = NULL;
	BPath path;
	BString name;
	status_t status = B_BAD_VALUE;

	int64 value;
	if (message->FindInt64("id", &value) == B_OK) {
		BDiskDeviceRoster roster;
		status = roster.GetPartitionWithID((partition_id)value,
			&deviceStorage, &partition);
		if (status == B_OK)
			status = partition->GetMountPoint(&path);
		if (status == B_OK) {
			name = partition->ContentName();
			if (name.IsEmpty())
				name = partition->Name();
		}
	} else if (message->FindInt64("device_id", &value) == B_OK) {
		BVolume volume((dev_t)value);
		status = volume.InitCheck();
		char volumeName[B_FILE_NAME_LENGTH];
		if (status == B_OK)
			status = volume.GetName(volumeName);
		if (status == B_OK)
			name = volumeName;
		else
			name.SetToFormat("device:%lld", (long long)value);
		BDirectory root;
		if (status == B_OK)
			status = volume.GetRootDirectory(&root);
		if (status == B_OK)
			status = path.SetTo(&root, ".");
		// Through the partition when there is one, so its mount point
		// goes with it.
		if (status == B_OK && BDiskDeviceRoster().FindPartitionByVolume(
				volume, &deviceStorage, &partition) != B_OK)
			partition = NULL;
	}

	if (status != B_OK) {
		send_unmount_reply(message, status, name.String(), "");
		return;
	}
	if (name.IsEmpty())
		name = "volume";

	// The boot volume is never unmounted. Root and the volume's owner may
	// unmount it; anyone else needs polkit's say.
	if (dev_for_path(path.Path()) == dev_for_path("/")) {
		send_unmount_reply(message, B_NOT_ALLOWED, name.String(), "");
		return;
	}
	uid_t sender = message->SenderUid();
	struct stat mountStat;
	bool owned = sender != (uid_t)-1 && stat(path.Path(), &mountStat) == 0
		&& mountStat.st_uid == sender;
	if (!owned) {
		locker.Unlock();
		bool authorized = sender_authorized(message);
		locker.Lock();
		if (!authorized) {
			send_unmount_reply(message, B_PERMISSION_DENIED, name.String(),
				"");
			return;
		}
	}

	bool force = message->GetBool("force", false);
	bool eject = message->GetBool("eject", true);
	status = unmount_and_eject(partition, path, force ? B_FORCE_UNMOUNT : 0,
		eject);
	send_unmount_reply(message, status, name.String(), path.Path());
}


static status_t
request_thread(void* data)
{
	BMessage* message = (BMessage*)data;
	if (message->what == kMountVolume)
		handle_mount(message);
	else
		handle_unmount(message);
	delete message;
	return B_OK;
}


class MountDaemon : public BLooper {
public:
	MountDaemon()
		:
		BLooper(kMountServerPortName)
	{
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMountVolume:
			case kUnmountVolume:
			{
				// A polkit prompt can wait on the user for long.
				DetachCurrentMessage();
				thread_id thread = spawn_thread(request_thread,
					"mount request", B_NORMAL_PRIORITY, message);
				if (thread < 0 || resume_thread(thread) != B_OK) {
					BMessage reply(B_REPLY);
					reply.AddInt32("error", B_NO_MORE_THREADS);
					message->SendReply(&reply);
					delete message;
				}
				break;
			}

			default:
				BLooper::MessageReceived(message);
				break;
		}
	}
};


int
main()
{
	MountDaemon* daemon = new MountDaemon;
	thread_id thread = daemon->Run();
	if (thread < 0)
		return 1;
	// Sessions reach it by name; cells below them do not.
	_kern_port_set_visible(find_port(kMountServerPortName), 1);
	// Watching keeps libroot's view of what is mounted current; the
	// events themselves are ignored.
	BDiskDeviceRoster().StartWatching(BMessenger(daemon),
		B_DEVICE_REQUEST_MOUNTING);

	status_t result;
	wait_for_thread(thread, &result);
	return 0;
}
