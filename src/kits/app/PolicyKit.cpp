/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include <PolicyKit.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <systemd/sd-bus.h>

#include <Message.h>
#include <MessagePrivate.h>


namespace BPrivate {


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


PolicySubject::PolicySubject()
	:
	fTeam(-1),
	fUid((uid_t)-1),
	fStartTime(0)
{
}


/*static*/ status_t
PolicySubject::FromMessage(const BMessage* message, PolicySubject* subject)
{
	if (message == NULL || subject == NULL)
		return B_BAD_VALUE;

	BMessage* mutableMessage = const_cast<BMessage*>(message);
	pid_t team = BMessage::Private(mutableMessage).SenderTeam();
	uid_t uid = message->SenderUid();
	uint64 start;
	if (uid == (uid_t)-1 || team <= 0 || !process_start_time(team, &start))
		return B_ENTRY_NOT_FOUND;

	subject->fTeam = team;
	subject->fUid = uid;
	subject->fStartTime = start;
	return B_OK;
}


/*static*/ status_t
PolicyAuthority::Check(const PolicySubject& subject, const char* actionId,
	bool allowInteraction)
{
	if (actionId == NULL || subject.Team() <= 0)
		return B_BAD_VALUE;

	sd_bus* bus = NULL;
	int result = sd_bus_open_system(&bus);
	if (result < 0)
		return result == -ENOMEM ? B_NO_MEMORY : B_ERROR;

	sd_bus_message* call = NULL;
	sd_bus_message* reply = NULL;
	sd_bus_error error = SD_BUS_ERROR_NULL;
	status_t status = B_ERROR;
	int authorized = 0;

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
			(uint32_t)subject.Team());
	}
	if (result >= 0) {
		result = sd_bus_message_append(call, "{sv}", "start-time", "t",
			(uint64_t)subject.StartTime());
	}
	if (result >= 0) {
		result = sd_bus_message_append(call, "{sv}", "uid", "i",
			(int32_t)subject.Uid());
	}
	if (result >= 0)
		result = sd_bus_message_close_container(call);
	if (result >= 0)
		result = sd_bus_message_close_container(call);
	if (result < 0)
		goto out;

	// Action, no details, flags, no cancellation id.
	result = sd_bus_message_append(call, "s", actionId);
	if (result >= 0)
		result = sd_bus_message_append(call, "a{ss}", 0);
	if (result >= 0) {
		result = sd_bus_message_append(call, "us",
			allowInteraction ? kAllowUserInteraction : 0U, "");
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
	sd_bus_error_free(&error);
	sd_bus_message_unref(call);
	sd_bus_message_unref(reply);
	sd_bus_unref(bus);
	return status;
}


}	// namespace BPrivate
