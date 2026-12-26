/*
 * Copyright 2005, Haiku, Inc. All Rights Reserved.
 * Copyright 2026, Dario Casalinuovo.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Axel Dörfler, axeld@pinc-software.de
 */


#include "EventStream.h"

#include <InputServerTypes.h>
#include <ServerProtocol.h>
#include <shared_cursor_area.h>

#include <AppMisc.h>
#include <AutoDeleter.h>
#include <NexusNamespace.h>

#include <new>
#include <stdio.h>
#include <string.h>


static const bigtime_t kInputServerTimeout = 5000000;


EventStream::EventStream()
{
}


EventStream::~EventStream()
{
}


bool
EventStream::SupportsCursorThread() const
{
	return false;
}


status_t
EventStream::GetNextCursorPosition(BPoint& where, bigtime_t timeout)
{
	return B_ERROR;
}


//	#pragma mark -


InputServerStream::InputServerStream(BMessenger& messenger)
	:
	fInputServer(messenger),
	fPort(-1),
	fQuitting(false),
	fCursorArea(-1),
	fCursorBuffer(NULL),
	fLatestMouseMoved(NULL)
{
	BMessage message(IS_ACQUIRE_INPUT);
	message.AddInt32("remote team", BPrivate::current_team());

	fCursorArea = create_area("shared cursor", (void **)&fCursorBuffer, B_ANY_ADDRESS,
		B_PAGE_SIZE, B_LAZY_LOCK, B_READ_AREA | B_WRITE_AREA | B_CLONEABLE_AREA);
	if (fCursorArea >= B_OK) {
		_kern_area_set_visible(fCursorArea, 1);
		// The wake word lives at the end of the shared area.
		fCursorEvent.SetTo(&fCursorBuffer->event);
		if (shared_liveness_init(&fCursorBuffer->liveness) == B_OK)
			fCursorEvent.SetPeer(&fCursorBuffer->liveness);
		message.AddInt32("cursor area", fCursorArea);
	} else {
		fCursorArea = -1;
		fCursorBuffer = NULL;
	}

	BMessage reply;
	if (messenger.SendMessage(&message, &reply, kInputServerTimeout,
			kInputServerTimeout) != B_OK)
		return;

	if (reply.FindInt32("event port", &fPort) != B_OK)
		fPort = -1;

	// Without the input_server mapping the cursor moves on the event path.
	bool cursorArea;
	if (fCursorArea >= 0
		&& reply.FindBool("cursor area", &cursorArea) != B_OK) {
		delete_area(fCursorArea);
		fCursorArea = -1;
		fCursorBuffer = NULL;
		fCursorEvent.SetPeer(NULL);
		fCursorEvent.SetTo(NULL);
	}
}


#if TEST_MODE
InputServerStream::InputServerStream()
	:
	fQuitting(false),
	fCursorArea(-1),
	fCursorBuffer(NULL),
	fLatestMouseMoved(NULL)
{
	fPort = find_port(SERVER_INPUT_PORT);
}
#endif


InputServerStream::~InputServerStream()
{
	delete_area(fCursorArea);
}


bool
InputServerStream::IsValid()
{
	port_info portInfo;
	if (fPort < B_OK || get_port_info(fPort, &portInfo) != B_OK)
		return false;

	return true;
}


void
InputServerStream::SendQuit()
{
	fQuitting = true;
	write_port(fPort, 'quit', NULL, 0);
	if (fCursorBuffer != NULL)
		fCursorEvent.Post();
		// Wakes the cursor thread out of its wait on shutdown.
}


void
InputServerStream::UpdateScreenBounds(BRect bounds)
{
	UpdateScreenBounds(bounds, 0);
}


void
InputServerStream::UpdateScreenBounds(BRect bounds, int32 orientation,
	int32 reflection)
{
	BMessage update(IS_SCREEN_BOUNDS_UPDATED);
	update.AddRect("screen_bounds", bounds);
	update.AddInt32("screen_orientation", orientation);
	update.AddInt32("screen_reflection", reflection);

	fInputServer.SendMessage(&update);
}


void
InputServerStream::UpdateScreenLayout(const BRect* frames, int32 count,
	const BRect& panel, int32 panelOrientation, int32 panelReflection,
	const BRect& main)
{
	BMessage update(IS_SCREEN_LAYOUT_UPDATED);
	for (int32 i = 0; i < count; i++)
		update.AddRect("screen_rect", frames[i]);
	update.AddRect("panel_rect", panel);
	update.AddInt32("panel_orientation", panelOrientation);
	update.AddInt32("panel_reflection", panelReflection);
	update.AddRect("main_rect", main);

	fInputServer.SendMessage(&update);
}


void
InputServerStream::SetPointerConstraint(uint32 flags, const BRect& rect)
{
	BMessage constraint(IS_SET_POINTER_CONSTRAINT);
	constraint.AddInt32("flags", (int32)flags);
	constraint.AddRect("rect", rect);

	fInputServer.SendMessage(&constraint);
}


bool
InputServerStream::GetNextEvent(BMessage** _event)
{
	while (fEvents.IsEmpty()) {
		// wait for new events
		BMessage* event;
		status_t status = _MessageFromPort(&event);
		if (status == B_OK) {
			if (event->what == B_MOUSE_MOVED)
				fLatestMouseMoved = event;

			fEvents.AddMessage(event);
		} else if (status == B_BAD_PORT_ID) {
			// our port got deleted - the input_server must have died
			fPort = -1;
			if (fCursorBuffer != NULL)
				fCursorEvent.MarkDead();
			return false;
		}

		int32 count = port_count(fPort);
		if (count > 0) {
			// empty port queue completely while we're at it
			for (int32 i = 0; i < count; i++) {
				if (_MessageFromPort(&event, 0) == B_OK) {
					if (event->what == B_MOUSE_MOVED)
						fLatestMouseMoved = event;
					fEvents.AddMessage(event);
				}
			}
		}
	}

	// there are items in our list, so just work through them

	*_event = fEvents.NextMessage();
	return true;
}


status_t
InputServerStream::GetNextCursorPosition(BPoint &where, bigtime_t timeout)
{
	if (fCursorBuffer == NULL)
		return B_ERROR;

	// Wait on the futex word the input_server posts. A dead input_server
	// is noticed by the kernel through its liveness lock, or by the event
	// thread, which marks the word dead.
	status_t status;
	do {
		status = fCursorEvent.WaitWithTimeout(timeout);
	} while (status == B_INTERRUPTED);

	if (status == B_BAD_SEM_ID) {
		fPort = -1;
		return B_ERROR;
	}
	if (status != B_OK)
		return status;

#ifdef __VOS__
	uint32 pos = atomic_get((int32*)&fCursorBuffer->pos);
#else
	uint32 pos = fCursorBuffer->pos;
#endif

	where.x = pos >> 16UL;
	where.y = pos & 0xffff;

	atomic_and(&fCursorBuffer->read, 0);
		// this tells the input_server that we've read the
		// cursor position and want to be notified if updated

	if (fQuitting) {
		fQuitting = false;
		return B_ERROR;
	}

	return B_OK;
}


status_t
InputServerStream::InsertEvent(BMessage* event)
{
	fEvents.AddMessage(event);
	status_t status = write_port_etc(fPort, 'insm', NULL, 0, B_RELATIVE_TIMEOUT,
		0);
	if (status == B_BAD_PORT_ID)
		return status;

	// If the port is full, we obviously don't care to report this, as we
	// already placed our message.
	return B_OK;
}


BMessage*
InputServerStream::PeekLatestMouseMoved()
{
	return fLatestMouseMoved;
}


status_t
InputServerStream::_MessageFromPort(BMessage** _message, bigtime_t timeout)
{
	uint8 *buffer = NULL;
	ssize_t bufferSize;

	// read message from port

	do {
		bufferSize = port_buffer_size_etc(fPort, B_RELATIVE_TIMEOUT, timeout);
	} while (bufferSize == B_INTERRUPTED);

	if (bufferSize < B_OK)
		return bufferSize;

	if (bufferSize > 0) {
		buffer = new (std::nothrow) uint8[bufferSize];
		if (buffer == NULL)
			return B_NO_MEMORY;
	}

	int32 code;
	bufferSize = read_port_etc(fPort, &code, buffer, bufferSize,
		B_RELATIVE_TIMEOUT, 0);
	if (bufferSize < B_OK) {
		delete[] buffer;
		return bufferSize;
	}

	if (code == 'quit') {
		// this will cause GetNextEvent() to return false
		return B_BAD_PORT_ID;
	}
	if (code == 'insm') {
		// a message has been inserted into our queue
		return B_INTERRUPTED;
	}

	// we have the message, now let's unflatten it

	ObjectDeleter<BMessage> message(new BMessage(code));
	if (!message.IsSet())
		return B_NO_MEMORY;

	if (buffer == NULL) {
		*_message = message.Detach();
		return B_OK;
	}

	status_t status = message->Unflatten((const char*)buffer);
	delete[] buffer;

	if (status != B_OK) {
		printf("Unflatten event failed: %s, port message code was: %" B_PRId32
			" - %c%c%c%c\n", strerror(status), code, (int8)(code >> 24),
			(int8)(code >> 16), (int8)(code >> 8), (int8)code);
		return status;
	}

	*_message = message.Detach();
	return B_OK;
}

