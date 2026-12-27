/*
 * Copyright 2013, Haiku, Inc.
 * Copyright 2026, Dario Casalinuovo <b.vitruvio@gmail.com>.
 * Distributed under the terms of the MIT License.
 */

#include "InstallerDefs.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <OS.h>
#include <PolicyKit.h>
#include <String.h>

using BPrivate::PrivilegedHelper;


const char* kInstallHelper = "/usr/libexec/vos-install-helper";


int32
installer_run_helper(const char* subcommand, const char* args,
	BString& output, bigtime_t timeoutSeconds)
{
	if (subcommand == NULL || subcommand[0] == '\0')
		return -1;

	PrivilegedHelper helper(kInstallHelper);
	helper.AddArg(subcommand);
	if (args != NULL && args[0] != '\0') {
		char* copy = strdup(args);
		if (copy != NULL) {
			char* save = NULL;
			for (char* token = strtok_r(copy, " ", &save); token != NULL;
					token = strtok_r(NULL, " ", &save)) {
				helper.AddArg(token);
			}
			free(copy);
		}
	}

	BString captured;
	int exitCode = -1;
	status_t status = helper.Run(NULL, 0, &captured, NULL, &exitCode, true,
		8192, timeoutSeconds * 1000000LL);
	output.Append(captured);
	if (output.Length() > 8192)
		output.Remove(0, output.Length() - 8192);
	if (status == B_TIMED_OUT)
		return -1;
	return exitCode;
}
