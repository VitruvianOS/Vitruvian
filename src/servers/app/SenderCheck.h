/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef APP_SERVER_SENDER_CHECK_H
#define APP_SERVER_SENDER_CHECK_H


#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <OS.h>


// True when the executable of the team is exactly the system input_server.
static inline bool
sender_is_input_server(team_id team)
{
	if (team <= 0)
		return false;

	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/exe", (int)team);

	char target[256];
	ssize_t length = readlink(path, target, sizeof(target) - 1);
	if (length < 0)
		return false;
	target[length] = '\0';

	return strcmp(target, "/system/servers/input_server") == 0;
}


#endif	// APP_SERVER_SENDER_CHECK_H
