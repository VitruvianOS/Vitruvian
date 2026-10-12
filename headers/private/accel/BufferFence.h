/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef ACCEL_BUFFER_FENCE_H
#define ACCEL_BUFFER_FENCE_H


#include <OS.h>
#include <SupportDefs.h>

#include <Referenceable.h>

#ifndef B_INFINITE_TIMEOUT
#define B_INFINITE_TIMEOUT	(9223372036854775807LL)
#endif


class BBuffer;


/*!	\class BBufferFence BufferFence.h
	\brief One producer to consumer buffer handoff signal.

	A fence is a sync_file descriptor when the kernel provides one, and
	a "null fence" (fd -1, already signaled) when it does not. Fences,
	not locks, are how buffers cross team boundaries: the producer
	signals, the consumer waits, neither blocks the other with a mutex
	or a semaphore table. Fences are kernel objects, so a dead peer
	cannot wedge its counterparty past the wait timeout.
*/
class BBufferFence : public BReferenceable {
public:
								BBufferFence(int fd, bool takeOwnership);

								~BBufferFence();

	//! Already signaled; used for synchronous handoff where no kernel
	//! fence exists (CPU renderers, area fallback).
	static	BBufferFence*		CreateNull();

	//! Wrap an existing sync_file descriptor.
	static	BBufferFence*		ImportFd(int fd, bool takeOwnership = true);

			int					Fd() const
									{ return fFd; }

			bool				IsNull() const
									{ return fFd < 0; }

			//! True for a null fence, or a kernel fence that signaled.
			bool				IsSignaled() const;

			//! Blocks until signaled. B_INFINITE_TIMEOUT waits forever.
			status_t			Wait(bigtime_t timeout = B_INFINITE_TIMEOUT);

	//! sync_file merge of two real fences. A null fence absorbs the
	//! other side; two null fences stay null. Returns a new reference.
			BBufferFence*		Merge(BBufferFence* other);

	//! Wrap the fence descriptor in a descriptor-only carrier area so
	//! it can travel with a buffer handoff message. Null fences need
	//! no transport and return B_OK with *area set to -1.
			area_id				Share(char* namePrefix = NULL);

	//! Clone the carrier area and import the fence descriptor back.
	static	BBufferFence*		Accept(area_id area);

private:
			int					fFd;
};


#endif	// ACCEL_BUFFER_FENCE_H
