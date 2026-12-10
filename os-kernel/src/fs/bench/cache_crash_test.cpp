// Inject a power failure at every device write in a ten-block checkpoint.
// Recovery must expose either the complete old or complete new transaction.
extern "C" {
#include <fs/cache.h>
}

#include "../test/mock/block_device.hpp"

#include <cstdio>
#include <cstdlib>
#include <sys/wait.h>
#include <unistd.h>

namespace {

constexpr usize kBlocks = OP_MAX_NUM_BLOCKS;
constexpr usize kLogSize = 32;
constexpr usize kDataBlocks = 64;
constexpr u8 kOld = 0x11;
constexpr u8 kNew = 0x22;
constexpr usize kWrites = 2 * kBlocks + 2;
const char *kImage = "cache-crash.img";

int run_child(usize cut)
{
    initialize_mock(kLogSize, kDataBlocks);
    const usize first = sblock.num_blocks - kBlocks;
    for (usize i = 0; i < kBlocks; i++)
        std::fill_n(mock.inspect(first + i), BLOCK_SIZE, kOld);

    init_bcache(&sblock, &device);

    // Populate clean cache blocks before enabling the failure hook.
    for (usize i = 0; i < kBlocks; i++) {
        Block *b = bcache.acquire(first + i);
        bcache.release(b);
    }

    OpContext ctx;
    bcache.begin_op(&ctx);
    for (usize i = 0; i < kBlocks; i++) {
        Block *b = bcache.acquire(first + i);
        std::fill_n(b->data, BLOCK_SIZE, kNew);
        bcache.sync(&ctx, b);
        bcache.release(b);
    }

    usize writes = 0;
    mock.on_write = [&](usize, u8 *) {
        if (++writes == cut) {
            mock.offline = true;
            throw Offline("injected checkpoint failure");
        }
    };
    try {
        bcache.end_op(&ctx);
    } catch (const Offline &) {
        mock.offline = false;
        mock.on_write = nullptr;
        mock.dump(kImage);
        _exit(0);
    }
    _exit(2); // The selected write was never reached.
}

bool check_recovered(usize cut)
{
    initialize_mock(kLogSize, kDataBlocks, kImage);
    const usize first = sblock.num_blocks - kBlocks;

    // Before replay, each individual block may be old or new, but no other
    // value is legal. After replay, the transaction must be complete.
    for (usize i = 0; i < kBlocks; i++) {
        for (usize j = 0; j < BLOCK_SIZE; j++) {
            u8 value = mock.inspect(first + i)[j];
            if (value != kOld && value != kNew) {
                std::fprintf(stderr, "cut %zu: torn data before replay\n", cut);
                return false;
            }
        }
    }

    /* A nonempty published header means commit won the race: recovery must
     * install the new value. Otherwise the whole old transaction must remain. */
    const bool committed = mock.inspect_log_header()->num_blocks != 0;
    const u8 expected = committed ? kNew : kOld;
    init_bcache(&sblock, &device);
    for (usize i = 0; i < kBlocks; i++) {
        for (usize j = 0; j < BLOCK_SIZE; j++) {
            if (mock.inspect(first + i)[j] != expected) {
                std::fprintf(stderr, "cut %zu: incomplete recovery at block %zu\n",
                             cut, i);
                return false;
            }
        }
    }
    return mock.inspect_log_header()->num_blocks == 0;
}

} // namespace

int main()
{
    for (usize cut = 1; cut <= kWrites; cut++) {
        pid_t child = fork();
        if (child < 0)
            return 1;
        if (child == 0)
            run_child(cut);
        int status;
        if (waitpid(child, &status, 0) != child || !WIFEXITED(status) ||
            WEXITSTATUS(status) != 0 || !check_recovered(cut)) {
            std::fprintf(stderr, "checkpoint crash test failed at write %zu\n", cut);
            return 1;
        }
        std::printf("checkpoint write %zu/%zu: recovered\n", cut, kWrites);
    }
    std::remove(kImage);
    std::puts("cache_crash_test: OK");
    return 0;
}
