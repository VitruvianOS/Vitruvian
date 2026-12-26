/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _QUERY_PRIVATE_H
#define _QUERY_PRIVATE_H


// Opcode of a B_QUERY_UPDATE message: the live query lost track of changes
// (re-walk over budget) and the client must re-run it. Sent by nexus; keep
// in sync with src/system/kernel/nexus/nexus/node_monitor.h.
#define B_QUERY_INVALIDATED	0x51494e56	// 'QINV'


#endif	// _QUERY_PRIVATE_H
