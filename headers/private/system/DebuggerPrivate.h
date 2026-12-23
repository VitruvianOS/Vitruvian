/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the LGPL License.
 */
#ifndef _DEBUGGER_PRIVATE_H
#define _DEBUGGER_PRIVATE_H

#ifdef __cplusplus
extern "C" {
#endif

// Marks the process as an interactive GUI app; debugger() then opens a
// Terminal with gdb by default.
void __set_gui_app(bool gui);

#ifdef __cplusplus
}
#endif

#endif	// _DEBUGGER_PRIVATE_H
