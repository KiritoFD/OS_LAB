#include <aarch64/intrinsic.h>
#include <kernel/mem.h>
#include <kernel/slab_select.h>
#include <kernel/printk.h>
#include <test/test.h>

static void test_selector_equivalence(void)
{
    for (usize size = 1; size <= PAGE_SIZE / 2; size++) {
        int loop = slab_class_of_loop(size);
        int clz = slab_class_of_clz(size);
        ASSERT(loop == clz);
        ASSERT(loop >= 0 && loop < SLAB_NCLASS);
    }

    static const usize boundaries[] = {1, 15, 16, 17, 31, 32, 33, 63,
        64, 65, 127, 128, 129, 255, 256, 257, 511, 512, 513, 1023,
        1024, 1025, 2047, 2048};
    for (usize i = 0; i < sizeof(boundaries) / sizeof(boundaries[0]); i++)
        ASSERT(slab_class_of_loop(boundaries[i]) ==
               slab_class_of_clz(boundaries[i]));
}

static volatile int benchmark_sink;

#define DEFINE_SELECTOR_BENCH(name, selector)                                  \
    static NO_INLINE u64 benchmark_##name(const usize *sizes, usize count,      \
                                           usize rounds)                        \
    {                                                                           \
        int result = 0;                                                         \
        u64 start = get_cntvct_el0();                                           \
        for (usize r = 0; r < rounds; r++)                                      \
            for (usize i = 0; i < count; i++) {                                \
                usize size = sizes[i];                                          \
                asm volatile("" : "+r"(size) : : "memory");                 \
                result += selector(size);                                      \
            }                                                                   \
        u64 elapsed = get_cntvct_el0() - start;                                 \
        benchmark_sink = result;                                                \
        return elapsed;                                                         \
    }

DEFINE_SELECTOR_BENCH(loop, slab_class_of_loop)
DEFINE_SELECTOR_BENCH(clz, slab_class_of_clz)

static void sort_cycles(u64 *values, usize count)
{
    for (usize i = 1; i < count; i++) {
        u64 value = values[i];
        usize j = i;
        while (j > 0 && values[j - 1] > value) {
            values[j] = values[j - 1];
            j--;
        }
        values[j] = value;
    }
}

static void benchmark_pair(const char *name, const usize *sizes, usize count,
                           usize rounds)
{
    u64 loop_samples[5];
    u64 clz_samples[5];
    for (usize sample = 0; sample < 5; sample++) {
        if ((sample & 1) == 0) {
            loop_samples[sample] = benchmark_loop(sizes, count, rounds);
            clz_samples[sample] = benchmark_clz(sizes, count, rounds);
        } else {
            clz_samples[sample] = benchmark_clz(sizes, count, rounds);
            loop_samples[sample] = benchmark_loop(sizes, count, rounds);
        }
    }
    sort_cycles(loop_samples, 5);
    sort_cycles(clz_samples, 5);
    printk("slab_selector_cycles workload=%s rounds=%lld loop_median=%lld "
           "clz_median=%lld loop_samples=%lld,%lld,%lld,%lld,%lld "
           "clz_samples=%lld,%lld,%lld,%lld,%lld\n",
           name, rounds, loop_samples[2], clz_samples[2],
           loop_samples[0], loop_samples[1], loop_samples[2],
           loop_samples[3], loop_samples[4], clz_samples[0], clz_samples[1],
           clz_samples[2], clz_samples[3], clz_samples[4]);
}

void slab_select_test(void)
{
    test_selector_equivalence();

    static const usize sizes_short[] = {1, 8, 16, 17, 24, 31};
    static const usize sizes_mixed[] = {1, 16, 17, 31, 32, 33, 63, 64,
        65, 127, 128, 129, 255, 256, 257, 511, 512, 513, 1023, 1024,
        1025, 2047, 2048};
    static const usize sizes_large[] = {513, 640, 768, 896, 1023, 1024,
        1025, 1200, 1536, 1800, 2047, 2048};
    static const usize sizes_common[] = {sizeof(void *), 16, 24, 32, 48, 64,
        80, 96, 128, 192, 256, 384, 512, 768, 1024, 1536, 2048};
    usize kalloc_sizes[256];
    usize nsize = 0;
    for (usize i = 0; i < 127; i++)
        kalloc_sizes[nsize++] = round_up(17 + i % 48, 4);
    for (usize i = 0; i < 54; i++)
        kalloc_sizes[nsize++] = 1 + i % 16;
    for (usize i = 0; i < 54; i++)
        kalloc_sizes[nsize++] = round_up(65 + i % 192, 8);
    for (usize i = 0; i < 20; i++)
        kalloc_sizes[nsize++] = round_up(257 + i % 256, 8);
    kalloc_sizes[nsize++] = round_up(513 + 700, 8);
    ASSERT(nsize == sizeof(kalloc_sizes) / sizeof(kalloc_sizes[0]));

    const usize rounds = 100000;
    benchmark_pair("short", sizes_short, sizeof(sizes_short) / sizeof(usize),
                   rounds);
    benchmark_pair("mixed", sizes_mixed, sizeof(sizes_mixed) / sizeof(usize),
                   rounds);
    benchmark_pair("large", sizes_large, sizeof(sizes_large) / sizeof(usize),
                   rounds);
    benchmark_pair("common", sizes_common, sizeof(sizes_common) / sizeof(usize),
                   rounds);

    for (usize i = 0; i < nsize; i++) {
        void *p = kalloc(kalloc_sizes[i]);
        ASSERT(p != NULL);
        kfree(p);
    }
    u64 alloc_samples[5];
    for (usize sample = 0; sample < 5; sample++) {
        u64 start = get_cntvct_el0();
        for (usize r = 0; r < 100; r++)
            for (usize i = 0; i < nsize; i++) {
                void *p = kalloc(kalloc_sizes[i]);
                ASSERT(p != NULL);
                kfree(p);
            }
        alloc_samples[sample] = get_cntvct_el0() - start;
    }
    sort_cycles(alloc_samples, 5);
    printk("slab_selector_cycles workload=alloc_free_kalloc_test_mix rounds=100 "
           "median=%lld samples=%lld,%lld,%lld,%lld,%lld\n",
           alloc_samples[2], alloc_samples[0], alloc_samples[1],
           alloc_samples[2], alloc_samples[3], alloc_samples[4]);
    printk("slab_select_test: equivalent sizes=1..2048 PASS\n");
    printk("slab_select_test: PASS\n");
}
