/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#include <accel/BufferBackend.h>

#include <accel/BufferFence.h>


BBufferBackend::~BBufferBackend()
{
}


status_t
BBufferBackend::GetSupportedFourcc(uint32*, uint32* count) const
{
	if (count != NULL)
		*count = 0;
	return B_NOT_SUPPORTED;
}


status_t
BBufferBackend::GetSupportedModifiers(uint32, uint64*,
	uint32* count) const
{
	if (count != NULL)
		*count = 0;
	return B_NOT_SUPPORTED;
}


status_t
BBufferBackend::Blit(BBuffer*, BBuffer*, const BRect&, const BPoint&)
{
	// No 2D engine here; callers memcpy, which is today's cost and
	// therefore never a regression.
	return B_NOT_SUPPORTED;
}


BBufferFence*
BBufferBackend::CreateFence()
{
	return BBufferFence::CreateNull();
}
