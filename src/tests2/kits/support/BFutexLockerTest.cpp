// Copyright 2026, Dario Casalinuovo. All rights reserved.
// Tests for BFutexLocker

#include <BFutexLocker.h>
#include <OS.h>

#include <thread>

#include <catch2/catch_test_macros.hpp>

#include <ThreadedTest.h>


TEST_CASE("BFutexLocker: construction", "[BFutexLocker][support]")
{
	BFutexLocker locker;
	CHECK(locker.InitCheck() == B_OK);
	CHECK(!locker.IsLocked());
	CHECK(locker.LockingThread() < 0);

	BFutexLocker named("named");
	CHECK(named.InitCheck() == B_OK);
}


TEST_CASE("BFutexLocker: lock and unlock", "[BFutexLocker][support]")
{
	BFutexLocker locker;

	REQUIRE(locker.Lock());
	CHECK(locker.IsLocked());
	CHECK(locker.LockingThread() == find_thread(NULL));

	locker.Unlock();
	CHECK(!locker.IsLocked());
	CHECK(locker.LockingThread() < 0);

	CHECK(locker.LockWithTimeout(1000) == B_OK);
	CHECK(locker.IsLocked());
	locker.Unlock();
}


TEST_CASE("BFutexLocker: timeout under contention", "[BFutexLocker][support]")
{
	BFutexLocker locker;
	thread_id holder = find_thread(NULL);
	REQUIRE(locker.Lock());

	ThreadedTest test;
	test.AddThread("waiter", [&]() {
		THREAD_REQUIRE(locker.LockWithTimeout(20000) == B_TIMED_OUT);
		THREAD_CHECK(!locker.IsLocked());
		THREAD_CHECK(locker.LockingThread() == holder);
	});
	test.Run();

	locker.Unlock();
	CHECK(locker.LockWithTimeout(1000) == B_OK);
	locker.Unlock();
}


TEST_CASE("BFutexLocker: blocked thread gets the lock", "[BFutexLocker][support]")
{
	BFutexLocker locker;
	REQUIRE(locker.Lock());

	ThreadedTest test;
	test.AddThread("waiter", [&]() {
		THREAD_REQUIRE(locker.Lock());
		THREAD_CHECK(locker.IsLocked());
		locker.Unlock();
	});

	// The holder is the main thread, so release it from a helper below.
	std::thread releaser([&]() {
		snooze(50000);
		// Unlock is owner agnostic: it only clears the owner and wakes.
		locker.Unlock();
	});
	test.Run();
	releaser.join();

	CHECK(!locker.IsLocked());
}


TEST_CASE("BFutexLocker: mutual exclusion", "[BFutexLocker][support]")
{
	static const int kThreads = 4;
	static const int kIterations = 5000;

	BFutexLocker locker;
	int counter = 0;

	ThreadedTest test;
	for (int i = 0; i < kThreads; i++) {
		test.AddThread("incrementer", [&]() {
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
