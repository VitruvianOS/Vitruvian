/*
 *  Copyright 2018-2026, Dario Casalinuovo. All rights reserved.
 *  Distributed under the terms of the LGPL License.
 */

#ifndef _LIBROOT2_TEAM
#define _LIBROOT2_TEAM

#include <OS.h>
#include <libudev.h>

#include <support/BranchHints.h>


namespace BKernelPrivate {


class Team
{
public:
	static void			InitTeam();

	static inline int	GetNexusDescriptor();
	static inline int	GetAreaDescriptor();
	static int			GetVRefDescriptor(dev_t* dev = NULL);
	static int			GetNodeMonitorDescriptor();
	static struct udev*	GetUDev();

	static mode_t		GetUmask();
	static int32		GetCPUCount();

	static thread_id	LoadImage(int32 argc, const char** argv,
							const char** envp, int* _execStatusFd = NULL,
							bool detached = false);

	static void 		ReinitChildAtFork();
};


extern int gNexus __attribute__((visibility("hidden")));
extern int gNexusArea __attribute__((visibility("hidden")));
void OpenNexusDevices() __attribute__((visibility("hidden"), noinline, cold));


inline int
Team::GetNexusDescriptor()
{
	if (unlikely(gNexus < 0))
		OpenNexusDevices();

	return gNexus;
}


inline int
Team::GetAreaDescriptor()
{
	if (unlikely(gNexusArea < 0))
		OpenNexusDevices();

	return gNexusArea;
}


// Cached find_thread(NULL) invalidation; defined in thread.cpp.
// Must be called first thing in Team::ReinitChildAtFork(), before any
// code that may call find_thread(NULL) and re-cache the parent's tid.
void ResetCachedThreadId();

// Drops waiter counts copied from the parent.
void ReinitSemsAfterFork();

// True for a detached load_image child; wait_for_thread() refuses it.
bool loaded_pid_is_detached(pid_t pid);

// Kill a detached child if the reaper has not collected it.
status_t kill_detached_child(thread_id id);


}


#endif
