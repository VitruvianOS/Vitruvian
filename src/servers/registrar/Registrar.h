//------------------------------------------------------------------------------
//	Copyright (c) 2001-2002, Haiku
//
//	Permission is hereby granted, free of charge, to any person obtaining a
//	copy of this software and associated documentation files (the "Software"),
//	to deal in the Software without restriction, including without limitation
//	the rights to use, copy, modify, merge, publish, distribute, sublicense,
//	and/or sell copies of the Software, and to permit persons to whom the
//	Software is furnished to do so, subject to the following conditions:
//
//	The above copyright notice and this permission notice shall be included in
//	all copies or substantial portions of the Software.
//
//	THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
//	IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
//	FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//	AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
//	LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
//	FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
//	DEALINGS IN THE SOFTWARE.
//
//	File Name:		Registrar.h
//	Author:			Ingo Weinhold (bonefish@users.sf.net)
//	Description:	Registrar application.
//------------------------------------------------------------------------------
#ifndef REGISTRAR_H
#define REGISTRAR_H

#include <Messenger.h>
#include <Server.h>


class AuthenticationManager;
class ClipboardHandler;
class DisplayResumeGuard;
class DiskDeviceManager;
class EventQueue;
class LogindBridge;
class MessageEvent;
class MessageRunnerManager;
class MIMEManager;
class PackageWatchingManager;
class ShutdownProcess;

class TRoster;


class Registrar : public BServer {
public:
	Registrar(status_t *error);
	virtual ~Registrar();

	virtual void MessageReceived(BMessage *message);
	virtual void ReadyToRun();
	virtual bool QuitRequested();

	EventQueue *GetEventQueue() const;

	static Registrar *App();

private:
	void _MessageReceived(BMessage *message);
	void _HandleShutDown(BMessage *message);
	status_t _CreateShutdownProcess(BMessage *request);
	void _HandleIsShutDownInProgress(BMessage *message) const;
	void _HandleRequestSleep(BMessage *message);
	void _HandleIsSleepAvailable(BMessage *message) const;
	void _HandleLogindPrepareForShutdown(BMessage *message);
	void _HandleLogindPrepareForSleep(BMessage *message);
	void _HandleSleepTimer(BMessage *message);
	void _NotifySleep(bigtime_t deadline) const;
	void _ShowSleepWindow(bool hibernate);
	void _ShowSleepFailure(bool hibernate, const char *reason);
	void _CheckBattery();
	void _HandleLogindSessionLock(BMessage *message) const;
	bool _RequestScreenLockAsync(bool automatic, int32 cycle) const;
	void _RequestScreenLockForSleep() const;

	TRoster					*fRoster;
	ClipboardHandler		*fClipboardHandler;
	MIMEManager				*fMIMEManager;
	EventQueue				*fEventQueue;
	MessageEvent			*fSanityCheckEvent;
		// re-armed after each fire; reaps stale roster/pre-reg entries
	MessageRunnerManager	*fMessageRunnerManager;
	ShutdownProcess			*fShutdownProcess;
	AuthenticationManager	*fAuthenticationManager;
	PackageWatchingManager	*fPackageWatchingManager;
	LogindBridge			*fLogindBridge;
	DisplayResumeGuard		*fDisplayGuard;

	BMessenger				fSleepWindow;
	int32					fSleepCycle;
	bool					fSleepHibernate;
	bigtime_t				fSleepClockOffset;
	bool					fSleepNotified;
	bool					fSleepRequestHibernate;
	bigtime_t				fSleepRequestTime;
	bool					fBatteryActed;
};

#endif	// REGISTRAR_H
