// Copyright 2026, Dario Casalinuovo. All rights reserved.
// Tests for the user_sem functions

#include <support/UserSemaphore.h>
#include <OS.h>

#include <thread>

#include <catch2/catch_test_macros.hpp>

#include <ThreadedTest.h>


TEST_CASE("user_sem: initial count", "[UserSemaphore][support]")
{
	user_sem sem;
	user_sem_init(&sem, 2);

	CHECK(user_sem_acquire(&sem, 0) == B_OK);
	CHECK(user_sem_acquire(&sem, 0) == B_OK);
	CHECK(user_sem_acquire(&sem, 0) == B_WOULD_BLOCK);

	user_sem_delete(&sem);
}


TEST_CASE("user_sem: release and acquire", "[UserSemaphore][support]")
{
	user_sem sem;
	user_sem_init(&sem, 0);

	CHECK(user_sem_acquire(&sem, 0) == B_WOULD_BLOCK);

	user_sem_release(&sem);
	user_sem_release(&sem);
	CHECK(user_sem_acquire(&sem, 0) == B_OK);
	CHECK(user_sem_acquire(&sem, 1000) == B_OK);
	CHECK(user_sem_acquire(&sem, 0) == B_WOULD_BLOCK);

	user_sem_delete(&sem);
}


TEST_CASE("user_sem: timeout", "[UserSemaphore][support]")
{
	user_sem sem;
	user_sem_init(&sem, 0);

	bigtime_t start = system_time();
	CHECK(user_sem_acquire(&sem, 50000) == B_TIMED_OUT);
	CHECK(system_time() - start >= 40000);

	user_sem_release(&sem);
	CHECK(user_sem_acquire(&sem, 0) == B_OK);

	user_sem_delete(&sem);
}


TEST_CASE("user_sem: release wakes a blocked waiter", "[UserSemaphore][support]")
{
	user_sem sem;
	user_sem_init(&sem, 0);

	std::thread releaser([&]() {
		snooze(30000);
		user_sem_release(&sem);
	});
	CHECK(user_sem_acquire(&sem, B_INFINITE_TIMEOUT) == B_OK);
	releaser.join();

	user_sem_delete(&sem);
}


TEST_CASE("user_sem: delete fails waiters and later calls",
	"[UserSemaphore][support]")
{
	user_sem sem;
	user_sem_init(&sem, 0);

	status_t result = B_OK;
	std::thread waiter([&]() {
		result = user_sem_acquire(&sem, B_INFINITE_TIMEOUT);
	});
	snooze(30000);
	user_sem_delete(&sem);
	waiter.join();

	CHECK(result == B_BAD_SEM_ID);
	CHECK(user_sem_acquire(&sem, 0) == B_BAD_SEM_ID);
	user_sem_release(&sem);
	CHECK(user_sem_acquire(&sem, 0) == B_BAD_SEM_ID);
}


TEST_CASE("user_sem: units are conserved across threads",
	"[UserSemaphore][support]")
{
	static const int kThreads = 4;
	static const int kIterations = 2000;

	user_sem sem;
	user_sem_init(&sem, 1);
	int counter = 0;

	ThreadedTest test;
	for (int i = 0; i < kThreads; i++) {
		test.AddThread("worker", [&]() {
			for (int j = 0; j < kIterations; j++) {
				THREAD_REQUIRE(user_sem_acquire(&sem, B_INFINITE_TIMEOUT)
					== B_OK);
				counter++;
				user_sem_release(&sem);
			}
		});
	}
	test.Run();

	CHECK(counter == kThreads * kIterations);
	CHECK(user_sem_acquire(&sem, 0) == B_OK);
	CHECK(user_sem_acquire(&sem, 0) == B_WOULD_BLOCK);

	user_sem_delete(&sem);
}
