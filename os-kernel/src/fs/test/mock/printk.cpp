#if defined(__x86_64__)
__asm(".globl printk\n"
      "printk:\n"
      "jmp printf");
#else
__asm(".globl printk\n"
      "printk:\n"
      "b printf");
#endif
