# 优化 18 实验：单次原子自旋锁获取（未采用）

日期：2026-11-30。基线：`b48e372`。状态：候选实现因缺少稳态收益且已持锁路径明显回退而撤回；最终源码保持基线实现。

## 1. 假设与候选实现

原实现先普通读取 `lock->locked`，仅在读为零时调用
`__atomic_test_and_set(..., __ATOMIC_ACQUIRE)`。普通读不能完成测试并占用，
申请者仍须执行原子交换。候选实现删除预读，直接返回原子 test-and-set 的失败值：

```c
bool try_acquire_spinlock(SpinLock *lock)
{
    return !__atomic_test_and_set(&lock->locked, __ATOMIC_ACQUIRE);
}
```

假设是减少一次普通装载和条件分支可降低无竞争延迟。候选不改变 `SpinLock`
布局、acquire 获取顺序、release 释放顺序、初始化、失败返回值和忙等让出策略，
也不增加递归获取能力。AArch64 架构头文件未修改。

## 2. 独立测试与构建边界

文件系统 Mock 的 `lock.cpp` 使用 `std::mutex`，不调用真实
`try_acquire_spinlock()`，因此不能作为本轮证据。新增 `spinlock_test.cpp`
直接链接真实 `src/common/spinlock.c`。原生构建仅通过
`spinlock_native_shim.h` 遮蔽 `<aarch64/intrinsic.h>`，用 x86-64 `pause` 加
宿主机 `sched_yield()` 替代 `yield` 指令；遮蔽头只存在于原生输出目录，
不进入内核构建。

基线和候选使用相同 `-O2 -g -Wall -Wextra -Werror`、严格 UBSan
（`-fsanitize=undefined -fno-sanitize-recover=all`）和线程链接参数。正确性覆盖：

- 初始未锁、首次获取成功、已持有时再次尝试失败、失败不释放所有权、释放和重新获取。
- 8 线程各 2,500 次临界区，每次读取、让出、写回计数，最终必须为 20,000。
- 10,000 次生产者/消费者跨线程交接，双方最终计数均为 10,000。条件变量只传递
  交接信号，临界区计数仍由真实自旋锁保护；谓词使用 `>=`，避免消费者死等旧值。

基线和候选各完成 20 次严格 UBSan 正确性重复，均 `failures=0`。
`docs/tools/verify_all.sh` 已加入真实 C 文件的原生构建和三项正确性检查，避免
Mock 锁掩盖该路径。该检查保留在最终门禁中。

## 3. 九轮交替 A/B 与撤回决定

奇数轮先基线后候选，偶数轮反序；每轮重新运行完整正确性检查及三个基准。
中位结果：

| 工作负载 | 基线中位 | 候选中位 | 变化 |
|---|---:|---:|---:|
| 无竞争获取/释放，10,000,000 次 | 2.282 ns/op | 2.281 ns/op | -0.04% |
| 已持锁时尝试失败，1,000,000 次 | 1.142 ns/op | 1.768 ns/op | +54.82% |
| 8 线程竞争，共 400,000 次 | 8.030 ns/op | 6.214 ns/op | -22.62% |

原始样本：

```text
steady baseline=[2.311, 2.325, 2.265, 2.275, 2.287, 2.282, 2.274, 2.291, 2.25]
steady optimized=[2.44, 2.471, 2.281, 2.258, 2.258, 2.252, 2.233, 2.285, 2.291]
held baseline=[1.142, 1.142, 1.16, 1.115, 1.171, 1.163, 1.184, 1.136, 1.12]
held optimized=[1.855, 1.955, 1.703, 1.738, 1.768, 1.808, 1.718, 1.758, 1.788]
contended baseline=[8.536, 7.448, 8.04, 8.03, 8.436, 7.03, 6.596, 6.865, 8.309]
contended optimized=[8.01, 12.327, 5.912, 6.156, 6.51, 6.214, 5.772, 5.38, 7.484]
```

无竞争收益处于噪声范围，不能支持性能优化结论。候选在锁已持有时仍执行原子交换，
原先可由普通读快速拒绝，因此该路径中位增加 0.626 ns/op（54.82%），且九组
候选样本均慢于对应基线中位数。竞争结果离散明显，并存在慢样本，不能宣称逐轮
稳定加速。综合判断：撤回候选，不把语义简化当作未经证明的性能收益。以上均为
WSL 原生 x86-64、带 UBSan 的微基准，不是 QEMU AArch64 端到端性能。

## 4. 机器码与证据

x86-64 基线函数保留普通 `movzbl (%rdi),%edx` 和条件分支，随后才执行
`xchg %al,(%rdi)`；候选去掉普通读和对应分支，只保留原子交换。AArch64
交叉编译确认候选直接调用 `__aarch64_swp1_acq`，严格警告构建无错误。机器码
变化符合假设，但实测收益不足，故不采用。反汇编见 `docs/logs/spinlock-asm.log`。

证据文件：

- `spinlock-baseline-repeat.log`、`spinlock-repeat.log`：基线与候选各 20 次严格 UBSan 正确性重复。
- `spinlock-ab.log`、`spinlock-ab-summary.log`：九轮原始样本、中位分析与已持锁取舍。
- `spinlock-asm.log`：基线与候选原生反汇编及 AArch64 交叉编译检查。
- `spinlock-test.log`：最终完整门禁中的真实 C 文件正确性检查。
- `spinlock-full-gate.log`：最终基线的 Lab1、Lab2、Lab3、文件系统与 Final 回归。

复现脚本：`scripts/spinlock_build.sh`、`spinlock_repeat.sh`、`spinlock_ab.sh`、
`spinlock_analyze.py`。官方 `cache_test.cpp`、`inode_test.cpp` 未修改。
