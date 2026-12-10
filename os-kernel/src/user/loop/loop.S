/*
 * Minimal user-mode program: loops forever calling getpid through svc.
 * Its entry is handed to start_proc via a fabricated UserContext, so the
 * first `eret` of that process lands here in EL0.
 *
 * The loop never touches the user stack; it just burns a few instructions
 * between syscalls, which is enough for the preemptive scheduler to
 * interleaves 22 of these processes across 4 CPUs.
 */

.section .user, "ax"
.global user_loop
user_loop:
    mov x19, #0
1:
    /* getpid: number in x8, no arguments */
    mov x8, #2
    svc #0
    add x19, x19, #1
    b 1b
