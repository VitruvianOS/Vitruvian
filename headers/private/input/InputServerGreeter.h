/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef INPUT_SERVER_GREETER_H
#define INPUT_SERVER_GREETER_H


#include <stdlib.h>
#include <string.h>


static inline bool
is_login_greeter()
{
	const char* value = getenv("JANUS_SESSION_GREETER");
	return value != NULL && strcmp(value, "1") == 0;
}


#endif	// INPUT_SERVER_GREETER_H
