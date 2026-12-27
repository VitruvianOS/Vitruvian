/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef RESTRICTED_SESSION_H
#define RESTRICTED_SESSION_H


// Restricted sessions: /etc/vos/restricted-sessions maps "user profile"
// lines; a profile is a juno argument file, one argument per line.

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>


static const char kRestrictedMapFile[] = "/etc/vos/restricted-sessions";
static const char kRestrictedProfileDir[] = "/system/data/juno/profiles";
static const char kRestrictedUntrusted[] = "--untrusted";


// Copies the profile mapped to user; false when the user is unmapped.
static inline bool
restricted_profile_for(const char* user, char* profile, size_t size)
{
	if (user == NULL || user[0] == '\0')
		return false;

	FILE* f = fopen(kRestrictedMapFile, "r");
	if (f == NULL)
		return false;

	bool found = false;
	char line[256];
	while (!found && fgets(line, sizeof(line), f) != NULL) {
		char name[128];
		char prof[128];
		if (line[0] == '#')
			continue;
		if (sscanf(line, "%127s %127s", name, prof) != 2)
			continue;
		if (strcmp(name, user) != 0 || strchr(prof, '/') != NULL
				|| prof[0] == '.')
			continue;
		strlcpy(profile, prof, size);
		found = true;
	}
	fclose(f);
	return found;
}


// Absolute path of the juno binary, or NULL when junovm is not installed.
static inline const char*
restricted_juno_path()
{
	static const char* const kPaths[] = {
		"/usr/bin/juno", "/usr/local/bin/juno", NULL
	};
	for (int i = 0; kPaths[i] != NULL; i++) {
		if (access(kPaths[i], X_OK) == 0)
			return kPaths[i];
	}
	return NULL;
}


// Why a mapped user's session cannot start, or NULL when it can (or the user
// is not restricted).
static inline const char*
restricted_session_blocker(const char* user)
{
	char profile[128];
	if (!restricted_profile_for(user, profile, sizeof(profile)))
		return NULL;
	if (restricted_juno_path() == NULL)
		return "Restricted session needs junovm, which is not installed.";

	char file[PATH_MAX];
	snprintf(file, sizeof(file), "%s/%s.args", kRestrictedProfileDir,
		profile);
	if (access(file, R_OK) != 0)
		return "The restricted session profile is missing.";
	return NULL;
}


#endif	// RESTRICTED_SESSION_H
