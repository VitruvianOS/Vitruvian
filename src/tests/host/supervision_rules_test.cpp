// Copyright 2026, Dario Casalinuovo. All rights reserved.

// Host test of the server restart predicates in SupervisionRules.h. From the
// tree root:
//   g++ -std=c++11 -Wall -Iheaders/private/system -o supervision_rules_test src/tests/host/supervision_rules_test.cpp
//   ./supervision_rules_test

#include <stdio.h>

#include <SupervisionRules.h>


static int sFailures = 0;

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			printf("FAIL line %d: %s\n", __LINE__, #cond); \
			sFailures++; \
		} \
	} while (0)


int
main()
{
	// comm is capped at 15 chars
	CHECK(comm_matches("Deskbar", "Deskbar"));
	CHECK(comm_matches("Deskbar\n", "Deskbar"));
	CHECK(!comm_matches("Deskbar2", "Deskbar"));
	CHECK(!comm_matches("Desk", "Deskbar"));
	CHECK(comm_matches("notification_se", "notification_server"));
	CHECK(!comm_matches("notification_sx", "notification_server"));

	// cgroups
	CHECK(cgroup_in_session("/a/s1", "/a/s1"));
	CHECK(cgroup_in_session("/a/s1/app", "/a/s1"));
	CHECK(!cgroup_in_session("/a/s10", "/a/s1"));
	CHECK(!cgroup_in_session("/a/s2", "/a/s1"));
	CHECK(cgroup_in_session("/a", "/"));
	CHECK(!cgroup_in_session(NULL, "/a"));
	CHECK(!cgroup_in_session("/a", ""));

	// exit status: signals and error exits restart, a clean exit does not
	CHECK(!exit_warrants_restart(0));
	CHECK(exit_warrants_restart(255 << 8));
	CHECK(exit_warrants_restart(1 << 8));
	CHECK(exit_warrants_restart(SIGSEGV));
	CHECK(exit_warrants_restart(SIGKILL));
	CHECK(session_exit_warrants_restart(0, false));
	CHECK(!session_exit_warrants_restart(0, true));
	CHECK(session_exit_warrants_restart(SIGSEGV, true));

	// window
	CHECK(restart_window_expired(100, 0, 30));
	CHECK(!restart_window_expired(100, 90, 30));
	CHECK(!restart_window_expired(120, 90, 30));
	CHECK(restart_window_expired(121, 90, 30));

	// backoff doubles up to the cap
	const int64_t cap = 8000000;
	CHECK(restart_delay_usec(1, cap) == 1000000);
	CHECK(restart_delay_usec(2, cap) == 2000000);
	CHECK(restart_delay_usec(3, cap) == 4000000);
	CHECK(restart_delay_usec(4, cap) == 8000000);
	CHECK(restart_delay_usec(20, cap) == cap);
	CHECK(restart_delay_usec(3, 3000000) == 3000000);

	// budget of five restarts
	RestartPolicy policy = { 5, 30000000, cap };
	CHECK(restart_within_budget(0, &policy));
	CHECK(restart_within_budget(4, &policy));
	CHECK(!restart_within_budget(5, &policy));

	if (sFailures == 0)
		printf("supervision_rules_test: all passed\n");
	return sFailures == 0 ? 0 : 1;
}
