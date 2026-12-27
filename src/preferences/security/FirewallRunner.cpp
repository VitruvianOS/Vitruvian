/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "FirewallRunner.h"

#include <Catalog.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/wait.h>

#include <PolicyKit.h>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Security"


using BPrivate::PrivilegedHelper;


static const char* kHelper = "/usr/libexec/vos-firewall-helper";
static const char* kStatusHelper = "/usr/libexec/vos-firewall-status-helper";
static const int32 kMaxParams = 8;


PrivilegedFirewallRunner::~PrivilegedFirewallRunner()
{
}


status_t
PrivilegedFirewallRunner::Run(const FirewallCommand& command,
	BString& output, int32& exitCode)
{
	output = "";
	exitCode = -1;
	fCanceled = false;

	if (command.verb.Length() == 0)
		return B_BAD_VALUE;
	if (command.verb.String()[0] == '-')
		return B_BAD_VALUE;
	if (command.params.size() > (size_t)kMaxParams)
		return B_BAD_VALUE;

	PrivilegedHelper helper(firewall_verb_is_read_only(command.verb.String())
		? kStatusHelper : kHelper);
	helper.AddArg(command.verb.String());
	for (size_t j = 0; j < command.params.size(); j++)
		helper.AddArg(command.params[j].String());

	// A spawn failure leaves the exit code at 127.
	int status = -1;
	BString captured;
	helper.Run(NULL, 0, &captured, NULL, &status, true);
	output.Append(captured);

	if (status < 0)
		return B_ERROR;
	exitCode = status;
	if (exitCode == 126 || exitCode == 127) {
		// pkexec uses 126 for a dismissed auth prompt and 127 when the
		// helper is missing; both need a readable message.
		fCanceled = exitCode == 126;
		if (output.Length() == 0)
			output = B_TRANSLATE("Authentication was cancelled or failed.");
		return B_ERROR;
	}

	return B_OK;
}
