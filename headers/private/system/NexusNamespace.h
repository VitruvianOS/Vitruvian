/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef _SYSTEM_NEXUS_NAMESPACE_H
#define _SYSTEM_NEXUS_NAMESPACE_H


#include <OS.h>


// Port namespaces form a tree. A team sees the ports of its own namespace
// and those of an ancestor that flagged them visible for that many edges.
// Without kernel enforcement everything behaves as before.

typedef struct nexus_ns_token {
	uint32		id;
	uint64		key;
} nexus_ns_token;

typedef struct nexus_ns_info {
	uint32		uid;
	uint32		gid;
	uint32		ns_id;
	uint32		parent_ns;
	uint32		depth;
	bool		elevated;
	uint64		serial;
} nexus_ns_info;


#ifdef __cplusplus
extern "C" {
#endif

// Creates a child of the caller's namespace; the caller does not join it.
extern status_t	_kern_ns_create(nexus_ns_token* token, uint32* parent);

// Moves the calling team into its own namespace or a direct child it holds
// the key for.
extern status_t	_kern_ns_join(const nexus_ns_token* token);

// team 0 is the caller.
extern status_t	_kern_ns_team_info(team_id team, nexus_ns_info* info);

// Lets descendant namespaces up to depth edges below the port's own see it
// (0 = own only). Owning team only; an elevated port still needs an
// elevated team across the edge.
extern status_t	_kern_port_set_visible(port_id port, uint32 depth);

// Same for an area; owning team only.
extern status_t	_kern_area_set_visible(area_id area, uint32 depth);

#ifdef __cplusplus
}
#endif


#endif	// _SYSTEM_NEXUS_NAMESPACE_H
