// Independent correctness and concurrency tests for the global file table.
// The official filesystem tests remain unchanged.
extern "C" {
#include <fs/file.h>
}

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <vector>

namespace {

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "file_table_test: %s\n", message);
        std::exit(1);
    }
}

void require_fresh(const File *file)
{
    require(file != nullptr, "allocation failed before exhaustion");
    require(file->ref == 1, "new file reference count is not one");
    require(file->type == File::FD_NONE, "new file type is not FD_NONE");
    require(!file->readable && !file->writable,
            "new file retained access flags");
    require(file->flags == 0 && file->off == 0,
            "new file retained status flags or offset");
    require(file->next_free == nullptr, "allocated file retained a free link");
}

void test_exhaustion_and_reuse()
{
    init_ftable();
    std::vector<File *> files;
    files.reserve(NFILE);
    for (usize i = 0; i < NFILE; i++) {
        File *file = file_alloc();
        require_fresh(file);
        files.push_back(file);
    }
    require(file_alloc() == nullptr, "full file table allocated another file");
    require(file_alloc() == nullptr, "exhaustion changed the free stack");

    // Dirty only fields that FD_NONE cleanup does not interpret, then verify
    // that allocation restores the complete public state.
    files[0]->readable = true;
    files[0]->writable = true;
    files[0]->flags = O_APPEND | O_NONBLOCK;
    files[0]->off = 12345;
    file_close(files[0]);
    file_close(files[1]);
    File *reused = file_alloc();
    require_fresh(reused);
    require(reused == files[1], "retired slots were not reused as a LIFO stack");
    require(reused != files[0], "a live slot was returned twice");
    file_close(reused);
    reused = file_alloc();
    require_fresh(reused);
    require(reused == files[1], "closing the stack head did not reuse that slot");
    File *remaining = file_alloc();
    require(remaining == files[0], "free stack lost the second retired slot");
    file_close(remaining);

    // Reference counting must delay publication to the free stack.
    File *duplicated = file_alloc();
    require(file_dup(duplicated) == duplicated && duplicated->ref == 2,
            "file_dup did not increment the reference count");
    file_close(duplicated);
    require(file_alloc() == nullptr, "duplicated file was freed prematurely");
    file_close(duplicated);
    require(file_alloc() == duplicated, "final close did not retire the file");
    file_close(duplicated);
    file_close(reused);

    std::printf("file_table_exhaustion: capacity=%d recycled=LIFO dup=delayed\n",
                NFILE);
}

void test_complete_drain()
{
    init_ftable();
    std::vector<File *> files;
    files.reserve(NFILE);
    for (usize i = 0; i < NFILE; i++)
        files.push_back(file_alloc());

    // Interleave closes so the free stack must preserve every retired slot.
    for (usize i = 0; i < NFILE; i += 3)
        file_close(files[i]);
    for (usize i = 1; i < NFILE; i += 3)
        file_close(files[i]);
    for (usize i = 2; i < NFILE; i += 3)
        file_close(files[i]);

    std::unordered_set<File *> unique;
    for (usize i = 0; i < NFILE; i++) {
        File *file = file_alloc();
        require_fresh(file);
        require(unique.insert(file).second, "free stack returned a duplicate slot");
    }
    require(file_alloc() == nullptr, "drained file table did not exhaust");
    require(unique.size() == NFILE, "free stack lost a file slot");
    for (File *file : unique)
        file_close(file);
    std::printf("file_table_drain: unique=%zu exhaustion=OK\n", unique.size());
}

void test_concurrent_reuse()
{
    init_ftable();
    constexpr usize workers = 8;
    constexpr usize rounds = 5000;
    std::atomic<bool> start{false};
    std::atomic<usize> failures{0};
    std::mutex live_lock;
    std::unordered_set<File *> live;
    std::vector<std::thread> threads;

    for (usize worker = 0; worker < workers; worker++) {
        threads.emplace_back([&, worker] {
            while (!start.load(std::memory_order_acquire))
                std::this_thread::yield();
            for (usize round = 0; round < rounds; round++) {
                File *file = file_alloc();
                if (file == nullptr || file->ref != 1 ||
                    file->type != File::FD_NONE || file->flags != 0 ||
                    file->off != 0) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                    if (file != nullptr)
                        file_close(file);
                    continue;
                }
                {
                    std::lock_guard<std::mutex> guard(live_lock);
                    if (!live.insert(file).second)
                        failures.fetch_add(1, std::memory_order_relaxed);
                }
                if ((round + worker) % 32 == 0)
                    std::this_thread::yield();
                {
                    std::lock_guard<std::mutex> guard(live_lock);
                    if (live.erase(file) != 1)
                        failures.fetch_add(1, std::memory_order_relaxed);
                }
                file_close(file);
            }
        });
    }

    start.store(true, std::memory_order_release);
    for (auto &thread : threads)
        thread.join();
    require(failures.load(std::memory_order_relaxed) == 0,
            "concurrent allocation returned invalid or duplicate live slots");
    require(live.empty(), "concurrent test leaked a live file");

    // A full post-stress drain detects lost or duplicated free-list nodes.
    std::unordered_set<File *> all;
    for (usize i = 0; i < NFILE; i++) {
        File *file = file_alloc();
        require(file != nullptr, "post-stress file table exhausted early");
        require(all.insert(file).second, "post-stress free list duplicated a slot");
    }
    require(file_alloc() == nullptr && all.size() == NFILE,
            "post-stress file table has wrong capacity");
    for (File *file : all)
        file_close(file);
    std::printf("file_table_concurrent: workers=%zu rounds=%zu allocations=%zu "
                "duplicates=0 post_stress=%zu\n",
                workers, rounds, workers * rounds, all.size());
}

} // namespace

int main()
{
    test_exhaustion_and_reuse();
    test_complete_drain();
    test_concurrent_reuse();
    std::printf("file_table_test: OK\n");
    return 0;
}
