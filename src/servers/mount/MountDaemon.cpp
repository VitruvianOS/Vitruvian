/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pwd.h>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>


#include <Authorization.h>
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


using namespace BPrivate;

static const char* kMountAction = "org.vitruvian.mount";

// Disk operations run one at a time; polkit checks run in parallel.
static BLocker sOperationLock("mount operations");


enum {
	kAuthUnknown = 0,
	kAuthGranted,
	kAuthDenied
};

enum {
	kAuthResult = 'mAuR',
	kAuthNeeded = 'mAuN'
};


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
handle_mount(BMessage* message, int authState)
{
	BMessage reply(B_REPLY);
	int64 id;
	status_t status = message->FindInt64("id", &id);
	uint32 flags = message->GetUInt32("mountFlags", 0);
	uid_t owner = message->SenderUid();

	if (status == B_OK && authState != kAuthGranted)
		status = B_PERMISSION_DENIED;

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


// Returns true when the request needs the policy authority's say first;
// the caller asks and runs it again with the answer.
static bool
handle_unmount(BMessage* message, int authState)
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
		return false;
	}
	if (name.IsEmpty())
		name = "volume";

	// The boot volume is never unmounted. Root and the user a volume
	// is mounted for may unmount it; anyone else needs polkit's say.
	if (dev_for_path(path.Path()) == dev_for_path("/")) {
		send_unmount_reply(message, B_NOT_ALLOWED, name.String(), "");
		return false;
	}
	// Volumes below /media/<user>/ may be unmounted by that user.
	uid_t sender = message->SenderUid();
	bool owned = false;
	if (sender != (uid_t)-1) {
		struct passwd* pw = getpwuid(sender);
		if (pw != NULL && pw->pw_name[0] != '\0') {
			BString prefix;
			prefix.SetToFormat("/media/%s/", pw->pw_name);
			owned = strncmp(path.Path(), prefix.String(),
				prefix.Length()) == 0;
		}
	}
	if (!owned && message->SenderUid() != 0) {
		if (authState == kAuthUnknown)
			return true;
		if (authState != kAuthGranted) {
			send_unmount_reply(message, B_PERMISSION_DENIED, name.String(),
				"");
			return false;
		}
	}

	bool force = message->GetBool("force", false);
	bool eject = message->GetBool("eject", true);
	status = unmount_and_eject(partition, path, force ? B_FORCE_UNMOUNT : 0,
		eject);
	send_unmount_reply(message, status, name.String(), path.Path());
	return false;
}


static const int32 kMaxRequests = 8;
// Requests between arrival and their reply.
static int32 sRequestsInFlight = 0;


struct RequestJob {
	BMessage*	message;
	int			authState;
	BMessenger	daemon;
};


static status_t
request_thread(void* data)
{
	RequestJob* job = (RequestJob*)data;
	BMessage* message = job->message;
	bool done = true;
	if (message->what == kMountVolume)
		handle_mount(message, job->authState);
	else if (handle_unmount(message, job->authState)) {
		// Hand it back to the looper to ask the authority.
		BMessage needed(kAuthNeeded);
		needed.AddPointer("request", message);
		done = job->daemon.SendMessage(&needed) != B_OK;
		if (done) {
			BMessage reply(B_REPLY);
			reply.AddInt32("error", B_ERROR);
			message->SendReply(&reply);
		}
	}
	if (done) {
		delete message;
		atomic_add(&sRequestsInFlight, -1);
	}
	delete job;
	return B_OK;
}


static void
start_job(BMessage* message, int authState, BMessenger daemon)
{
	RequestJob* job = new(std::nothrow) RequestJob;
	thread_id thread = B_NO_MEMORY;
	if (job != NULL) {
		job->message = message;
		job->authState = authState;
		job->daemon = daemon;
		thread = spawn_thread(request_thread, "mount request",
			B_NORMAL_PRIORITY, job);
		if (thread >= 0 && resume_thread(thread) != B_OK) {
			kill_thread(thread);
			thread = B_NO_MORE_THREADS;
		}
	}
	if (thread < 0) {
		atomic_add(&sRequestsInFlight, -1);
		BMessage reply(B_REPLY);
		reply.AddInt32("error", B_NO_MORE_THREADS);
		message->SendReply(&reply);
		delete message;
		delete job;
	}
}


// Receives the authority's answer for one detached request.
class PendingRequest : public BHandler {
public:
	PendingRequest(BMessage* message, BMessenger daemon)
		:
		BHandler("pending request"),
		fMessage(message),
		fDaemon(daemon),
		fAuthorization(kMountAction)
	{
	}

	// Asks the authority; false when the request cannot be checked.
	bool Start()
	{
		if (fAuthorization.SetSubject(fMessage) != B_OK)
			return false;
		return fAuthorization.CheckAsync(BMessenger(this, Looper()),
			kAuthResult, true) == B_OK;
	}

	virtual void MessageReceived(BMessage* message)
	{
		if (message->what != kAuthResult) {
			BHandler::MessageReceived(message);
			return;
		}
		status_t result = message->GetInt32("be:result", B_ERROR);
		BMessage* request = fMessage;
		BMessenger daemon = fDaemon;
		Looper()->RemoveHandler(this);
		delete this;
		start_job(request, result == B_OK ? kAuthGranted : kAuthDenied,
			daemon);
	}

	BMessage* Request() const { return fMessage; }

private:
	BMessage*		fMessage;
	BMessenger		fDaemon;
	BAuthorization	fAuthorization;
};


class MountDaemon : public BLooper {
public:
	MountDaemon()
		:
		BLooper(kMountServerPortName)
	{
	}

	virtual void MessageReceived(BMessage* message)
	{
		if ((message->what == kMountVolume || message->what == kUnmountVolume)
				&& atomic_add(&sRequestsInFlight, 1) >= kMaxRequests) {
			atomic_add(&sRequestsInFlight, -1);
			BMessage reply(message->what == kMountVolume
				? (uint32)B_REPLY : (uint32)kUnmountVolumeReply);
			reply.AddInt32("error", B_BUSY);
			message->SendReply(&reply);
			return;
		}

		switch (message->what) {
			case kMountVolume:
				// A prompt can wait on the user for long: the request is
				// detached and answered when the result arrives.
				DetachCurrentMessage();
				if (message->SenderUid() == 0)
					start_job(message, kAuthGranted, BMessenger(this));
				else
					_Authorize(message);
				break;

			case kUnmountVolume:
				DetachCurrentMessage();
				start_job(message, kAuthUnknown, BMessenger(this));
				break;

			case kAuthNeeded:
			{
				BMessage* request = NULL;
				if (message->FindPointer("request", (void**)&request) == B_OK)
					_Authorize(request);
				break;
			}

			default:
				BLooper::MessageReceived(message);
				break;
		}
	}

private:
	void _Authorize(BMessage* request)
	{
		PendingRequest* pending = new(std::nothrow) PendingRequest(request,
			BMessenger(this));
		if (pending == NULL) {
			start_job(request, kAuthDenied, BMessenger(this));
			return;
		}
		AddHandler(pending);
		if (!pending->Start()) {
			RemoveHandler(pending);
			delete pending;
			start_job(request, kAuthDenied, BMessenger(this));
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
