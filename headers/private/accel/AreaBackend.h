/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef ACCEL_AREA_BACKEND_H
#define ACCEL_AREA_BACKEND_H


#include <accel/BufferBackend.h>


/*!	\class AreaBuffer AreaBackend.h
	\brief Buffer backed by shared memory (memfd), today's behaviour.

	The area backend is compiled into libaccel and always available:
	it needs no device, no driver and no privileges. It is the floor
	every other backend degrades to, so nothing ever regresses to a
	missing desktop.
*/
class AreaBuffer : public BBuffer {
public:
								AreaBuffer(BBufferBackend* backend,
									int fd, area_id area, int32 areaOffset);
	virtual						~AreaBuffer();

protected:
	virtual	void*				_Map(uint32 plane);
	virtual	void				_Unmap(uint32 plane);
};


class AreaBackend : public BBufferBackend {
public:
								AreaBackend();
	virtual						~AreaBackend();

	virtual	status_t			Init();
	virtual	void				Shutdown();

	virtual	const char*		Name() const;
	virtual	uint32				Capabilities() const;
	virtual	int32				Rank() const;

	virtual	status_t			GetSupportedFourcc(uint32* fourccs,
									uint32* count) const;

	virtual	BBuffer*			CreateBuffer(const BBufferDescriptor& desc,
									status_t* _error = NULL);
	virtual	BBuffer*			ImportBuffer(const BBufferDescriptor& desc,
									status_t* _error = NULL);
};


#endif	// ACCEL_AREA_BACKEND_H
