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
#include <String.h>


const char* kInstallHelper = "/usr/libexec/vos-install-helper";


int32
installer_run_helper(const char* subcommand, const char* args,
	BString& output, bigtime_t timeoutSeconds)
{
	if (subcommand == NULL || subcommand[0] == '\0')
		return -1;

	int32 outPipe[2];
	if (pipe2(outPipe, O_CLOEXEC) < 0)
		return -1;

	pid_t pid = fork();
	if (pid < 0) {
		close(outPipe[0]);
		close(outPipe[1]);
		return -1;
	}
	if (pid == 0) {
		dup2(outPipe[1], STDOUT_FILENO);
		dup2(outPipe[1], STDERR_FILENO);
		close(outPipe[0]);
		close(outPipe[1]);

		// pkexec <helper> <subcommand> [args...]
		const int kMaxArgs = 24;
		char* argv[kMaxArgs];
		int argc = 0;
		argv[argc++] = const_cast<char*>("pkexec");
		argv[argc++] = const_cast<char*>(kInstallHelper);
		argv[argc++] = const_cast<char*>(subcommand);
		if (args != NULL && args[0] != '\0') {
			char* copy = strdup(args);
			if (copy != NULL) {
				for (char* token = strtok(copy, " "); token != NULL
						&& argc < kMaxArgs - 1;
						token = strtok(NULL, " ")) {
					argv[argc++] = token;
				}
			}
		}
		argv[argc] = NULL;
		execv("/usr/bin/pkexec", argv);
		_exit(127);
	}
	close(outPipe[1]);

	fcntl(outPipe[0], F_SETFL, O_NONBLOCK);
	bigtime_t deadline = system_time() + timeoutSeconds * 1000000LL;
	bool closed = false;
	while (!closed) {
		struct pollfd descriptor;
		descriptor.fd = outPipe[0];
		descriptor.events = POLLIN;
		descriptor.revents = 0;
		int32 waitMs = (int32)((deadline - system_time()) / 1000);
		if (waitMs <= 0)
			break;
		if (waitMs > 200)
			waitMs = 200;
		if (poll(&descriptor, 1, waitMs) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if ((descriptor.revents & (POLLIN | POLLHUP)) == 0)
			continue;
		char buffer[1024];
		ssize_t n = read(outPipe[0], buffer, sizeof(buffer));
		if (n > 0) {
			output.Append(buffer, n);
			if (output.Length() > 8192)
				output.Remove(0, output.Length() - 8192);
		} else if (n == 0) {
			closed = true;
		} else if (errno != EAGAIN && errno != EINTR) {
			closed = true;
		}
	}
	close(outPipe[0]);

	// Never leave a helper (or a mount it took) behind.
	if (!closed)
		kill(pid, SIGKILL);
	int32 status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	if (!closed || !WIFEXITED(status))
		return -1;
	return WEXITSTATUS(status);
}
