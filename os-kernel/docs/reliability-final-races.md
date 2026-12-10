# Final 间歇性失败：VirtIO 与 UART 竞态修复

日期：2026-11-29。基线：提交 `492da09`。所有 QEMU 测试均在 WSL2 Ubuntu 24.04 原生目录串行执行，raw 镜像同一时间只允许一个实例访问。

## 1. 故障现象

干净基线可以完成大部分 Final 回归，但重复运行时间歇出现两类失败：

- `echo chain | cat | cat` 等待提示符超时，系统最终静止，run queue 为空。
- 重定向后的下一条命令前出现杂散字符，例如发送 `cat qt-io.txt` 却执行 `tcat`。

同一基线连续四次运行中第四次出现多级管道超时，说明问题在目录优化之前已经存在，不是目录按块扫描引入的回归。

## 2. VirtIO 完成中断丢失

### 2.1 诊断证据

挂死时 pid 11 处于 `DEEPSLEEPING`，内核栈为：

```text
virtio_blk_rw -> unalertable_wait_sem(&b->sem)
sd_read -> cache_acquire -> inode_read -> execve
```

pid 12 正在等待同一个 `cat` inode 锁。所有 CPU 均已进入 idle 或内核入口等待，调度器锁未占用，run queue 为空。关键设备状态为：

```text
last_used_idx             = 30637
used->idx                 = 30638
avail->idx                = 30638
VIRTIO_INTERRUPT_STATUS   = 0
```

used ring 中有一个已经完成但尚未回收的请求，而中断状态已经被清零。原始诊断摘录见 [final-virtio-race-evidence.log](logs/final-virtio-race-evidence.log)。

### 2.2 根因

旧处理顺序是“回收 used ring → 写 InterruptACK”。如果处理器的最后一次 used-index 读取之后、ACK 之前有新请求完成，旧 ACK 可能清除新完成对应的中断状态；该请求又不在本次回收循环内，于是再也没有中断唤醒等待进程。

### 2.3 修复

`virtio_blk_intr()` 改为：

1. 读取 InterruptStatus。
2. 立即写 InterruptACK，并执行 `arch_fence()`。
3. 获取 `disk.lk`，回收到循环结束前可见的全部完成项。
4. 发布 `Buf` 结果后再唤醒请求线程和空闲槽等待者。

ACK 之前到达的完成由本次回收循环处理；ACK 之后到达的完成会重新断言中断并触发下一次处理。这样不会出现“完成已被 ACK 清除，但 used 项尚未回收”的窗口。请求提交、DMA 生命周期和 `DEEPSLEEPING` 语义不变。

## 3. UART 多核破坏性读取

### 3.1 诊断证据

失败日志中出现：

```text
$ echo beta >> qt-io.txt
t$ cat qt-io.txt
exec tcat failed
```

`qtests.py` 在观察到上一条命令的提示符后才发送下一条命令，因此前导 `t` 不是测试脚本发送的。原始摘录见 [final-uart-race-evidence.log](logs/final-uart-race-evidence.log)。

### 3.2 根因与修复

每个 CPU 的 10 ms 定时器都调用 `uart_poll()`。PL011 的 UARTDR 读取具有破坏性；两个 CPU 可能同时通过 RX-not-empty 检查，竞争读取同一个字节，使控制台输入环出现重复或伪字符。

修复后只有 CPU 0 调用 `uart_poll()`，其他 CPU 继续执行时钟回调和调度抢占。UART 接收中断保持关闭，输入仍由固定 10 ms 轮询交付，不改变行编辑和 EOF 语义。

## 4. 验证方法

新增 `docs/tools/repeat_final.py`，在文件锁保护下串行运行 Final 回归。每轮必须同时满足：

- `USERTESTS: OK`
- `MMAPTEST: OK`
- `SHELL_IO: OK`
- `CONSOLE_EOF: OK`

脚本保存每轮日志，超时或任一标记缺失即记为该轮失败。重复回归用于覆盖竞态窗口，不替代完整课程门禁；最终交付还要求 `verify_all.sh` 在包含目录优化的主工作副本上完整通过。

## 5. 结果与边界

修复后的干净基线连续串行运行 30 轮 Final 回归，结果为 `runs=30`、`failures=[]`。每轮退出码均为 0，且四个必需标记全部出现；单轮耗时 18.42–23.62 秒。逐轮记录保存在 `docs/logs/final-repeat/`，命令输出与汇总见 [final-repeat-summary.log](logs/final-repeat-summary.log)。

包含目录按块扫描优化的最终完整门禁结果以 [verify-all-directory-scan.log](logs/verify-all-directory-scan.log) 为准；重复回归用于覆盖竞态窗口，不替代该完整门禁。

本轮验证目标是 QEMU 的 VirtIO-blk 与 PL011 模型。真实硬件仍需要按设备规范核对中断确认、内存屏障和 UART 并发访问约束；当前结论不扩展到未测试的物理设备。
