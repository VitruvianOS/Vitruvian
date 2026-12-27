/*
 * Copyright 2005-2015, Haiku Inc. All rights reserved.
 * Copyright 2026, Dario Casalinuovo.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Michael Lotz <mmlr@mlotz.ch>
 *		Dario Casalinuovo
 */
#ifndef _MESSAGE_PRIVATE_H_
#define _MESSAGE_PRIVATE_H_


#include <string.h>

#include <Message.h>
#include <Messenger.h>
#include <MessageAdapter.h>
#include <MessengerPrivate.h>
#include <TokenSpace.h>


#define MESSAGE_BODY_HASH_TABLE_SIZE	5
#define MAX_DATA_PREALLOCATION			B_PAGE_SIZE * 10
#define MAX_FIELD_PREALLOCATION			50


static const int32 kPortMessageCode = 'pjpp';


enum {
	MESSAGE_FLAG_VALID = 0x0001,
	MESSAGE_FLAG_REPLY_REQUIRED = 0x0002,
	MESSAGE_FLAG_REPLY_DONE = 0x0004,
	MESSAGE_FLAG_IS_REPLY = 0x0008,
	MESSAGE_FLAG_WAS_DELIVERED = 0x0010,
	MESSAGE_FLAG_HAS_SPECIFIERS = 0x0020,
	MESSAGE_FLAG_WAS_DROPPED = 0x0040,
	MESSAGE_FLAG_PASS_BY_AREA = 0x0080,
	MESSAGE_FLAG_REPLY_AS_KMESSAGE = 0x0100,
	MESSAGE_FLAG_OWNS_VREFS = 0x0200,
	// Caps were adopted via AdoptCaps; Unflatten skips its OWNS_VREFS
	// acquire pass. _Clear's release still runs to balance AdoptCaps.
	MESSAGE_FLAG_CAPS_ADOPTED = 0x0400
};


enum {
	FIELD_FLAG_VALID = 0x0001,
	FIELD_FLAG_FIXED_SIZE = 0x0002,
};


struct BMessage::field_header {
	uint16		flags;
	uint16		name_length;
	type_code	type;
	uint32		count;
	uint32		data_size;
	uint32		offset;
	int32		next_field;
} _PACKED;


struct BMessage::message_header {
	uint32		format;
	uint32		what;
	uint32		flags;

	int32		target;
	int32		current_specifier;
	area_id		message_area;

	// reply info
	port_id		reply_port;
	int32		reply_target;
	team_id		reply_team;

	// body info
	uint32		data_size;
	uint32		field_count;
	uint32		hash_table_size;
	int32		hash_table[MESSAGE_BODY_HASH_TABLE_SIZE];

	/*	The hash table does contain indexes into the field list and
		not direct offsets to the fields. This has the advantage
		of not needing to update offsets in two locations.
		The hash table must be reevaluated when we remove a field
		though.
	*/
} _PACKED;


class BMessage::Private {
	public:
		Private(BMessage *msg)
			:
			fMessage(msg)
		{
		}

		Private(BMessage &msg)
			:
			fMessage(&msg)
		{
		}

		// True when a received native buffer holds all the bytes its header
		// claims; other formats are left to their own parsers.
		static bool
		IsFlatMessageComplete(const void* buffer, size_t size)
		{
			uint32 format;
			if (size < sizeof(format))
				return false;
			memcpy(&format, buffer, sizeof(format));
			if (format != MESSAGE_FORMAT_HAIKU)
				return true;
			if (size < sizeof(message_header))
				return false;

			message_header header;
			memcpy(&header, buffer, sizeof(header));
			if ((header.flags & MESSAGE_FLAG_PASS_BY_AREA) != 0)
				return true;

			uint64 total = (uint64)sizeof(message_header)
				+ (uint64)header.field_count * sizeof(field_header)
				+ (uint64)header.data_size;
			return total <= (uint64)size;
		}

		void
		SetTarget(int32 token)
		{
			fMessage->fHeader->target = token;
		}

		void
		SetReply(BMessenger messenger)
		{
			BMessenger::Private messengerPrivate(messenger);
			fMessage->fHeader->reply_port = messengerPrivate.Port();
			fMessage->fHeader->reply_target = messengerPrivate.Token();
			fMessage->fHeader->reply_team = messengerPrivate.Team();
		}

		void
		SetReply(team_id team, port_id port, int32 target)
		{
			fMessage->fHeader->reply_port = port;
			fMessage->fHeader->reply_target = target;
			fMessage->fHeader->reply_team = team;
		}

		int32
		GetTarget()
		{
			return fMessage->fHeader->target;
		}

		bool
		UsePreferredTarget()
		{
			return fMessage->fHeader->target == B_PREFERRED_TOKEN;
		}

		void
		SetSenderUid(uid_t uid)
		{
			fMessage->fSenderUid = uid;
		}

		void
		SetSenderTeam(team_id team)
		{
			fMessage->fSenderTeam = team;
		}

		team_id
		SenderTeam() const
		{
			return fMessage->fSenderTeam;
		}

		void
		SetSenderSerial(uint64 serial)
		{
			memcpy(fMessage->fReserved, &serial, sizeof(serial));
		}

		uint64
		SenderSerial() const
		{
			uint64 serial;
			memcpy(&serial, fMessage->fReserved, sizeof(serial));
			return serial;
		}

		void
		SetWasDropped(bool wasDropped)
		{
			if (wasDropped)
				fMessage->fHeader->flags |= MESSAGE_FLAG_WAS_DROPPED;
			else
				fMessage->fHeader->flags &= ~MESSAGE_FLAG_WAS_DROPPED;
		}

		status_t
		Clear()
		{
			return fMessage->_Clear();
		}

		status_t
		InitHeader()
		{
			return fMessage->_InitHeader();
		}

		BMessage::message_header*
		GetMessageHeader()
		{
			return fMessage->fHeader;
		}

		BMessage::field_header*
		GetMessageFields()
		{
			return fMessage->fFields;
		}

		uint8*
		GetMessageData()
		{
			return fMessage->fData;
		}

		status_t
		FlattenToArea(message_header **header) const
		{
			return fMessage->_FlattenToArea(header);
		}

		status_t
		SendMessage(port_id port, team_id portOwner, int32 token,
			bigtime_t timeout, bool replyRequired, BMessenger &replyTo) const
		{
			return fMessage->_SendMessage(port, portOwner, token,
				timeout, replyRequired, replyTo);
		}

		status_t
		SendMessage(port_id port, team_id portOwner, int32 token,
			BMessage *reply, bigtime_t sendTimeout,
			bigtime_t replyTimeout) const
		{
			return fMessage->_SendMessage(port, portOwner, token,
				reply, sendTimeout, replyTimeout);
		}

		void*
		ArchivingPointer()
		{
			return fMessage->fArchivingPointer;
		}

		void
		SetArchivingPointer(void* pointer)
		{
			fMessage->fArchivingPointer = pointer;
		}

		// static methods

		static status_t
		SendFlattenedMessage(void *data, int32 size, port_id port,
			int32 token, bigtime_t timeout)
		{
			return BMessage::_SendFlattenedMessage(data, size,
				port, token, timeout);
		}

		void
		AcquireVRefsAsReceived()
		{
			fMessage->_AcquireVRefsAsReceived();
		}

		static status_t
		CollectSendBufferCaps(char* buffer, port_cap_in** outCaps,
			size_t* outCount)
		{
			return BMessage::_CollectSendBufferCaps(buffer, outCaps,
				outCount);
		}

		static void
		RegisterAdoptedTickets(BMessage* message,
			const port_cap_out* caps, size_t count,
			const BPrivate::vref_ticket* tickets)
		{
			BMessage::_RegisterAdoptedTickets(message, caps, count, tickets);
		}

		static void
		StaticInit()
		{
			BMessage::_StaticInit();
		}

		static void
		StaticReInitForkedChild()
		{
			BMessage::_StaticReInitForkedChild();
		}

		static void
		StaticCleanup()
		{
			BMessage::_StaticCleanup();
		}

		static void
		StaticCacheCleanup()
		{
			BMessage::_StaticCacheCleanup();
		}

	private:
		BMessage* fMessage;
};

#endif	// _MESSAGE_PRIVATE_H_
