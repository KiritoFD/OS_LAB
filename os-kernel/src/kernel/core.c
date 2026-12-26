#include <aarch64/intrinsic.h>
#include <kernel/cpu.h>
#include <kernel/printk.h>
#include <kernel/sched.h>
#include <kernel/proc.h>
#include <kernel/pt.h>
#include <kernel/mem.h>
#include <kernel/paging.h>
#include <fs/fs.h>
#include <fs/block_device.h>
#include <driver/uart.h>
#include <driver/virtio.h>
#include <aarch64/mmu.h>
#include <common/string.h>
#include <test/test.h>

extern char icode[], eicode[];
extern void trap_return();
extern void kalloc_test();
extern void proc_test();
extern void vm_test();
extern void user_proc_test();
extern void slab_select_test();

volatile bool panic_flag;

NO_RETURN void idle_entry()
{
    set_cpu_on();
#if OS_LAB_GATE == 1
    /* Core 0 enters this gate from kernel_entry(); secondary CPUs arrive here. */
    if (cpuid() != 0)
        kalloc_test();
#endif
    while (1) {
        yield();
        if (panic_flag)
            break;
        arch_with_trap
        {
            arch_wfi();
        }
    }
    set_cpu_off();
    arch_stop_cpu();
}

/* LAB 4 TODO 3: read absolute sector 0 through the block driver and extract
 * the second partition's geometry from partition entry 2 (0x1CE): the LBA
 * of the first sector at +0x8 and the sector count at +0xC, both 4-byte
 * little-endian. The signature bytes 0x55 0xAA at 0x1FE guard against
 * reading garbage. kernel_entry runs inside the root process, so the
 * sleeping virtio_blk_rw() is legal here (unlike the early init code). */
static void parse_mbr()
{
    Buf *b = virtio_buf_alloc();
    b->flags = 0;
    b->block_no = 0;
    virtio_blk_rw(b);

    if (b->data[0x1FE] != 0x55 || b->data[0x1FF] != 0xAA) {
        printk("[mbr] signature missing: %x %x\n", b->data[0x1FE],
               b->data[0x1FF]);
        virtio_buf_free(b);
        PANIC();
    }
    u8 *e = &b->data[0x1CE]; /* partition entry 2 */
    fs_partition_lba = e[0x8] | (e[0x9] << 8) | (e[0xa] << 16) |
                       ((u32)e[0xb] << 24);
    fs_partition_sectors = e[0xc] | (e[0xd] << 8) | (e[0xe] << 16) |
                           ((u32)e[0xf] << 24);
    printk("[mbr] partition 2: lba=%u sectors=%u (%uMB)\n", fs_partition_lba,
           fs_partition_sectors, fs_partition_sectors * 512 >> 20);
    virtio_buf_free(b);
}

NO_RETURN void kernel_entry()
{
    printk("Hello, world! (Core %lld)\n", cpuid());
#if OS_LAB_GATE == 1
    kalloc_test();
#elif OS_LAB_GATE == 2
    proc_test();
#elif OS_LAB_GATE == 3
    vm_test();
    user_proc_test();
#elif OS_LAB_GATE == 4
    slab_select_test();
    while (1)
        arch_wfi();
#endif
    /* Framework order: the driver correctness test first (it backs up and
     * restores sectors 1..2047, so the MBR survives), then the partition
     * parse, then the filesystem mount on top of the parsed geometry. */
    io_test();
    parse_mbr();
    init_filesystem();
    ASSERT(get_zero_page() != NULL);

    /*
     * Map the init code blob (icode) at the low user VA 0 and start a user
     * process there. icode issues execve("/init"), which loads the real
     * musl-linked init binary through the ELF loader.
     */
    Proc *p = create_proc();
    printk("[boot] proc created pid=%d\n", p->pid);
    for (u64 q = (u64)icode; q < (u64)eicode; q += PAGE_SIZE)
        vmmap(&p->pgdir, q - (u64)icode, (void *)q, PTE_USER_DATA | PTE_RO);
    printk("[boot] icode mapped\n");
    init_sections(&p->pgdir.section_head);
    /* execve validates the bootstrap /init string against the section list. */
    struct section *code = kalloc(sizeof(*code));
    ASSERT(code != NULL);
    *code = (struct section){
        .flags = ST_RO | ST_EXEC,
        .prot = VM_PROT_READ | VM_PROT_EXEC,
        .max_prot = VM_PROT_READ | VM_PROT_EXEC,
        .end = eicode - icode,
    };
    _insert_into_list(&p->pgdir.section_head, &code->stnode);
    /* Fabricate the first user context: x0 = 0, elr = 0 (icode), spsr = EL0. */
    UserContext *uctx = (UserContext *)((char *)p->kstack + PAGE_SIZE) - 1;
    memset(uctx, 0, sizeof(UserContext));
    uctx->elr_el1 = 0;
    uctx->sp_el0 = 0x1000000;
    uctx->spsr_el1 = 0;
    u64 *frame = (u64 *)uctx - 12;
    memset(frame, 0, 12 * sizeof(u64));
    /* Route through proc_entry so sched_lock is released before eret. */
    extern void proc_entry_trampoline();
    extern void user_entry_trampoline();
    frame[10] = (u64)user_entry_trampoline; /* x19 */
    frame[11] = (u64)uctx;                  /* x20 */
    frame[1] = (u64)proc_entry_trampoline;  /* x30 */
    p->kcontext = (KernelContext *)frame;
    p->ucontext = uctx;
    set_parent_to_this(p);
    _activate_proc(p, false);
    printk("[boot] icode proc activated\n");

    /*
     * The root proc spins here forever. proc_entry() deliberately leaves
     * traps masked (a timer IRQ before the new context is fully set up can
     * deadlock), and yield() must run masked too: sched_lock is held across
     * the scheduler switch, and a nested UART IRQ here would try to take
     * that same lock through console_intr -> activate_proc and self-deadlock
     * the CPU. Device IRQs are routed to CPU 0, so this loop parks in wfi
     * with traps ENABLED (like the idle CPUs do) — the UART interrupt then
     * lands while no lock is held — and only yields with traps masked.
     */
    while (1) {
        arch_with_trap
        {
            arch_wfi();
        }
        yield();
    }
}

NO_INLINE NO_RETURN void _panic(const char *file, int line)
{
    printk("=====%s:%d PANIC%lld!=====\n", file, line, cpuid());
    panic_flag = true;
    set_cpu_off();
    for (int i = 0; i < NCPU; i++) {
        if (cpus[i].online)
            i--;
    }
    printk("Kernel PANIC invoked at %s:%d. Stopped.\n", file, line);
    arch_stop_cpu();
}
