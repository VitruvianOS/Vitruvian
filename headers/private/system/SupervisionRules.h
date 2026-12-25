/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

// Pure predicates of the server restart policy, shared by janus and
// janus_session and the host test.

#ifndef _SUPERVISION_RULES_H
#define _SUPERVISION_RULES_H

#include <stdint.h>
#include <string.h>
#include <sys/wait.h>


// Burst limit for one server: at most `budget` restarts inside
// `windowUsec`, then no more for this login; the wait before each
// restart doubles up to `maxDelayUsec`.
struct RestartPolicy {
	int       budget;
	int64_t   windowUsec;
	int64_t   maxDelayUsec;
};


// comm is capped at 15 chars; a longer fan-out name still matches its
// truncated form.
static inline bool
comm_matches(const char* comm, const char* name)
{
	size_t len = strlen(name);
	if (len > 15)
		len = 15;
	if (strncmp(comm, name, len) != 0)
		return false;
	return comm[len] == '\0' || comm[len] == '\n';
}


// A cgroup is in the session when it is the session's own or nested
// below it; a bare uid cannot tell two logins of one user apart.
static inline bool
cgroup_in_session(const char* cgroup, const char* session)
{
	if (cgroup == NULL || session == NULL || session[0] == '\0')
		return false;

	size_t len = strlen(session);
	if (strncmp(cgroup, session, len) != 0)
		return false;
	if (cgroup[len] == '\0')
		return true;
	// The separator is either already in the session path, as in "/", or
	// the next char of the cgroup path.
	return session[len - 1] == '/' || cgroup[len] == '/';
}


// A zero exit is the logout quit dance; only deaths and error exits
// earn a supervised restart.
static inline bool
exit_warrants_restart(int status)
{
	return WIFSIGNALED(status)
		|| (WIFEXITED(status) && WEXITSTATUS(status) != 0);
}


// Inside a session a clean exit restarts too, unless the registrar has
// announced a logout or shutdown.
static inline bool
session_exit_warrants_restart(int status, bool sessionEnding)
{
	return exit_warrants_restart(status) || !sessionEnding;
}


// A zero windowStart means the window has not been opened yet.
static inline bool
restart_window_expired(int64_t now, int64_t windowStart, int64_t windowUsec)
{
	return windowStart == 0 || now - windowStart > windowUsec;
}


// attempt is the 1-based count of restarts the window has granted, so the
// first wait is a second and each one after doubles: a server that dies
// at once settles into the cap instead of spinning at a fixed interval.
static inline int64_t
restart_delay_usec(int attempt, int64_t maxDelayUsec)
{
	int64_t delay = 1000000;
	for (int i = 1; i < attempt; i++) {
		if (delay >= maxDelayUsec)
			break;
		delay *= 2;
	}
	return delay > maxDelayUsec ? maxDelayUsec : delay;
}


static inline bool
restart_within_budget(int attempt, const RestartPolicy* policy)
{
	return attempt < policy->budget;
}


#endif // _SUPERVISION_RULES_H
