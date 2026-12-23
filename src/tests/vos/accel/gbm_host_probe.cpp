// gbm_host_probe — GBM backend probe on the host.
//
// Without /dev/dri (plain container) Init must fail cleanly and the
// backend must be skippable; with a render node it must initialise.
// Compile line is in ../build_and_run.sh.

#include "GbmBackend.h"

#include <stdio.h>
#include <unistd.h>

void
debugger(const char*)
{
	abort();
}


int
main()
{
	bool hasDri = access("/dev/dri/renderD128", F_OK) == 0
		|| access("/dev/dri/card0", F_OK) == 0;

	GbmBackend backend;
	status_t error = backend.Init();
	printf("gbm probe: Init -> %ld (render node present: %d)\n",
		(long)error, (int)hasDri);

	if (!hasDri) {
		if (error == B_OK) {
			printf("FAIL probe succeeded without a device\n");
			return 1;
		}
		printf("ok   probe refuses cleanly without /dev/dri "
			"(roster falls back to the area floor)\n");
		return 0;
	}

	if (error != B_OK) {
		printf("FAIL probe failed with a render node: %ld\n", (long)error);
		return 1;
	}
	printf("ok   probe initialised on the render node, caps=0x%x\n",
		backend.Capabilities());
	backend.Shutdown();
	return 0;
}
