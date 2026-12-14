/*
 * Copyright 2013 Ingo Weinhold, ingo_weinhold@gmx.de. All rights reserved.
 * Distributed under the terms of the MIT license.
 */
#ifndef VT_KEY_TABLE_H
#define VT_KEY_TABLE_H


extern int function_keycode_table[];
// Xterm sequence parts: F1-F4 end in P-S, F5-F12 are CSI <number> ~.
typedef struct {
	const char* number;
	char final;
} function_key_sequence;

extern const function_key_sequence function_key_sequence_table[];


#endif	// VT_KEY_TABLE_H
