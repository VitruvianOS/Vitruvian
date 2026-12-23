// accel_buffer_host_test — host-runnable tests for the buffer layer.
//
// Runs on a plain Linux container (memfd, fork, poll; no /dev/nexus,
// no /dev/dri needed). Compile line (from the tree root):
//
//   c++ -std=gnu++17 -O1 -g -DVOS_BUFFER_HOST \
//     -include headers/build/LinuxBuildCompatibility.h \
//     -I headers -I headers/os -I headers/os/support -I headers/os/kernel \
//     -I headers/os/storage -I headers/os/interface -I headers/config \
//     -I headers/private \
//     src/kits/accel/Buffer.cpp src/kits/accel/BufferFence.cpp \
//     src/kits/accel/BufferBackend.cpp src/kits/accel/AreaBackend.cpp \
//     src/kits/support/Referenceable.cpp \
//     src/tests/vos/accel/accel_buffer_host_test.cpp \
//     -o accel_buffer_host_test

#include <accel/AreaBackend.h>
#include <accel/Buffer.h>
#include <accel/BufferFence.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>


// libbe normally provides this; the host test only needs the symbol
// so Referenceable.cpp links.
void
debugger(const char*)
{
	abort();
}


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


static void
testCreateMapWriteRead()
{
	AreaBackend backend;
	CHECK("area backend init", backend.Init());

	BBufferDescriptor desc;
	memset(&desc, 0, sizeof(desc));
	desc.width = 64;
	desc.height = 32;
	desc.colorSpace = B_RGBA32;
	desc.fourcc = B_BUFFER_FOURCC_AR24;
	desc.modifier = B_BUFFER_MOD_UNKNOWN;
	desc.usage = B_BUFFER_CPU_READ | B_BUFFER_CPU_WRITE;
	desc.area = -1;

	status_t error = B_OK;
	BBuffer* buffer = backend.CreateBuffer(desc, &error);
	CHECK("create buffer", error);
	if (buffer == NULL)
		return;

	CHECK("buffer valid", buffer->IsValid() ? B_OK : B_ERROR);
	printf("     backend=%s stride=%u fd=%d\n", buffer->BackendName(),
		buffer->Stride(), buffer->Fd());

	void* bits = buffer->BeginCpuAccess(true);
	CHECK("begin cpu write", bits != NULL ? B_OK : B_ERROR);
	if (bits != NULL) {
		memset(bits, 0xAB, (size_t)buffer->Stride() * buffer->Height());
		CHECK("end cpu write", buffer->EndCpuAccess(true));
	}

	bits = buffer->BeginCpuAccess(false);
	CHECK("begin cpu read", bits != NULL ? B_OK : B_ERROR);
	if (bits != NULL) {
		uint8_t* pixels = (uint8_t*)bits;
		CHECK("pixels survived",
			pixels[0] == 0xAB && pixels[100] == 0xAB ? B_OK : B_ERROR);
		CHECK("end cpu read", buffer->EndCpuAccess(false));
	}

	buffer->ReleaseReference();
}


static void
testExportImport()
{
	AreaBackend backend;
	backend.Init();

	BBufferDescriptor desc;
	memset(&desc, 0, sizeof(desc));
	desc.width = 16;
	desc.height = 16;
	desc.colorSpace = B_RGBA32;
	desc.usage = B_BUFFER_CPU_READ | B_BUFFER_CPU_WRITE;
	desc.area = -1;

	status_t error = B_OK;
	BBuffer* producer = backend.CreateBuffer(desc, &error);
	if (producer == NULL) {
		printf("FAIL export/import: no producer buffer\n");
		sFailures++;
		return;
	}

	BBufferDescriptor wire;
	CHECK("export descriptor", producer->Export(&wire));

	// The consumer side: same contract shape, fd already valid, so a
	// message carrying the descriptor carries the pixels.
	status_t importError = B_OK;
	BBuffer* consumer = backend.ImportBuffer(wire, &importError);
	CHECK("import descriptor", importError);
	if (consumer == NULL) {
		producer->ReleaseReference();
		return;
	}

	void* writeBits = producer->BeginCpuAccess(true);
	void* readBits = consumer->BeginCpuAccess(false);
	if (writeBits != NULL && readBits != NULL) {
		memset(writeBits, 0x5A, (size_t)producer->Stride()
			* producer->Height());
		uint8_t* seen = (uint8_t*)readBits;
		CHECK("same pages, no copy",
			seen[0] == 0x5A && seen[64] == 0x5A ? B_OK : B_ERROR);
	} else
		sFailures++;

	if (writeBits != NULL)
		producer->EndCpuAccess(true);
	if (readBits != NULL)
		consumer->EndCpuAccess(false);

	consumer->ReleaseReference();
	producer->ReleaseReference();
}


static void
testForkShare()
{
	AreaBackend backend;
	backend.Init();

	BBufferDescriptor desc;
	memset(&desc, 0, sizeof(desc));
	desc.width = 32;
	desc.height = 8;
	desc.colorSpace = B_RGBA32;
	desc.usage = B_BUFFER_CPU_READ | B_BUFFER_CPU_WRITE;
	desc.area = -1;

	status_t error = B_OK;
	BBuffer* buffer = backend.CreateBuffer(desc, &error);
	if (buffer == NULL) {
		printf("FAIL fork share: no buffer\n");
		sFailures++;
		return;
	}

	BBufferDescriptor wire;
	buffer->Export(&wire);

	pid_t child = fork();
	if (child == 0) {
		// The child inherits the descriptor table, exactly like a
		// peer that received the fd over the message link.
		AreaBackend local;
		local.Init();
		status_t childError = B_OK;
		BBuffer* theirs = local.ImportBuffer(wire, &childError);
		if (theirs == NULL)
			_exit(2);
		void* bits = theirs->BeginCpuAccess(true);
		if (bits == NULL)
			_exit(3);
		memset(bits, 0x77, (size_t)theirs->Stride() * theirs->Height());
		theirs->EndCpuAccess(true);
		_exit(0);
	}

	int status = 0;
	waitpid(child, &status, 0);
	CHECK("child wrote through the shared fd",
		WIFEXITED(status) && WEXITSTATUS(status) == 0 ? B_OK : B_ERROR);

	void* bits = buffer->BeginCpuAccess(false);
	if (bits != NULL) {
		uint8_t* pixels = (uint8_t*)bits;
		CHECK("parent sees the child's pixels",
			pixels[0] == 0x77 && pixels[200] == 0x77 ? B_OK : B_ERROR);
		buffer->EndCpuAccess(false);
	} else
		sFailures++;

	buffer->ReleaseReference();
}


static void
testFences()
{
	BBufferFence* nullFence = BBufferFence::CreateNull();
	CHECK("null fence created", nullFence != NULL ? B_OK : B_ERROR);
	if (nullFence != NULL) {
		CHECK("null fence is signaled", nullFence->IsSignaled() ? B_OK
			: B_ERROR);
		CHECK("null fence wait", nullFence->Wait(0));
		BBufferFence* merged = nullFence->Merge(NULL);
		CHECK("null merge absorbs", merged == nullFence ? B_OK : B_ERROR);
		nullFence->ReleaseReference();
	}

	// A pipe is pollable like a sync_file; this exercises the wait
	// loop end to end without pretending to be a kernel fence.
	int fds[2];
	if (pipe(fds) == 0) {
		BBufferFence* fence = BBufferFence::ImportFd(fds[0], false);
		CHECK("import pollable fd", fence != NULL ? B_OK : B_ERROR);
		if (fence != NULL) {
			CHECK("wait times out while unsignaled",
				fence->Wait(1000) == B_TIMED_OUT ? B_OK : B_ERROR);
			char byte = 1;
			write(fds[1], &byte, 1);
			CHECK("wait returns when signaled", fence->Wait(1000));
			fence->ReleaseReference();
		}
		close(fds[0]);
		close(fds[1]);
	} else
		sFailures++;

	// Real sync_file fences need a dma_fence source (sw_sync on a
	// debug kernel). Absent here: runtime stays UNKNOWN, not failed.
	if (access("/sys/kernel/debug/sw_sync", F_OK) == 0
			|| access("/dev/sw_sync", F_OK) == 0)
		printf("ok   sw_sync present (sync_file runtime testable)\n");
	else
		printf("note sync_file runtime: UNKNOWN (no sw_sync source)\n");
}


static void
testCopyFloor()
{
	// Sizes the win: one 1080p BGRA memcpy (what the GL readback path
	// paid per copy) versus wrapping an fd, which costs microseconds
	// and no pixel traffic at all.
	const size_t kSize = (size_t)1920 * 1080 * 4;
	uint8_t* src = new uint8_t[kSize];
	uint8_t* dst = new uint8_t[kSize];
	memset(src, 0x33, kSize);

	using clock = std::chrono::steady_clock;
	auto start = clock::now();
	memcpy(dst, src, kSize);
	auto mid = clock::now();
	long memcpyUs = (long)std::chrono::duration_cast<
		std::chrono::microseconds>(mid - start).count();

	AreaBackend backend;
	backend.Init();
	BBufferDescriptor desc;
	memset(&desc, 0, sizeof(desc));
	desc.width = 1920;
	desc.height = 1080;
	desc.colorSpace = B_RGBA32;
	desc.usage = B_BUFFER_CPU_READ | B_BUFFER_CPU_WRITE;
	desc.area = -1;
	status_t error = B_OK;
	BBuffer* buffer = backend.CreateBuffer(desc, &error);
	start = clock::now();
	BBufferDescriptor wire;
	if (buffer != NULL)
		buffer->Export(&wire);
	mid = clock::now();
	long wrapUs = (long)std::chrono::duration_cast<
		std::chrono::microseconds>(mid - start).count();
	if (buffer != NULL)
		buffer->ReleaseReference();

	printf("copy floor 1080p: memcpy %ld us, fd wrap %ld us\n",
		memcpyUs, wrapUs);
	printf("     GL view path before: map+memcpy+blit+dirty blit; "
		"after: blit+dirty blit\n");

	delete[] src;
	delete[] dst;
}


int
main()
{
	printf("== accel buffer host test ==\n");
	testCreateMapWriteRead();
	testExportImport();
	testForkShare();
	testFences();
	testCopyFloor();

	if (sFailures == 0) {
		printf("PASS: 0 failure(s)\n");
		return 0;
	}
	printf("FAIL: %d failure(s)\n", sFailures);
	return 1;
}
