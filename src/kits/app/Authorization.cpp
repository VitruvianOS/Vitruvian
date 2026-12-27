/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include <Authorization.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <new>
#include <string.h>
#include <unistd.h>

#include <systemd/sd-bus.h>
#include <systemd/sd-login.h>

#include <Message.h>
#include <OS.h>
#include <MessagePrivate.h>
#include <NexusNamespace.h>
#include <syscalls.h>


static const bigtime_t kCheckTimeout = 120 * 1000000LL;
static const uint32 kAllowUserInteraction = 1;


// Start time of pid in clock ticks, field 22 of /proc/<pid>/stat.
static bool
process_start_time(pid_t pid, uint64* _start)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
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
	unsigned long long start;
	if (sscanf(field, "%llu", &start) != 1)
		return false;
	*_start = start;
	return true;
}


static status_t
call_authority(pid_t team, uid_t uid, uint64 startTime,
	const char* actionId, bool allowInteraction)
{
	sd_bus* bus = NULL;
	int result = sd_bus_open_system(&bus);
	if (result < 0)
		return result == -ENOMEM ? B_NO_MEMORY : B_ERROR;

	sd_bus_message* call = NULL;
	sd_bus_message* reply = NULL;
	sd_bus_error error = SD_BUS_ERROR_NULL;
	status_t status = B_ERROR;
	int authorized = 0;
	char cancellationId[64];
	static int32 sCounter = 0;
	snprintf(cancellationId, sizeof(cancellationId), "vos-%d-%d-%d",
		(int)getpid(), (int)atomic_add(&sCounter, 1), (int)team);

	result = sd_bus_message_new_method_call(bus, &call,
		"org.freedesktop.PolicyKit1", "/org/freedesktop/PolicyKit1/Authority",
		"org.freedesktop.PolicyKit1.Authority", "CheckAuthorization");
	if (result < 0)
		goto out;

	// Subject: ("unix-process", {pid, start-time, uid}).
	result = sd_bus_message_open_container(call, 'r', "sa{sv}");
	if (result >= 0)
		result = sd_bus_message_append(call, "s", "unix-process");
	if (result >= 0)
		result = sd_bus_message_open_container(call, 'a', "{sv}");
	if (result >= 0) {
		result = sd_bus_message_append(call, "{sv}", "pid", "u",
			(uint32_t)team);
	}
	if (result >= 0) {
		result = sd_bus_message_append(call, "{sv}", "start-time", "t",
			(uint64_t)startTime);
	}
	if (result >= 0) {
		result = sd_bus_message_append(call, "{sv}", "uid", "i",
			(int32_t)uid);
	}
	if (result >= 0)
		result = sd_bus_message_close_container(call);
	if (result >= 0)
		result = sd_bus_message_close_container(call);
	if (result < 0)
		goto out;

	// Action, no details, flags, cancellation id.
	result = sd_bus_message_append(call, "s", actionId);
	if (result >= 0)
		result = sd_bus_message_append(call, "a{ss}", 0);
	if (result >= 0) {
		result = sd_bus_message_append(call, "us",
			allowInteraction ? kAllowUserInteraction : 0U, cancellationId);
	}
	if (result < 0)
		goto out;

	result = sd_bus_call(bus, call, kCheckTimeout, &error, &reply);
	if (result < 0)
		goto out;

	// Result: (is_authorized, is_challenge, details).
	result = sd_bus_message_enter_container(reply, 'r', "bba{ss}");
	if (result >= 0)
		result = sd_bus_message_read(reply, "b", &authorized);
	if (result < 0)
		goto out;
	status = authorized != 0 ? B_OK : B_NOT_ALLOWED;

out:
	if (status == B_ERROR && result == -ENOMEM)
		status = B_NO_MEMORY;
	else if (status == B_ERROR && result == -ETIMEDOUT) {
		status = B_TIMED_OUT;
		// Drop the pending question so no stale prompt stays open.
		sd_bus_call_method(bus, "org.freedesktop.PolicyKit1",
			"/org/freedesktop/PolicyKit1/Authority",
			"org.freedesktop.PolicyKit1.Authority",
			"CancelCheckAuthorization", NULL, NULL, "s", cancellationId);
	}
	sd_bus_error_free(&error);
	sd_bus_message_unref(call);
	sd_bus_message_unref(reply);
	sd_bus_unref(bus);
	return status;
}


static bool
start_time_matches(pid_t pid, uint64 startTime)
{
	uint64 start;
	return process_start_time(pid, &start) && start == startTime;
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


// Whether pid sits in a nexus namespace below its logind session's: a
// cell must not borrow the session's rights. Root in the root namespace is
// exempt, a process outside any session is not affected, and a failed
// lookup counts as below.
static bool
below_session_namespace(pid_t pid, uid_t uid)
{
	char* session = NULL;
	if (sd_pid_get_session(pid, &session) < 0)
		return false;
	pid_t leader = 0;
	int result = sd_session_get_leader(session, &leader);
	free(session);
	if (result < 0)
		return true;

	nexus_ns_info subject;
	nexus_ns_info owner;
	if (_kern_ns_team_info(pid, &subject) != B_OK)
		return true;
	if (uid == 0 && subject.ns_id == 0)
		return false;
	if (_kern_ns_team_info(leader, &owner) != B_OK)
		return true;
	// The leader stays in the namespace above the one its apps run in.
	return subject.ns_id != owner.ns_id && subject.parent_ns != owner.ns_id;
}


// A zero serial means none was recorded and only the start time pins the
// team.
static bool
serial_matches(pid_t team, uint64 serial)
{
	if (serial == 0)
		return true;
	nexus_ns_info info;
	return _kern_ns_team_info(team, &info) == B_OK && info.serial == serial;
}


static status_t
check_authorization(pid_t team, uid_t uid, uint64 startTime, uint64 serial,
	const char* actionId, bool allowInteraction)
{
	if (below_session_namespace(team, uid) || session_locked(team))
		return B_NOT_ALLOWED;
	if (!start_time_matches(team, startTime) || !serial_matches(team, serial))
		return B_NOT_ALLOWED;

	status_t status = call_authority(team, uid, startTime, actionId,
		allowInteraction);

	// The pid may have been reused while the user was prompted.
	if (status == B_OK && (!start_time_matches(team, startTime)
			|| !serial_matches(team, serial))) {
		return B_NOT_ALLOWED;
	}
	return status;
}


//	#pragma mark - BAuthorization


struct AsyncCheck {
	BString		action;
	pid_t		team;
	uid_t		uid;
	uint64		startTime;
	uint64		serial;
	bool		interactive;
	BMessenger	replyTo;
	uint32		what;
};


static int32
async_check_thread(void* data)
{
	AsyncCheck* check = (AsyncCheck*)data;
	status_t result = check_authorization(check->team, check->uid,
		check->startTime, check->serial, check->action.String(), check->interactive);

	BMessage reply(check->what);
	reply.AddString("be:action", check->action.String());
	reply.AddInt32("be:result", result);
	check->replyTo.SendMessage(&reply);
	delete check;
	return 0;
}


BAuthorization::BAuthorization(const char* action)
	:
	fAction(action),
	fTeam(-1),
	fUid((uid_t)-1),
	fStartTime(0),
	fSerial(0),
	fInitStatus(action != NULL && action[0] != '\0' ? B_OK : B_BAD_VALUE)
{
	memset(_reserved, 0, sizeof(_reserved));
}


BAuthorization::~BAuthorization()
{
}


status_t
BAuthorization::InitCheck() const
{
	return fInitStatus;
}


const char*
BAuthorization::Action() const
{
	return fAction.String();
}


status_t
BAuthorization::SetSubject(const BMessage* request)
{
	if (fInitStatus != B_OK)
		return fInitStatus;
	if (request == NULL)
		return B_BAD_VALUE;

	pid_t team = BMessage::Private(const_cast<BMessage*>(request))
		.SenderTeam();
	uid_t uid = request->SenderUid();
	uint64 start;
	if (uid == (uid_t)-1 || team <= 0 || !process_start_time(team, &start))
		return B_ENTRY_NOT_FOUND;

	uint64 serial = BMessage::Private(const_cast<BMessage*>(request))
		.SenderSerial();
	if (!serial_matches(team, serial))
		return B_NOT_ALLOWED;

	fTeam = team;
	fUid = uid;
	fStartTime = start;
	fSerial = serial;
	return B_OK;
}


status_t
BAuthorization::Check(bool interactive)
{
	if (fInitStatus != B_OK)
		return fInitStatus;
	if (fTeam <= 0)
		return B_NO_INIT;

	return check_authorization(fTeam, fUid, fStartTime, fSerial,
		fAction.String(),
		interactive);
}


status_t
BAuthorization::CheckAsync(BMessenger replyTo, uint32 what, bool interactive)
{
	if (fInitStatus != B_OK)
		return fInitStatus;
	if (fTeam <= 0)
		return B_NO_INIT;

	AsyncCheck* check = new(std::nothrow) AsyncCheck;
	if (check == NULL)
		return B_NO_MEMORY;
	check->action = fAction;
	check->team = fTeam;
	check->uid = fUid;
	check->startTime = fStartTime;
	check->serial = fSerial;
	check->interactive = interactive;
	check->replyTo = replyTo;
	check->what = what;

	thread_id thread = spawn_thread(async_check_thread, "authorization check",
		B_NORMAL_PRIORITY, check);
	if (thread < 0) {
		delete check;
		return thread;
	}
	status_t status = resume_thread(thread);
	if (status != B_OK) {
		kill_thread(thread);
		delete check;
	}
	return status;
}


/*static*/ status_t
BAuthorization::CheckSelf(const char* action, bool interactive)
{
	if (action == NULL || action[0] == '\0')
		return B_BAD_VALUE;

	pid_t team = getpid();
	uint64 start;
	if (!process_start_time(team, &start))
		return B_ENTRY_NOT_FOUND;
	return check_authorization(team, getuid(), start, 0, action,
		interactive);
}


void BAuthorization::_ReservedAuthorization1() {}
void BAuthorization::_ReservedAuthorization2() {}
void BAuthorization::_ReservedAuthorization3() {}
void BAuthorization::_ReservedAuthorization4() {}
