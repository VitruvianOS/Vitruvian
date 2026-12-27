/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include "Team.h"
#include "KernelDebug.h"

#include "../kernel/nexus/nexus/nexus.h"

#include <NexusNamespace.h>

#include <string.h>


status_t
_kern_ns_create(nexus_ns_token* token, uint32* parent)
{
	if (token == NULL)
		return B_BAD_VALUE;

	int nexus = BKernelPrivate::Team::GetNexusDescriptor();
	if (unlikely(nexus < 0))
		return B_ERROR;

	struct nexus_ns_create exchange;
	memset(&exchange, 0, sizeof(exchange));
	if (nexus_io(nexus, NEXUS_NS_CREATE, &exchange) < 0)
		return B_ERROR;
	if (exchange.ret != B_OK)
		return exchange.ret;

	token->id = exchange.id;
	token->key = exchange.key;
	if (parent != NULL)
		*parent = exchange.parent;
	return B_OK;
}


status_t
_kern_ns_join(const nexus_ns_token* token)
{
	if (token == NULL)
		return B_BAD_VALUE;

	int nexus = BKernelPrivate::Team::GetNexusDescriptor();
	if (unlikely(nexus < 0))
		return B_ERROR;

	struct nexus_ns_join exchange;
	memset(&exchange, 0, sizeof(exchange));
	exchange.id = token->id;
	exchange.key = token->key;
	if (nexus_io(nexus, NEXUS_NS_JOIN, &exchange) < 0)
		return B_ERROR;
	return exchange.ret;
}


status_t
_kern_ns_team_info(team_id team, nexus_ns_info* info)
{
	if (info == NULL)
		return B_BAD_VALUE;

	int nexus = BKernelPrivate::Team::GetNexusDescriptor();
	if (unlikely(nexus < 0))
		return B_ERROR;

	struct nexus_ns_team_info2 exchange;
	memset(&exchange, 0, sizeof(exchange));
	exchange.id = team;
	if (nexus_io(nexus, NEXUS_NS_TEAM_INFO2, &exchange) < 0)
		return B_ERROR;
	if (exchange.ret != B_OK)
		return exchange.ret;

	info->uid = exchange.uid;
	info->gid = exchange.gid;
	info->ns_id = exchange.ns_id;
	info->parent_ns = exchange.parent_ns;
	info->depth = exchange.depth;
	info->elevated = exchange.elevated != 0;
	info->serial = exchange.serial;
	return B_OK;
}


status_t
_kern_port_set_visible(port_id port, uint32 depth)
{
	if (port < 0)
		return B_BAD_PORT_ID;

	int nexus = BKernelPrivate::Team::GetNexusDescriptor();
	if (unlikely(nexus < 0))
		return B_BAD_PORT_ID;

	struct nexus_port_set_visible exchange;
	memset(&exchange, 0, sizeof(exchange));
	exchange.id = port;
	exchange.depth = depth;
	if (nexus_io(nexus, NEXUS_PORT_SET_VISIBLE, &exchange) < 0)
		return B_ERROR;
	return exchange.ret;
}


status_t
_kern_area_set_visible(area_id area, uint32 depth)
{
	if (area < 0)
		return B_BAD_VALUE;

	int nexus = BKernelPrivate::Team::GetAreaDescriptor();
	if (unlikely(nexus < 0))
		return B_ERROR;

	struct nexus_area_set_visible exchange;
	memset(&exchange, 0, sizeof(exchange));
	exchange.area = area;
	exchange.depth = depth;
	if (nexus_io(nexus, NEXUS_AREA_SET_VISIBLE, &exchange) < 0)
		return B_ERROR;
	return exchange.ret;
}
