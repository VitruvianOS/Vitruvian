// Copyright 2026, Dario Casalinuovo. All rights reserved.
// Tests for BSharedLocker, on a state word in ordinary memory

#include <SharedLocker.h>
#include <OS.h>

#include <thread>

#include <catch2/catch_test_macros.hpp>

#include <ThreadedTest.h>


TEST_CASE("BSharedLocker: unattached", "[BSharedLocker][support]")
{
	BSharedLocker locker;
	CHECK(!locker.Lock());
	CHECK(locker.LockWithTimeout(0) == B_BAD_VALUE);
	CHECK(!locker.IsLocked());
	CHECK(!locker.IsDead());
	locker.Unlock();
}


TEST_CASE("BSharedLocker: lock and unlock", "[BSharedLocker][support]")
{
	shared_lock_state state = {};
	BSharedLocker locker(&state);

	CHECK(!locker.IsLocked());
	REQUIRE(locker.Lock());
	CHECK(locker.IsLocked());
	CHECK(state.fState != 0);

	locker.Unlock();
	CHECK(!locker.IsLocked());
	CHECK(state.fState == 0);

	CHECK(locker.LockWithTimeout(1000) == B_OK);
	locker.Unlock();
}


TEST_CASE("BSharedLocker: two lockers on one word", "[BSharedLocker][support]")
{
	shared_lock_state state = {};
	BSharedLocker a(&state);
	BSharedLocker b(&state);

	REQUIRE(a.Lock());
	CHECK(b.LockWithTimeout(0) == B_WOULD_BLOCK);
	CHECK(b.LockWithTimeout(20000) == B_TIMED_OUT);
	CHECK(!b.IsLocked());

	a.Unlock();
	CHECK(b.LockWithTimeout(0) == B_OK);
	b.Unlock();
}


TEST_CASE("BSharedLocker: waiter is woken by unlock", "[BSharedLocker][support]")
{
	shared_lock_state state = {};
	BSharedLocker a(&state);
	BSharedLocker b(&state);

	REQUIRE(a.Lock());
	std::thread releaser([&]() {
		snooze(30000);
		a.Unlock();
	});
	CHECK(b.Lock());
	b.Unlock();
	releaser.join();
}


TEST_CASE("BSharedLocker: mutual exclusion", "[BSharedLocker][support]")
{
	static const int kThreads = 4;
	static const int kIterations = 5000;

	shared_lock_state state = {};
	int counter = 0;

	ThreadedTest test;
	for (int i = 0; i < kThreads; i++) {
		test.AddThread("incrementer", [&]() {
			BSharedLocker locker(&state);
			for (int j = 0; j < kIterations; j++) {
				THREAD_REQUIRE(locker.Lock());
				counter++;
				locker.Unlock();
			}
		});
	}
	test.Run();

	CHECK(counter == kThreads * kIterations);
}


TEST_CASE("BSharedLocker: MarkDead", "[BSharedLocker][support]")
{
	shared_lock_state state = {};
	BSharedLocker holder(&state);
	BSharedLocker waiter(&state);

	REQUIRE(holder.Lock());
	std::thread marker([&]() {
		snooze(30000);
		holder.MarkDead();
	});
	CHECK(waiter.LockWithTimeout(B_INFINITE_TIMEOUT) == B_BAD_SEM_ID);
	marker.join();

	CHECK(holder.IsDead());
	CHECK(waiter.IsDead());
	holder.Unlock();
	CHECK(waiter.LockWithTimeout(0) == B_BAD_SEM_ID);
}


TEST_CASE("BSharedLocker: robust mode", "[BSharedLocker][support]")
{
	shared_robust_locker_state state;
	REQUIRE(BSharedLocker::InitRobust(&state) == B_OK);
	CHECK(BSharedLocker::InitRobust(NULL) == B_BAD_VALUE);

	BSharedLocker a;
	BSharedLocker b;
	a.SetRobust(&state);
	b.SetRobust(&state);

	REQUIRE(a.Lock());
	CHECK(a.IsLocked());
	CHECK(b.LockWithTimeout(20000) == B_TIMED_OUT);
	a.Unlock();
	CHECK(!a.IsLocked());

	CHECK(b.LockWithTimeout(0) == B_OK);
	b.Unlock();

	a.MarkDead();
	CHECK(b.IsDead());
	CHECK(b.LockWithTimeout(0) == B_BAD_SEM_ID);

	pthread_mutex_destroy(&state.fMutex);
}
