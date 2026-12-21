/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */
#ifndef _REPLACE_FILE_H
#define _REPLACE_FILE_H


#include <SupportDefs.h>


class BMessage;


namespace BPrivate {


// Replaces a file's contents in place, keeping its node and attributes.
// Space is reserved before the old contents are touched, so a full disk
// leaves the file as it was.
status_t replace_file_contents(const char* path, const void* data,
	size_t size);
status_t replace_file_contents(const char* path, const BMessage& message);


}	// namespace BPrivate


#endif	// _REPLACE_FILE_H
