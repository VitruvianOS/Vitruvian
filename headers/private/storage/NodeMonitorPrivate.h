/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _NODE_MONITOR_PRIVATE_H
#define _NODE_MONITOR_PRIVATE_H


// Opcode of a B_NODE_MONITOR message: notifications for this handler were
// lost (its port stayed full) and it must rescan what it watches. Sent by
// nexus; keep in sync with src/system/kernel/nexus/nexus/node_monitor.h.
#define B_WATCH_OVERFLOWED	0x4e4d4f56	// 'NMOV'


#endif	// _NODE_MONITOR_PRIVATE_H
