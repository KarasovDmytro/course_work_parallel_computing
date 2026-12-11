#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <vector>
#include "concurrency/threadPool.h"

using namespace std;

TEST(ThreadPool, CreatesRequestedNumberOfThreads) {
    ThreadPool pool(4);

    EXPECT_EQ(pool.threadCount(), 4);
}

TEST(ThreadPool, CreatesAtLeastOneThread) {
    ThreadPool zero(0);
    ThreadPool negative(-3);

    EXPECT_EQ(zero.threadCount(), 1);
    EXPECT_EQ(negative.threadCount(), 1);
}

TEST(ThreadPool, RunsAllSubmittedTasks) {
    ThreadPool pool(4);
    atomic<int> counter{0};

    for (int i = 0; i < 1000; i++) {
        EXPECT_TRUE(pool.submit([&counter] { counter++; }));
    }
    pool.waitIdle();

    EXPECT_EQ(counter, 1000);
    EXPECT_EQ(pool.completedCount(), 1000);
    EXPECT_EQ(pool.failedCount(), 0);
}

TEST(ThreadPool, WaitIdleOnEmptyPoolReturnsImmediately) {
    ThreadPool pool(2);

    pool.waitIdle();

    EXPECT_EQ(pool.completedCount(), 0);
}

// Черга вже порожня, а задачі ще виконуються: waitIdle має чекати й на них
// (умова "tasks.empty() && activeWorkers == 0", а не лише порожня черга).
TEST(ThreadPool, WaitIdleWaitsForRunningTasks) {
    ThreadPool pool(4);
    atomic<int> finished{0};

    for (int i = 0; i < 4; i++) {
        pool.submit([&finished] {
            this_thread::sleep_for(chrono::milliseconds(100));
            finished++;
        });
    }
    // Даємо робітникам забрати задачі, щоб на момент waitIdle черга була порожня.
    this_thread::sleep_for(chrono::milliseconds(20));
    pool.waitIdle();

    EXPECT_EQ(finished, 4);
}

// Кожна задача чекає, поки стартують усі чотири. Якщо пул виконує задачі
// по одній, вони не зустрінуться, і після тайм-ауту тест впаде, а не зависне.
TEST(ThreadPool, TasksRunInParallel) {
    int threadCount = 4;
    ThreadPool pool(threadCount);
    atomic<int> started{0};
    atomic<int> met{0};

    for (int i = 0; i < threadCount; i++) {
        pool.submit([&started, &met, threadCount] {
            started++;
            chrono::steady_clock::time_point deadline = chrono::steady_clock::now() + chrono::seconds(2);
            while (started < threadCount && chrono::steady_clock::now() < deadline) {
                this_thread::sleep_for(chrono::milliseconds(1));
            }
            if (started == threadCount) {
                met++;
            }
        });
    }
    pool.waitIdle();

    EXPECT_EQ(met, threadCount);
}

// Пул з одним потоком QueryExpander використовує як чергу до LLM,
// тому задачі мають виконуватись у порядку надходження.
TEST(ThreadPool, SingleThreadRunsTasksInOrder) {
    ThreadPool pool(1);
    vector<int> order;

    for (int i = 0; i < 100; i++) {
        pool.submit([&order, i] { order.push_back(i); });
    }
    pool.waitIdle();

    ASSERT_EQ((int)order.size(), 100);
    for (int i = 0; i < 100; i++) {
        EXPECT_EQ(order[i], i);
    }
}

// Виняток у задачі рахується як невдача, а робочий потік не гине:
// з одним потоком наступні задачі можуть виконатись лише ним самим.
TEST(ThreadPool, ExceptionInTaskDoesNotStopWorker) {
    ThreadPool pool(1);
    atomic<int> counter{0};

    for (int i = 0; i < 10; i++) {
        if (i % 2 == 0) {
            pool.submit([] { throw runtime_error("task failed"); });
        } else {
            pool.submit([&counter] { counter++; });
        }
    }
    pool.waitIdle();

    EXPECT_EQ(counter, 5);
    EXPECT_EQ(pool.completedCount(), 5);
    EXPECT_EQ(pool.failedCount(), 5);
}

TEST(ThreadPool, SubmitAfterShutdownIsRejected) {
    ThreadPool pool(2);
    atomic<int> counter{0};

    pool.shutdown();
    bool accepted = pool.submit([&counter] { counter++; });

    EXPECT_FALSE(accepted);
    EXPECT_EQ(counter, 0);
}

// shutdown не викидає задачі з черги: робітник виходить лише тоді,
// коли пул зупиняється і черга порожня.
TEST(ThreadPool, ShutdownFinishesQueuedTasks) {
    ThreadPool pool(1);
    atomic<int> counter{0};

    for (int i = 0; i < 20; i++) {
        pool.submit([&counter] {
            this_thread::sleep_for(chrono::milliseconds(2));
            counter++;
        });
    }
    pool.shutdown();

    EXPECT_EQ(counter, 20);
}

TEST(ThreadPool, DestructorWaitsForQueuedTasks) {
    atomic<int> counter{0};
    {
        ThreadPool pool(2);
        for (int i = 0; i < 50; i++) {
            pool.submit([&counter] { counter++; });
        }
    }

    EXPECT_EQ(counter, 50);
}

// Кілька потоків одночасно кладуть задачі в один пул.
TEST(ThreadPool, AcceptsTasksFromManyThreads) {
    ThreadPool pool(4);
    atomic<int> counter{0};
    vector<thread> producers;

    for (int p = 0; p < 8; p++) {
        producers.emplace_back([&pool, &counter] {
            for (int i = 0; i < 1000; i++) {
                pool.submit([&counter] { counter++; });
            }
        });
    }
    for (int p = 0; p < (int)producers.size(); p++) {
        producers[p].join();
    }
    pool.waitIdle();

    EXPECT_EQ(counter, 8000);
    EXPECT_EQ(pool.completedCount(), 8000);
}

// Пул можна використовувати повторно після waitIdle.
TEST(ThreadPool, CanBeReusedAfterWaitIdle) {
    ThreadPool pool(3);
    atomic<int> counter{0};

    for (int round = 0; round < 5; round++) {
        for (int i = 0; i < 100; i++) {
            pool.submit([&counter] { counter++; });
        }
        pool.waitIdle();
        EXPECT_EQ(counter, (round + 1) * 100);
    }
}
