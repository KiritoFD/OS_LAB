// Focused A/B benchmark for global file-table allocation and retirement.
extern "C" {
#include <fs/file.h>
}

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

void require(bool condition, const char *message)
{
    if (!condition) {
        std::fprintf(stderr, "file_table_bench: %s\n", message);
        std::exit(1);
    }
}

void report(const char *name, usize operations, Clock::time_point start,
            Clock::time_point finish)
{
    const double milliseconds =
        std::chrono::duration<double, std::milli>(finish - start).count();
    std::printf("%s: %.3f ms, %.3f us/op, operations=%zu\n", name,
                milliseconds, milliseconds * 1000.0 / operations, operations);
}

void run_steady()
{
    init_ftable();
    File *file = file_alloc();
    require(file != nullptr, "steady setup allocation failed");
    constexpr usize operations = 1000000;
    const auto start = Clock::now();
    for (usize i = 0; i < operations; i++) {
        file_close(file);
        file = file_alloc();
    }
    const auto finish = Clock::now();
    require(file != nullptr, "steady allocation failed");
    file_close(file);
    report("file_alloc_steady", operations, start, finish);
}

void run_tail(const char *name, usize held, usize operations)
{
    init_ftable();
    std::vector<File *> files;
    files.reserve(held);
    for (usize i = 0; i < held; i++) {
        File *file = file_alloc();
        require(file != nullptr, "tail setup allocation failed");
        files.push_back(file);
    }
    File *tail = file_alloc();
    require(tail != nullptr, "tail allocation failed");
    const auto start = Clock::now();
    for (usize i = 0; i < operations; i++) {
        file_close(tail);
        tail = file_alloc();
    }
    const auto finish = Clock::now();
    require(tail != nullptr, "measured tail allocation failed");
    file_close(tail);
    for (File *file : files)
        file_close(file);
    report(name, operations, start, finish);
}

} // namespace

int main()
{
    run_steady();
    run_tail("file_alloc_tail_32768", NFILE / 2, 10000);
    run_tail("file_alloc_tail_65535", NFILE - 1, 2000);
    return 0;
}
