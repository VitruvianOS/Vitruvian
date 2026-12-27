/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef UPDATE_WORKER_H
#define UPDATE_WORKER_H

#include <Looper.h>
#include <Messenger.h>

#include "AptBackend.h"


enum {
	kMsgWorkerRefresh		= 'suWR',
	kMsgWorkerUpgrade		= 'suWU',
	// int32 "percent", BString "text"
	kMsgWorkerProgress		= 'suWP',
	// int32 "job" (a kMsgWorker* code), status_t "status", BString "error"
	kMsgWorkerDone			= 'suWD'
};


// Runs the blocking apt verbs off the window thread.
class UpdateWorker : public BLooper {
public:
								UpdateWorker(const BMessenger& owner);

	virtual	void				MessageReceived(BMessage* message);

private:
	static	void				_Progress(int32 percent, const char* text,
									const char* package, void* cookie);
			void				_Run(uint32 job);

			BMessenger			fOwner;
			AptBackend			fBackend;
};


#endif	// UPDATE_WORKER_H
