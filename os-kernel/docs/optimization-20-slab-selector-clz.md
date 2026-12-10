# 优化 20 实验：CLZ slab 档位选择（未采用）

日期：2026-12-02。基线：提交 `d0cd6d8` 中的 slab allocator。最终 `src/kernel/mem.c` 保留循环选择器；CLZ 仅作为独立候选与 gate 测试代码。

## 假设与正确性

slab allocator 当前以 16、32、…、2048 字节共 8 个 2 次幂类别分配小对象。原选择器从 0 开始逐类比较，最多做 8 次阈值检查；候选使用 `__builtin_clzll(size - 1)` 算出 ceil(log2(size))，再减去最小类位数。

两种选择器在合法输入 `1..PAGE_SIZE/2`（当前为 1..2048）逐一比较相等，并对全部 24 个 2 次幂边界与相邻值复核。门禁在四核 QEMU 上输出 `slab_select_test: equivalent sizes=1..2048 PASS` 和 `slab_select_test: PASS`。候选构建实际以 `-DSLAB_USE_CLZ_SELECTOR` 编译并在 AArch64 反汇编确认 `kalloc()` 包含 `clz`；正式源码未采用候选。

## AArch64 生成代码

基线 `kalloc()` 选择路径包含初始化、循环阈值比较、可变移位和条件回跳（迭代次数随类别变化）。候选使用 `cmp`、低值分支、`clz` 和一次减法，类别选择路径指令数固定。该机器码差异只说明 selector 局部开销，不等价于完整分配器提速。

## 九轮 selector 微基准与五轮集成负载

选择器采用直接静态调用、非内联 benchmark wrapper 和运行时大小数组，避免函数指针间接调用及常量传播。每种负载测 5 个样本取中位数；五轮 QEMU A/B 交替顺序。selector-only 的短、小混合、大尺寸和常用尺寸负载中，CLZ 中位通常减少约 10–60%，符合去除比较/分支循环的预期。

更关键的 kalloc/free 集成负载匹配官方 `kalloc_test` 的大小分布比例（127 个 [17,64] 向上 4 对齐，54 个 [1,16]，54 个 [65,256] 向上 8 对齐，20 个 [257,512] 向上 8 对齐，1 个 [513,2040] 向上 8 对齐），先预热 slab，再按相同数组重复 100 轮；基线和候选交替各跑五轮。循环与候选中位计数：

```text
loop = [297612, 312805, 312128, 334134, 309079]
CLZ  = [308361, 296538, 290993, 300949, 334150]
```

配对结果三胜两负，幅度混合（约 -0.7% 到 +1.7%），五轮跨组中位都落在约 0.30M cycles/批次，不能证明稳定整体收益。此前更简单的循环分配负载也呈现中位持平/混合结果。故不采纳 CLZ 到生产 `mem.c`：候选微基准虽大幅更快，实际分配还包含 slab 锁、链表操作和 freelist load/store，selector 只占很小比例。

## 复现与边界

- 用独立 `/root/OS_LAB-opt21-baseline` 与 `/root/OS_LAB-opt21-clz` 两棵 WSL 原生构建树，基线保持原 `mem.c`；候选树仅在 `kalloc()` 选择器处调用 CLZ。两者相同工具链、编译选项、镜像和 gate 4 harness。
- `scripts/slab_selector_ab.py` 默认交替五轮，逐轮串行启动 QEMU，等待 selector PASS 标记后保存日志。
- 该候选用于优化一个很短的 selector；完整内核的官方 `kalloc_test` 会对每块内存写入/验证，执行时也包含 slab refill、锁竞争等因素。本轮不把微基准的局部提升表述成系统性能提升。
- `mem.c` 最终保持基线 selector，不改变 slab 类别、对齐、分配行为或官方测试。

原始 A/B 日志与 gate 输出由本记录的 `inode` 无关独立日志文件保存；其路径及最终 gate 结果见随本实验提交的 `docs/logs/slab-selector-*`。
