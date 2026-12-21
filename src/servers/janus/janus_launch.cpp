/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the GPL License.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <OS.h>
#include <kernel/util/KMessage.h>

#include <LaunchDaemonDefs.h>


int
main(int argc, char** argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: janus_launch <server-name>\n");
		return 1;
	}

	const char* name = argv[1];

	// janus_session sets JANUS_LAUNCH_PORT_NAME so its own fan-out targets
	// its local launch port instead of the supervisor's well-known one.
	const char* portName = getenv("JANUS_LAUNCH_PORT_NAME");
	if (portName == NULL || *portName == '\0')
		portName = B_LAUNCH_DAEMON_PORT_NAME;

	port_id launchPort = -1;
	for (int waited = 0; waited < 10000; waited += 50) {
		launchPort = find_port(portName);
		if (launchPort >= 0)
			break;
		snooze(50000);
	}
	if (launchPort < 0) {
		fprintf(stderr, "janus_launch: launch daemon port not found"
			" (is janus running?)\n");
		return 1;
	}

	BPrivate::KMessage request(BPrivate::B_LAUNCH_JOB);
	request.AddString("name", name);

	// B_BUSY means "no session yet" or "its display server is not up":
	// the daemon has the job, it just cannot run it this instant.
	BPrivate::KMessage reply;
	status_t err = B_OK;
	for (int attempt = 0; attempt < 150; attempt++) {
		reply.Unset();
		err = request.SendTo(launchPort, -1, &reply,
			5000000LL, 15000000LL, getpid());
		if (err != B_OK)
			break;
		if ((int32)reply.What() != B_BUSY)
			break;
		snooze(200000);
	}

	if (err != B_OK) {
		fprintf(stderr, "janus_launch: SendTo failed for %s: %s\n",
			name, strerror(-err));
		return 1;
	}

	if ((int32)reply.What() == B_BUSY) {
		fprintf(stderr, "janus_launch: no session ready for %s\n", name);
		return 1;
	}

	if ((int32)reply.What() != B_OK) {
		fprintf(stderr, "janus_launch: janus returned error for %s\n", name);
		return 1;
	}

	int32 pid = -1;
	reply.FindInt32("pid", &pid);
	if (pid <= 0) {
		fprintf(stderr, "janus_launch: no pid in reply for %s\n", name);
		return 1;
	}

	mkdir("/run/vos", 0755);
	char pidpath[128];
	snprintf(pidpath, sizeof(pidpath), "/run/vos/%s.pid", name);
	FILE* f = fopen(pidpath, "w");
	if (f == NULL) {
		fprintf(stderr, "janus_launch: could not write %s: %s\n",
			pidpath, strerror(errno));
		return 1;
	}
	fprintf(f, "%d\n", (int)pid);
	fclose(f);

	// The path the job took is part of the record: for a login server it
	// is janus_session, and that is what the unit's journal shows.
	const char* via = NULL;
	reply.FindString("via", &via);
	if (via != NULL && *via != '\0')
		printf("janus_launch: %s started, pid=%d (via %s)\n", name,
			(int)pid, via);
	else
		printf("janus_launch: %s started, pid=%d\n", name, (int)pid);
	return 0;
}
