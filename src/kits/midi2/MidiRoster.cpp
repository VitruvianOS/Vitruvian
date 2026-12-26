/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */

#include <midi2/MidiRoster.h>
#include <midi2/MidiConsumer.h>
#include <midi2/MidiProducer.h>

#include <map>
#include <new>
#include <string.h>
#include <vector>

#include <Autolock.h>
#include <List.h>
#include <Locker.h>
#include <ObjectList.h>

#include <media2/MediaGraph.h>

#include "MidiForeign.h"


static BMidiRoster* sRoster = NULL;
static BLocker sRosterLock("midi2 roster");
static BList sLocalEndpoints;
static BMessenger sGraphWatcher;
static bool sWatchingGraph = false;
static int32 sNextId = 1;
// Never erased: applications may hold an endpoint after its port is gone.
static std::map<const BMidiEndpoint*, BMediaGraph::ForeignPort> sForeignPorts;


const BMediaGraph::ForeignPort*
midi2_foreign_port(const BMidiEndpoint* endpoint)
{
	BAutolock lock(sRosterLock);
	auto found = sForeignPorts.find(endpoint);
	return found != sForeignPorts.end() ? &found->second : NULL;
}


static bool
same_port(const BMediaGraph::ForeignPort& a, const BMediaGraph::ForeignPort& b)
{
	return a.id == b.id && a.nodeId == b.nodeId && a.name == b.name;
}


static void
_add_local(BMidiEndpoint* endp)
{
	if (endp == NULL)
		return;
	BAutolock lock(sRosterLock);
	if (sLocalEndpoints.IndexOf(endp) < 0)
		sLocalEndpoints.AddItem(endp);
}


static void
_remove_local(BMidiEndpoint* endp)
{
	if (endp == NULL)
		return;
	BAutolock lock(sRosterLock);
	sLocalEndpoints.RemoveItem(endp);
}


BMidiRoster::BMidiRoster()
{
	fLooper = NULL;
	fServer = NULL;
	fEndpoints = new BList;
	fWatchCursor = 0;
	fNextLocalId = 1;
	fGraphDirty = true;
	memset(_reserved, 0, sizeof(_reserved));
}


BMidiRoster::~BMidiRoster()
{
	delete fEndpoints;
	fEndpoints = NULL;
}


void
BMidiRoster::_RefreshFromGraph()
{
	// Remote endpoints: one for every port of the graph's MIDI nodes, which is
	// where hardware is. Local endpoints are already in sLocalEndpoints.
	fGraphDirty = false;

	std::vector<BMediaGraph::ForeignPort> found;
	BObjectList<BMediaGraph::MidiNode, true> nodes;
	if (MediaGraph()->GetMidiNodes(&nodes) != B_OK)
		return;
	for (int32 i = 0; i < nodes.CountItems(); i++) {
		BMediaGraph::MidiNode* node = nodes.ItemAt(i);
		// The Bluetooth MIDI server is not a device.
		if (node->name.StartsWith("bluez_midi.server"))
			continue;
		BObjectList<BMediaGraph::ForeignPort, true> ports;
		if (MediaGraph()->GetMidiPorts(node->id, &ports) != B_OK)
			continue;
		for (int32 j = 0; j < ports.CountItems(); j++)
			found.push_back(*ports.ItemAt(j));
	}

	BAutolock lock(sRosterLock);

	std::vector<bool> known(found.size(), false);
	for (int32 i = sLocalEndpoints.CountItems() - 1; i >= 0; i--) {
		BMidiEndpoint* endp = (BMidiEndpoint*)sLocalEndpoints.ItemAt(i);
		auto remote = sForeignPorts.find(endp);
		if (remote == sForeignPorts.end())
			continue;
		bool present = false;
		for (size_t j = 0; j < found.size(); j++) {
			if (same_port(remote->second, found[j])) {
				known[j] = present = true;
				break;
			}
		}
		if (!present) {
			endp->fIsAlive = false;
			sLocalEndpoints.RemoveItem(i);
		}
	}

	for (size_t j = 0; j < found.size(); j++) {
		if (known[j])
			continue;
		BString name(found[j].name);
		name.RemoveLast(" (capture)");
		name.RemoveLast(" (playback)");

		BMidiEndpoint* endp;
		if (found[j].direction == "out")
			endp = new(std::nothrow) BMidiProducer(name.String());
		else
			endp = new(std::nothrow) BMidiConsumer(name.String());
		if (endp == NULL)
			continue;
		endp->fIsLocal = false;
		endp->fIsRegistered = true;
		endp->fId = sNextId++;
		sForeignPorts[endp] = found[j];
		sLocalEndpoints.AddItem(endp);
	}
}


BMidiRoster*
BMidiRoster::MidiRoster()
{
	BAutolock lock(sRosterLock);
	if (sRoster == NULL)
		sRoster = new(std::nothrow) BMidiRoster();
	return sRoster;
}


void
BMidiRoster::CreateLocal(BMidiEndpoint* endp)
{
	_add_local(endp);
}


void
BMidiRoster::DeleteLocal(BMidiEndpoint* endp)
{
	_remove_local(endp);
}


status_t
BMidiRoster::SendRequest(BMessage*, BMessage*)
{
	// No midi_server: every endpoint is a real PipeWire node.
	return B_OK;
}


status_t
BMidiRoster::Register(BMidiEndpoint* endp)
{
	if (endp == NULL)
		return B_BAD_VALUE;
	{
		BAutolock lock(sRosterLock);
		if (endp->fId == 0)
			endp->fId = sNextId++;
	}
	_add_local(endp);
	return B_OK;
}


status_t
BMidiRoster::Unregister(BMidiEndpoint* endp)
{
	if (endp == NULL)
		return B_BAD_VALUE;
	_remove_local(endp);
	return B_OK;
}


// The registered endpoint with the smallest ID above after. Call with the
// roster locked.
static BMidiEndpoint*
next_endpoint(int32 after, bool producers, bool consumers)
{
	BMidiEndpoint* next = NULL;
	for (int32 i = 0; i < sLocalEndpoints.CountItems(); i++) {
		BMidiEndpoint* endp = (BMidiEndpoint*)sLocalEndpoints.ItemAt(i);
		if (endp == NULL || endp->ID() <= after)
			continue;
		if (endp->IsProducer() ? !producers : !consumers)
			continue;
		if (next == NULL || endp->ID() < next->ID())
			next = endp;
	}
	return next;
}


BMidiEndpoint*
BMidiRoster::NextEndpoint(int32* id)
{
	if (id == NULL)
		return NULL;
	if (*id <= 0)
		MidiRoster()->_RefreshFromGraph();

	BAutolock lock(sRosterLock);
	BMidiEndpoint* endp = next_endpoint(*id, true, true);
	if (endp == NULL)
		return NULL;
	*id = endp->ID();
	// NextEndpoint/FindEndpoint increment Acquire() on every return.
	endp->Acquire();
	return endp;
}


BMidiProducer*
BMidiRoster::NextProducer(int32* id)
{
	if (id == NULL)
		return NULL;
	if (*id <= 0)
		MidiRoster()->_RefreshFromGraph();

	BAutolock lock(sRosterLock);
	BMidiEndpoint* endp = next_endpoint(*id, true, false);
	if (endp == NULL)
		return NULL;
	*id = endp->ID();
	endp->Acquire();
	return dynamic_cast<BMidiProducer*>(endp);
}


BMidiConsumer*
BMidiRoster::NextConsumer(int32* id)
{
	if (id == NULL)
		return NULL;
	if (*id <= 0)
		MidiRoster()->_RefreshFromGraph();

	BAutolock lock(sRosterLock);
	BMidiEndpoint* endp = next_endpoint(*id, false, true);
	if (endp == NULL)
		return NULL;
	*id = endp->ID();
	endp->Acquire();
	return dynamic_cast<BMidiConsumer*>(endp);
}


BMidiEndpoint*
BMidiRoster::FindEndpoint(int32 id, bool localOnly)
{
	MidiRoster()->_RefreshFromGraph();

	BAutolock lock(sRosterLock);
	for (int32 i = 0; i < sLocalEndpoints.CountItems(); i++) {
		BMidiEndpoint* endp = (BMidiEndpoint*)sLocalEndpoints.ItemAt(i);
		if (endp == NULL || endp->ID() != id)
			continue;
		if (localOnly && !endp->IsLocal())
			continue;
		endp->Acquire();
		return endp;
	}
	return NULL;
}


BMidiProducer*
BMidiRoster::FindProducer(int32 id, bool localOnly)
{
	BMidiEndpoint* endp = FindEndpoint(id, localOnly);
	if (endp == NULL || !endp->IsProducer())
		return NULL;
	return dynamic_cast<BMidiProducer*>(endp);
}


BMidiConsumer*
BMidiRoster::FindConsumer(int32 id, bool localOnly)
{
	BMidiEndpoint* endp = FindEndpoint(id, localOnly);
	if (endp == NULL || !endp->IsConsumer())
		return NULL;
	return dynamic_cast<BMidiConsumer*>(endp);
}


void
BMidiRoster::StartWatching(const BMessenger* msngr)
{
	if (msngr == NULL)
		return;
	sGraphWatcher = *msngr;
	sWatchingGraph = true;
	MediaGraph()->StartWatching(sGraphWatcher,
		BMediaGraph::B_MEDIA_CLIENT_ADDED
		| BMediaGraph::B_MEDIA_CLIENT_REMOVED
		| BMediaGraph::B_MEDIA_STREAMS_CHANGED
		| BMediaGraph::B_MEDIA_LINKS_CHANGED);
}


void
BMidiRoster::StopWatching()
{
	if (!sWatchingGraph)
		return;
	MediaGraph()->StopWatching(sGraphWatcher);
	sWatchingGraph = false;
	sGraphWatcher = BMessenger();
}


void
BMidiRoster::_Reserved1()
{
}


void
BMidiRoster::_Reserved2()
{
}


void
BMidiRoster::_Reserved3()
{
}


void
BMidiRoster::_Reserved4()
{
}


void
BMidiRoster::_Reserved5()
{
}


void
BMidiRoster::_Reserved6()
{
}


void
BMidiRoster::_Reserved7()
{
}


void
BMidiRoster::_Reserved8()
{
}
