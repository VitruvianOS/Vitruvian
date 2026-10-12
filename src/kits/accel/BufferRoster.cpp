/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#include <accel/BufferRoster.h>

#include <accel/AreaBackend.h>

#include <Autolock.h>
#include <Directory.h>
#include <Entry.h>
#include <FindDirectory.h>
#include <Path.h>
#include <image.h>

#include <stdio.h>
#include <string.h>

#include <new>


using std::nothrow;


static BBufferRoster* sRoster = NULL;


BBufferRoster::BBufferRoster()
	:
	fInitError(B_NO_INIT),
	fInitialized(false)
{
	// The area backend is compiled in: a floor that never fails.
	AreaBackend* area = new(nothrow) AreaBackend();
	if (area != NULL && area->Init() == B_OK)
		AddBackend(area, true);
	else
		delete area;

#ifndef VOS_BUFFER_HOST
	// Load the hardware backends the same way the GL kit loads its
	// renderers: every add-on in the directory, ranked at probe time.
	BPath addons;
	if (find_directory(B_SYSTEM_ADDONS_DIRECTORY, &addons) == B_OK) {
		BPath path(addons.Path(), "accel");
		BDirectory dir;
		if (dir.SetTo(path.Path()) == B_OK) {
			BEntry entry;
			while (dir.GetNextEntry(&entry) == B_OK) {
				BPath entryPath;
				if (entry.GetPath(&entryPath) != B_OK)
					continue;

				image_id image = load_add_on(entryPath.Path());
				if (image < 0)
					continue;

				buffer_backend_factory factory = NULL;
				if (get_image_symbol(image, "instantiate_buffer_backend",
						B_SYMBOL_TYPE_TEXT, (void**)&factory) != B_OK
						|| factory == NULL) {
					unload_add_on(image);
					continue;
				}

				BBufferBackend* backend = factory();
				if (backend == NULL || backend->Init() != B_OK) {
					delete backend;
					unload_add_on(image);
					continue;
				}
				AddBackend(backend, true);
			}
		}
	}
#endif

	fInitError = fBackends.CountItems() > 0 ? B_OK : B_NO_INIT;
	fInitialized = true;
}


BBufferRoster::~BBufferRoster()
{
	for (int32 i = 0; i < fBackends.CountItems(); i++) {
		BBufferBackend* backend
			= (BBufferBackend*)fBackends.ItemAt(i);
		backend->Shutdown();
		delete backend;
	}
}


status_t
BBufferRoster::InitCheck() const
{
	return fInitError;
}


void
BBufferRoster::AddBackend(BBufferBackend* backend, bool takeOwnership)
{
	if (backend == NULL)
		return;

	BAutolock _(fLock);
	if (!takeOwnership) {
		// The roster always owns what it serves; keep the contract
		// simple and refuse borrowed pointers.
		return;
	}

	// Keep the list in descending rank so import attempts walk the
	// most capable backend first.
	int32 index = 0;
	while (index < fBackends.CountItems()) {
		BBufferBackend* other = (BBufferBackend*)fBackends.ItemAt(index);
		if (other->Rank() < backend->Rank())
			break;
		index++;
	}
	fBackends.AddItem(backend, index);
}


BBufferBackend*
BBufferRoster::BestBackend(uint32 capabilities) const
{
	BAutolock _(fLock);

	BBufferBackend* best = NULL;
	for (int32 i = 0; i < fBackends.CountItems(); i++) {
		BBufferBackend* backend = (BBufferBackend*)fBackends.ItemAt(i);
		if (capabilities != 0
				&& (backend->Capabilities() & capabilities) != capabilities)
			continue;
		if (best == NULL || backend->Rank() > best->Rank())
			best = backend;
	}
	return best;
}


BBufferBackend*
BBufferRoster::BackendForUsage(uint32 usage) const
{
	uint32 wanted = 0;
	if ((usage & B_BUFFER_GPU_RENDER) != 0)
		wanted |= B_BUFFER_CAP_DMA_BUF;
	if ((usage & B_BUFFER_GPU_SAMPLE) != 0)
		wanted |= B_BUFFER_CAP_DMA_BUF;
	if ((usage & B_BUFFER_SCAN_OUT) != 0)
		wanted |= B_BUFFER_CAP_SCAN_OUT;
	if ((usage & B_BUFFER_VIDEO) != 0)
		wanted |= B_BUFFER_CAP_VIDEO;
	if ((usage & (B_BUFFER_CPU_READ | B_BUFFER_CPU_WRITE)) != 0)
		wanted |= B_BUFFER_CAP_CPU;

	BBufferBackend* backend = BestBackend(wanted);
	if (backend == NULL)
		backend = BestBackend(B_BUFFER_CAP_CPU);
	return backend;
}


BBuffer*
BBufferRoster::CreateBuffer(const BBufferDescriptor& desc,
	status_t* _error)
{
	BBufferBackend* backend = BackendForUsage(desc.usage);
	if (backend == NULL) {
		if (_error != NULL)
			*_error = B_NOT_SUPPORTED;
		return NULL;
	}
	return backend->CreateBuffer(desc, _error);
}


BBuffer*
BBufferRoster::ImportBuffer(const BBufferDescriptor& desc,
	status_t* _error)
{
	BAutolock _(fLock);

	status_t lastError = B_NOT_SUPPORTED;
	for (int32 i = 0; i < fBackends.CountItems(); i++) {
		// Rank order: the roster keeps the list sorted on insert.
		BBufferBackend* backend = (BBufferBackend*)fBackends.ItemAt(i);
		status_t error = B_OK;
		BBuffer* buffer = backend->ImportBuffer(desc, &error);
		if (buffer != NULL) {
			if (_error != NULL)
				*_error = B_OK;
			return buffer;
		}
		lastError = error;
	}

	if (_error != NULL)
		*_error = lastError;
	return NULL;
}


BBufferRoster*
BBufferRoster::Get()
{
	if (sRoster == NULL) {
		BBufferRoster* roster = new(std::nothrow) BBufferRoster();
		if (roster != NULL && roster->InitCheck() != B_OK) {
			delete roster;
			roster = NULL;
		}
		sRoster = roster;
	}
	return sRoster;
}
