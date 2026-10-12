/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef ACCEL_BUFFER_ROSTER_H
#define ACCEL_BUFFER_ROSTER_H


#include <accel/Buffer.h>
#include <accel/BufferBackend.h>

#include <List.h>
#include <Locker.h>


class BBufferRoster {
public:
								BBufferRoster();
								~BBufferRoster();

								//! Probes the built-in area backend and
								//! loads /system/add-ons/accel.
								status_t			InitCheck() const;

								//! Highest ranked backend that reports
								//! the capability, area fallback last.
								BBufferBackend*		BestBackend(
										uint32 capabilities = 0) const;

								//! Best backend for the usage bits.
								BBufferBackend*		BackendForUsage(
										uint32 usage) const;

								//! Probe, rank, first that works.
								BBuffer*			CreateBuffer(
										const BBufferDescriptor& desc,
										status_t* _error = NULL);

								//! Try every backend in rank order.
								BBuffer*			ImportBuffer(
										const BBufferDescriptor& desc,
										status_t* _error = NULL);

								//! Test seam: register a backend without
								//! an add-on (the built-in area backend
								//! and host tests use this).
								void				AddBackend(
										BBufferBackend* backend,
										bool takeOwnership = true);

	static	BBufferRoster*		Get();

private:
			BList				fBackends;
			mutable BLocker			fLock;
			status_t			fInitError;
			bool				fInitialized;
};


#endif	// ACCEL_BUFFER_ROSTER_H
