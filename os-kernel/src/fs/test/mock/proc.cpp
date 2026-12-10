extern "C" {

#include <kernel/proc.h>

/* The inode unit tests exercise absolute paths only. Provide the process
 * symbol required by namex() without linking the kernel scheduler. */
Proc *thisproc() {
    static Proc proc;
    return &proc;
}

} // extern "C"
