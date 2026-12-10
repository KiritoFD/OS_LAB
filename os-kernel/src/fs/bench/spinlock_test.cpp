// Correctness and focused benchmark for the real common/spinlock.c.
extern "C" {
#include <common/spinlock.h>
}

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "spinlock_test: %s\n", message);
        std::exit(1);
    }
}

void report(const char *name, usize operations, Clock::time_point start,
            Clock::time_point finish)
{
    const double nanoseconds =
        std::chrono::duration<double, std::nano>(finish - start).count();
    std::printf("%s: %.3f ns/op, operations=%llu\n", name,
                nanoseconds / operations,
                static_cast<unsigned long long>(operations));
}

void check_basic()
{
    SpinLock lock;
    init_spinlock(&lock);
    require(lock.locked == false, "initial state");
    require(try_acquire_spinlock(&lock), "first acquisition");
    require(!try_acquire_spinlock(&lock), "held acquisition must fail");
    require(lock.locked, "failed attempt must preserve ownership");
    release_spinlock(&lock);
    require(!lock.locked, "release state");
    require(try_acquire_spinlock(&lock), "reacquisition");
    release_spinlock(&lock);
    std::puts("spinlock_basic: acquire fail preserve release OK");
}

void check_concurrent()
{
    constexpr int workers = 8;
    constexpr usize rounds = 2500;
    SpinLock lock;
    init_spinlock(&lock);
    usize counter = 0;
    std::atomic<int> ready{0};
    std::atomic<bool> start{false};
    std::vector<std::thread> threads;
    for (int i = 0; i < workers; i++) {
        threads.emplace_back([&] {
            ready.fetch_add(1, std::memory_order_release);
            while (!start.load(std::memory_order_acquire))
                std::this_thread::yield();
            for (usize j = 0; j < rounds; j++) {
                acquire_spinlock(&lock);
                usize old = counter;
                std::this_thread::yield();
                counter = old + 1;
                release_spinlock(&lock);
            }
        });
    }
    while (ready.load(std::memory_order_acquire) != workers)
        std::this_thread::yield();
    start.store(true, std::memory_order_release);
    for (auto &thread : threads)
        thread.join();
    require(counter == workers * rounds, "lost critical-section update");
    std::printf("spinlock_concurrent: workers=%d rounds=%llu updates=%llu OK\n",
                workers, static_cast<unsigned long long>(rounds),
                static_cast<unsigned long long>(counter));
}

void check_handoff()
{
    constexpr usize transfers = 10000;
    SpinLock lock;
    init_spinlock(&lock);
    std::mutex turn_mutex;
    std::condition_variable turn_cv;
    usize turn = 0;
    usize produced = 0;
    usize consumed = 0;
    std::thread consumer([&] {
        for (usize i = 0; i < transfers; i++) {
            std::unique_lock<std::mutex> guard(turn_mutex);
            turn_cv.wait(guard, [&] { return turn >= i + 1; });
            guard.unlock();
            acquire_spinlock(&lock);
            consumed++;
            release_spinlock(&lock);
        }
    });
    for (usize i = 0; i < transfers; i++) {
        acquire_spinlock(&lock);
        produced++;
        release_spinlock(&lock);
        {
            std::lock_guard<std::mutex> guard(turn_mutex);
            turn = i + 1;
        }
        turn_cv.notify_one();
    }
    consumer.join();
    require(produced == transfers && consumed == transfers, "handoff count");
    std::printf("spinlock_handoff: transfers=%llu produced=%llu consumed=%llu OK\n",
                static_cast<unsigned long long>(transfers),
                static_cast<unsigned long long>(produced),
                static_cast<unsigned long long>(consumed));
}

void bench_steady()
{
    constexpr usize operations = 10000000;
    SpinLock lock;
    init_spinlock(&lock);
    const auto start = Clock::now();
    for (usize i = 0; i < operations; i++) {
        acquire_spinlock(&lock);
        release_spinlock(&lock);
    }
    const auto finish = Clock::now();
    report("spinlock_steady", operations, start, finish);
}

void bench_held()
{
    constexpr usize operations = 1000000;
    SpinLock lock;
    init_spinlock(&lock);
    require(try_acquire_spinlock(&lock), "held setup acquisition");
    const auto start = Clock::now();
    for (usize i = 0; i < operations; i++) {
        if (try_acquire_spinlock(&lock))
            std::abort();
    }
    const auto finish = Clock::now();
    release_spinlock(&lock);
    report("spinlock_held", operations, start, finish);
}

void bench_contended()
{
    constexpr int workers = 8;
    constexpr usize rounds = 50000;
    SpinLock lock;
    init_spinlock(&lock);
    usize counter = 0;
    std::atomic<int> ready{0};
    std::atomic<bool> start{false};
    std::vector<std::thread> threads;
    for (int i = 0; i < workers; i++) {
        threads.emplace_back([&] {
            ready.fetch_add(1, std::memory_order_release);
            while (!start.load(std::memory_order_acquire))
                std::this_thread::yield();
            for (usize j = 0; j < rounds; j++) {
                acquire_spinlock(&lock);
                counter++;
                release_spinlock(&lock);
            }
        });
    }
    while (ready.load(std::memory_order_acquire) != workers)
        std::this_thread::yield();
    const auto begin = Clock::now();
    start.store(true, std::memory_order_release);
    for (auto &thread : threads)
        thread.join();
    const auto finish = Clock::now();
    require(counter == workers * rounds, "benchmark lost update");
    report("spinlock_contended", workers * rounds, begin, finish);
}

} // namespace

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const bool check_only = argc == 2 && std::string(argv[1]) == "--check";
    check_basic();
    check_concurrent();
    check_handoff();
    if (!check_only) {
        bench_steady();
        bench_held();
        bench_contended();
    }
    std::puts("spinlock_test: OK");
    return 0;
}
