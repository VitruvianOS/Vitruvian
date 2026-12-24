// Copyright 2026, Dario Casalinuovo. All rights reserved.
// Tests for BSharedRWLocker, on a state word in ordinary memory

#include <SharedRWLocker.h>
#include <OS.h>

#include <atomic>
#include <thread>

#include <catch2/catch_test_macros.hpp>

#include <ThreadedTest.h>


TEST_CASE("BSharedRWLocker: unattached", "[BSharedRWLocker][support]")
{
	BSharedRWLocker locker;
	CHECK(!locker.ReadLock());
	CHECK(!locker.WriteLock());
	CHECK(locker.ReadLockWithTimeout(0) == B_BAD_VALUE);
	CHECK(locker.WriteLockWithTimeout(0) == B_BAD_VALUE);
	CHECK(!locker.IsReadLocked());
	CHECK(!locker.IsWriteLocked());
	CHECK(!locker.IsDead());
}


TEST_CASE("BSharedRWLocker: readers share", "[BSharedRWLocker][support]")
{
	shared_rw_lock_state state = {};
	BSharedRWLocker a(&state);
	BSharedRWLocker b(&state);

	REQUIRE(a.ReadLock());
	REQUIRE(b.ReadLock());
	CHECK(a.IsReadLocked());
	CHECK(!a.IsWriteLocked());

	a.ReadUnlock();
	CHECK(b.IsReadLocked());
	b.ReadUnlock();
	CHECK(!b.IsReadLocked());
}


TEST_CASE("BSharedRWLocker: writer excludes readers and writers",
	"[BSharedRWLocker][support]")
{
	shared_rw_lock_state state = {};
	BSharedRWLocker a(&state);
	BSharedRWLocker b(&state);

	REQUIRE(a.WriteLock());
	CHECK(a.IsWriteLocked());
	CHECK(b.ReadLockWithTimeout(20000) == B_TIMED_OUT);
	CHECK(b.WriteLockWithTimeout(20000) == B_TIMED_OUT);
	CHECK(b.ReadLockWithTimeout(0) == B_WOULD_BLOCK);
	a.WriteUnlock();
	CHECK(!a.IsWriteLocked());

	CHECK(b.WriteLockWithTimeout(0) == B_OK);
	b.WriteUnlock();
}


TEST_CASE("BSharedRWLocker: reader excludes writer",
	"[BSharedRWLocker][support]")
{
	shared_rw_lock_state state = {};
	BSharedRWLocker a(&state);
	BSharedRWLocker b(&state);

	REQUIRE(a.ReadLock());
	CHECK(b.WriteLockWithTimeout(20000) == B_TIMED_OUT);
	a.ReadUnlock();

	CHECK(b.WriteLockWithTimeout(0) == B_OK);
	b.WriteUnlock();
	CHECK(state.fState == 0);
}


TEST_CASE("BSharedRWLocker: waiting writer is woken",
	"[BSharedRWLocker][support]")
{
	shared_rw_lock_state state = {};
	BSharedRWLocker reader(&state);
	BSharedRWLocker writer(&state);

	REQUIRE(reader.ReadLock());
	std::thread releaser([&]() {
		snooze(30000);
		reader.ReadUnlock();
	});
	CHECK(writer.WriteLock());
	writer.WriteUnlock();
	releaser.join();
}


TEST_CASE("BSharedRWLocker: readers and writers never overlap",
	"[BSharedRWLocker][support]")
{
	static const int kIterations = 3000;

	shared_rw_lock_state state = {};
	int value = 0;
	std::atomic<int> writers(0);

	ThreadedTest test;
	for (int i = 0; i < 2; i++) {
		test.AddThread("writer", [&]() {
			BSharedRWLocker locker(&state);
			for (int j = 0; j < kIterations; j++) {
				THREAD_REQUIRE(locker.WriteLock());
				THREAD_CHECK(writers.fetch_add(1) == 0);
				value++;
				writers.fetch_sub(1);
				locker.WriteUnlock();
			}
		});
		test.AddThread("reader", [&]() {
			BSharedRWLocker locker(&state);
			for (int j = 0; j < kIterations; j++) {
				THREAD_REQUIRE(locker.ReadLock());
				THREAD_CHECK(writers.load() == 0);
				locker.ReadUnlock();
			}
		});
	}
	test.Run();

	CHECK(value == 2 * kIterations);
}


TEST_CASE("BSharedRWLocker: MarkDead", "[BSharedRWLocker][support]")
{
	shared_rw_lock_state state = {};
	BSharedRWLocker holder(&state);
	BSharedRWLocker waiter(&state);

	REQUIRE(holder.WriteLock());
	std::thread marker([&]() {
		snooze(30000);
		holder.MarkDead();
	});
	CHECK(waiter.ReadLockWithTimeout(B_INFINITE_TIMEOUT) == B_BAD_SEM_ID);
	marker.join();

	CHECK(waiter.IsDead());
	holder.WriteUnlock();
	CHECK(waiter.WriteLockWithTimeout(0) == B_BAD_SEM_ID);
	CHECK(waiter.ReadLockWithTimeout(0) == B_BAD_SEM_ID);
}
