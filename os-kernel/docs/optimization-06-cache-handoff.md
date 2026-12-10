# 内核优化记录 06：缓存所有权交接的原子计数

日期：2026-11-29。基线：提交 `cd14392` 的 `src/fs/cache.c` 与 `src/fs/cache.h`；优化：当前工作树。所有编译和测试均在 WSL2 原生目录 `/root/OS_LAB-cache-work` 中完成，QEMU raw 镜像保持串行访问。

## 问题

优化前的缓存获取和释放路径每轮进入全局自旋锁四次：查找或插入块、获取睡眠锁后设置 `acquired`、释放睡眠锁前清除 `acquired`、最后减少 `users`。后三次临界区只修改每块状态，不需要操作哈希桶、LRU 或全局缓存计数，却与所有 CPU 的缓存查找和淘汰争用同一把锁。

本轮目标是消除这三次冗余的全局锁往返，不改变块缓存、WAL、inode 或磁盘格式。官方 `src/fs/test/cache_test.cpp` 保持未修改。

## 设计与内存顺序

`Block.users` 继续表示“所有者 + 已进入获取路径的等待者”，改为 relaxed 原子加减；`Block.acquired` 改为 relaxed 原子诊断状态。淘汰安全由 `users` 提供，不再依赖 `acquired` 决定对象生命周期。

获取路径先在全局缓存锁内找到或创建块，并在仍持锁时原子增加 `users`，随后释放全局锁并等待块睡眠锁。淘汰器也在全局缓存锁内读取 `users`。因此：

1. 若淘汰器先读取到零并回收，之后获取路径必然重新查找或创建块，不能取得已释放指针。
2. 若获取路径先在锁内增加计数，淘汰器随后必定通过全局锁的同步关系看到非零计数并跳过。
3. 等待者已经计入 `users`，所以等待睡眠锁期间块不会被淘汰。

释放路径先原子清除 `acquired`，再调用 `release_sleeplock()`，最后原子减少 `users`。计数必须在解锁之后才减少，否则淘汰器可能看到零并在 `release_sleeplock()` 仍访问块内信号量时释放对象。最后一次减少是所有权交接点：并发淘汰器只能看到旧的非零值并跳过，或在本次访问结束后看到零并回收。

`acquired` 仍用于断言和测试诊断，但不再承担淘汰安全职责。所有链表、`valid/data` 和 `pinned` 的原有保护关系不变；没有引入新的锁层级、锁升级或持久化状态。

## 正确性验证

新增 `src/fs/bench/cache_handoff_test.cpp`，与官方测试分离：

- 8 个线程各执行 4,000 次获取，工作集为淘汰阈值的 5 倍，持续触发淘汰。
- 访问时检查块号、`valid`、`acquired`、非零 `users` 和确定性数据模式。
- 周期性让出 CPU，扩大所有者、等待者与淘汰器的重叠窗口。
- 并发结束后重新读取全部工作集，检查没有等待者仍需要的块被提前释放，并确认缓存数量不超过阈值。

单次测试输出 `cache_handoff_test: OK`。最终实现连续重复 20 次，`runs=20 failures=0`，见 [并发重复日志](logs/cache-handoff-repeat.log)。

在 `-fsanitize=undefined -fno-sanitize-recover=all` 与 `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` 下，官方缓存测试、22 点掉电注入和新增 handoff 测试全部通过，见 [严格 UBSan 日志](logs/cache-lock-ubsan.log)。完整门禁还会写入独立的 [cache-handoff-test.log](logs/cache-handoff-test.log)。

## 性能实验

基线与优化版使用同一 `cache_bench.cpp` 和编译选项，在原生 WSL 文件系统交替运行五轮。五轮中位结果：

| 工作负载 | 基线 | 优化后 | 变化 |
|---|---:|---:|---:|
| 单块事务 | 1.572 μs/op | 1.423 μs/op | 降低 9.48% |
| 十块事务 | 8.646 μs/op | 7.783 μs/op | 降低 9.98% |
| 热缓存查找 | 0.262 μs/op | 0.132 μs/op | 降低 49.62% |

三类工作负载的模拟设备读写次数均不变。确定性收益是每次 acquire/release 少三次全局锁往返；热查找的收益最大，符合其短临界区、高竞争特征。

原始记录见 [五轮 A/B 日志](logs/cache-lock-ab.log)。第 4 轮主机整体变慢，优化版单块事务慢于该轮基线；第 5 轮优化版十块事务也慢于该轮基线。后两轮绝对耗时明显上升，因此中位数和百分比不能解释为每一轮都稳定提速。设备次数不变也说明本轮优化不是减少 I/O，而是降低缓存元数据操作的同步成本。

## 边界与完整回归

relaxed 原子操作适合这里的非权威诊断状态和计数，但正确性依赖“`users` 增加发生在全局锁内、淘汰读取也发生在全局锁内”这一不变量；若未来把获取路径的计数增加移出全局锁，必须重新证明发布与回收顺序。缓存哈希桶数量、LRU 策略、每块睡眠锁、WAL 提交顺序和掉电注入覆盖范围均未改变。

本轮完整串行门禁返回 0，结果见 [cache-full-gate-final.log](logs/cache-full-gate-final.log)。该门禁通过 Lab1–Lab3、Lab5 官方 23 项、Lab6 inode 八项、块分配、目录扫描、inode 分配、22 点掉电注入和缓存所有权交接；Final 的 `USERTESTS`、`MMAPTEST`、`SHELL_IO`、`CONSOLE_EOF` 四项标记全部出现。Lab1 三次 `Usage` 均为 1186。
