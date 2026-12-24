/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

// Hostile flattened data must be rejected, and valid data must round-trip.

#include <ByteOrder.h>
#include <Message.h>
#include <PropertyInfo.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>


static int sFailCount = 0;


static void
check(bool ok, const char* what)
{
	printf("%s: %s\n", ok ? "pass" : "FAIL", what);
	if (!ok)
		sFailCount++;
}


static property_info sProperties[] = {
	{ "Title", { B_GET_PROPERTY, B_SET_PROPERTY, 0 },
		{ B_DIRECT_SPECIFIER, 0 }, "The title.", 0,
		{ B_STRING_TYPE, 0 } },
	{ "Frame", { B_GET_PROPERTY, 0 }, { B_DIRECT_SPECIFIER, 0 },
		"The frame.", 1, { B_RECT_TYPE, 0 } },
	{ 0 }
};


int
main()
{
	BPropertyInfo info(sProperties);
	ssize_t size = info.FlattenedSize();
	char* buffer = (char*)malloc(size);
	check(buffer != NULL && info.Flatten(buffer, size) == B_OK, "flatten");

	BPropertyInfo copy;
	check(copy.Unflatten(B_PROPERTY_INFO_TYPE, buffer, size) == B_OK,
		"unflatten the full buffer");
	check(copy.CountProperties() == 2, "property count survives");

	bool allRejected = true;
	for (ssize_t cut = 0; cut < size; cut++) {
		BPropertyInfo truncated;
		if (truncated.Unflatten(B_PROPERTY_INFO_TYPE, buffer, cut) == B_OK)
			allRejected = false;
	}
	check(allRejected, "every truncated buffer is rejected");

	char* hostile = (char*)malloc(64);
	memset(hostile, 0xff, 64);
	hostile[0] = B_HOST_IS_BENDIAN;
	BPropertyInfo bad;
	check(bad.Unflatten(B_PROPERTY_INFO_TYPE, hostile, 64) != B_OK,
		"hostile counts are rejected");

	BMessage message('test');
	message.AddString("name", "value");
	message.AddInt32("n", 7);
	ssize_t flatSize = message.FlattenedSize();
	char* flat = (char*)malloc(flatSize);
	check(message.Flatten(flat, flatSize) == B_OK, "message flatten");

	BMessage copyMessage;
	check(copyMessage.Unflatten(flat) == B_OK, "message unflatten");
	check(strcmp(copyMessage.GetString("name", ""), "value") == 0
		&& copyMessage.GetInt32("n", 0) == 7, "message round-trips");

	free(buffer);
	free(hostile);
	free(flat);
	return sFailCount == 0 ? 0 : 1;
}
