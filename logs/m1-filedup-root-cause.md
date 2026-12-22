# M1 `file_dup(0x1000000)` Root-Cause Trace

Reproduced from the integration index tree `b914ca61182178033d0a06b1528bc9eaa0135c72` in a fresh native-WSL source/build/image snapshot. The original guest output stopped before `init: environment verified` with `far=0x1000004`, and `addr2line` mapped the ELR to `file_dup` at `f->ref++`.

Conditional GDB breakpoint at `file_dup`, stopping only for low user-range `x0`, reported:

```text
file_dup(f=0x1000000) at src/fs/file.c:87
section_hold_backing(s=0xffff0000406feb00) at src/kernel/paging.c:622
copy_sections(from_head=0xffff0000406ec878, to_head=0xffff0000406fd078)
fork() at src/kernel/proc.c:529
sys_clone() at src/kernel/sysproc.c:60
syscall_entry() at src/kernel/syscall.c:31
trap_global_handler() at src/aarch64/trap.c:38
```

The 12-word dump at the pseudo-section pointer included `fp=0x1000000` at offset 40. `struct section.stnode` is at offset 24, so the bad source pointer is `container_of(&pgdir.section_head, struct section, stnode)`. Its fake `fp` field is 16 bytes beyond the sentinel, which aliases `pgdir.mmap_hint=0x1000000`. The iterator executed the circular sentinel as a final body iteration; `section_hold_backing` then called `file_dup` on the fake pointer and the refcount write faulted at `0x1000004`.

The fix corrects the iterator termination and explicitly skips the sentinel in every affected VMA list walker before `container_of`. The `section_fork_test` regression covers file-backed and anonymous sections across fork. On the fixed merged-index snapshot, QEMU reached `init: environment verified`, passed `usertests`, and printed `section_fork_test: OK`. The full `qtests.py` run remains FAIL afterward because that staged snapshot does not implement syscall 501 required by the newer VM Bonus test (`Unknown syscall 501`); this is recorded in `m1-sentinel-qtests-host.log` and `m1-sentinel-qtests-guest.log`.
