/*
 * Copyright 2026, Dario Casalinuovo. All rights reserved.
 * Distributed under the terms of the MIT License.
 */
#ifndef SYSTEM_UPDATES_H
#define SYSTEM_UPDATES_H

#include <Looper.h>
#include <Messenger.h>

#include <package/PackageRoster.h>


#define kSystemUpdaterSignature "application/x-vnd.vos-SystemUpdater"

enum {
	// Reply of UpdateChecker: int32 "status", int32 "count", repeated
	// BString "name", "installed" and "candidate".
	kMsgUpdatesChecked		= 'suCk',
	// Result of the prompt alert; int32 "which", 1 means update.
	kMsgUpdatePromptDone	= 'suPd'
};


// Reads the current apt cache once, replies to the target and quits.
class UpdateChecker : public BLooper {
public:
								UpdateChecker(const BMessenger& target);
	virtual						~UpdateChecker();

	virtual	void				MessageReceived(BMessage* message);

			status_t			Start();

private:
			BMessenger			fTarget;
			VPackageRoster*		fRoster;
};


// For Store and PackageManager: check once in the background, then ask
// via a non-modal alert; the application forwards its messages to
// HandleSystemUpdateMessage().
void	StartSystemUpdateCheck();
bool	HandleSystemUpdateMessage(BMessage* message);

#endif	// SYSTEM_UPDATES_H
