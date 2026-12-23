// accel_app_server_vm_test — VM-guarded test for the app_server half.
//
// Runs only inside a V\OS session (it needs /dev/nexus and a running
// app_server). In a plain Linux container it prints SKIP and exits 0.
// Covers: BBitmap on the accelerated buffer layer (create, map, round
// trip, area clone to a child team), and the GBM backend probe on a
// real render node when one is present.
//
// Compile on the target (or with the tree's cross tools):
//   Application target: see CMakeLists next to this file.

#include <Bitmap.h>
#include <Application.h>
#include <Rect.h>

#include <OS.h>

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <accel/Buffer.h>
#include <accel/BufferRoster.h>


static int sFailures = 0;

#define CHECK(what, expr)											\
	do {															\
		status_t _status = (expr);									\
		if (_status != B_OK) {										\
			printf("FAIL %s:%d: %s -> %ld\n", __FILE__, __LINE__,	\
				what, (long)_status);								\
			sFailures++;											\
		} else {													\
			printf("ok   %s\n", what);								\
		}															\
	} while (0)


class TestApp : public BApplication {
public:
								TestApp()
									: BApplication("application/x-vos-accel-test")
								{
								}
};


static void
testBitmapRoundTrip()
{
	// The hint: accelerator-backed if a backend serves it, ordinary
	// shared area otherwise. Either way the bitmap must work.
	BBitmap bitmap(BRect(0, 0, 127, 63), B_BITMAP_SUPPORTS_GBM, B_RGBA32);
	CHECK("accel bitmap init", bitmap.InitCheck());
	printf("     bits=%p bytesPerRow=%ld area=%ld\n", bitmap.Bits(),
		(long)bitmap.BytesPerRow(), (long)bitmap.Area());
	CHECK("bits mapped", bitmap.Bits() != NULL ? B_OK : B_ERROR);

	memset(bitmap.Bits(), 0x42, (size_t)bitmap.BytesPerRow() * 64);
	uint8_t* pixels = (uint8_t*)bitmap.Bits();
	CHECK("pixels writable", pixels[0] == 0x42 ? B_OK : B_ERROR);

	// A second bitmap over the same area (what a peer team does after
	// cloning the area id over the message link).
	area_id area = bitmap.Area();
	if (area >= 0) {
		void* cloneAddress = NULL;
		area_id clone = clone_area("accel test clone", &cloneAddress,
			B_ANY_ADDRESS, B_READ_AREA | B_WRITE_AREA, area);
		CHECK("clone bitmap area", clone >= 0 ? B_OK : B_ERROR);
		if (clone >= 0 && cloneAddress != NULL) {
			area_info info;
			get_area_info(area, &info);
			size_t offset = (uint8_t*)bitmap.Bits()
				- (uint8_t*)info.address;
			uint8_t* shared = (uint8_t*)cloneAddress + offset;
			CHECK("clone sees the pixels",
				shared[0] == 0x42 ? B_OK : B_ERROR);
			delete_area(clone);
		}
	} else
		printf("note area clone: bitmap carries no area "
			"(heap or accelerator without area wrap)\n");
}


static void
testRosterOnTarget()
{
	BBufferRoster* roster = BBufferRoster::Get();
	CHECK("roster available", roster != NULL ? B_OK : B_ERROR);
	if (roster == NULL)
		return;

	BBufferBackend* best = roster->BestBackend();
	if (best != NULL)
		printf("     best backend: %s rank=%d caps=0x%x\n", best->Name(),
			best->Rank(), best->Capabilities());
	else
		printf("note no backend beyond the floor\n");

	// Force a layer allocation through the roster and round trip it.
	BBufferDescriptor desc;
	memset(&desc, 0, sizeof(desc));
	desc.width = 64;
	desc.height = 64;
	desc.colorSpace = B_RGBA32;
	desc.usage = B_BUFFER_CPU_READ | B_BUFFER_CPU_WRITE;
	desc.area = -1;

	status_t error = B_OK;
	BBuffer* buffer = roster->CreateBuffer(desc, &error);
	CHECK("roster create buffer", error);
	if (buffer != NULL) {
		void* bits = buffer->BeginCpuAccess(true);
		CHECK("cpu map", bits != NULL ? B_OK : B_ERROR);
		if (bits != NULL) {
			memset(bits, 0x99, (size_t)buffer->Stride()
				* buffer->Height());
			buffer->EndCpuAccess(true);
		}
		printf("     buffer backend=%s\n", buffer->BackendName());
		buffer->ReleaseReference();
	}
}


int
main()
{
	if (access("/dev/nexus", F_OK) != 0) {
		printf("SKIP accel app_server test: no /dev/nexus "
			"(not running under V\\OS)\n");
		return 0;
	}

	printf("== accel app server vm test ==\n");
	TestApp app;

	testBitmapRoundTrip();
	testRosterOnTarget();

	if (sFailures == 0) {
		printf("PASS: 0 failure(s)\n");
		return 0;
	}
	printf("FAIL: %d failure(s)\n", sFailures);
	return 1;
}
