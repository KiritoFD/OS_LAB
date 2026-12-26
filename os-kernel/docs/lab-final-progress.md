# Lab Final 完成记录

> 2026-12-26 · 当前开发与交付分支为 `main`。[交付计划](FINAL-PLAN.md)和[验证记录](FINAL-VALIDATION.md)列出本轮实现与实测范围。以下阶段记录保留当时的提交、路径与测试口径。

## 2026-12-22 阶段目标与验收

依据课程页面 <https://osh2025.fducslg.com/lab/lab-final> 完成 File Descriptor、Fork/Exec、Shell、Console、Pipe、Memory Management 和 Mmap。自选 Bonus 为可选项。最终验收以当前源码构建成功，并在 QEMU Final 回归中启动 Shell、通过 `usertests` 与 `mmaptest`、验证文件系统命令/重定向、Console 编辑与 EOF、设备文件读写为准。

## 过程记录

### 步骤 0：获取要求并盘点工作区（2026-12-22）

- 已读取课程页面并整理上述验收范围。
- 仓库既有文档记录过 Final 回归成功，但本次会基于当前 checkout 重新执行，不能将历史日志当作本次验证结果。
- 工作区在开始时存在多项未提交改动，尤其是 Lab6 源码、报告和测试；本任务不覆盖、不混入这些既有改动。
- 本步骤状态：要求盘点完成，源码审计与当前构建/回归待验证。

### 步骤 1：当前 checkout 全量基线验证与源码审计（2026-12-22）

- 命令：`.\scripts\verify-wsl.ps1`（PowerShell；脚本将当前 `os-kernel/` 快照放入 WSL 原生临时目录，执行交付审计、构建和串行课程门禁）。
- 结果：退出码 0；两次交付审计均 `PASS`，构建成功，Lab1–LabFinal 串行门禁成功。命令末尾输出 `Course audit, build, and serial Lab1-LabFinal gates passed in native WSL storage.`
- Final QEMU 断言：`USERTESTS: OK`、`MMAPTEST: OK`、`SHELL_IO: OK`、`CONSOLE_EOF: OK`、`FILESYSTEM_SMOKE: OK`、`DEVICE_FILE: OK`。证据在 `docs/logs/final-qtests-output.log`、`docs/logs/final-regression-summary.log` 和 `docs/logs/final-regression-native.log`。
- 深入审计发现两处现有回归未覆盖的边界：对 file-backed 映射执行前端部分 `munmap` 后，剩余 section 的文件偏移未前移；fork 后子进程由内核写入用户输出缓冲区时，COW 页未先私有化。
- 本步骤状态：当前全量基线通过；上述两个边界修复和针对性回归待完成，因此暂不关闭目标。

### 步骤 2：修复 mmap 偏移和 Fork 后 syscall 输出 COW（2026-12-22）

- `unmap_range()` 前端裁剪时先保存被移除区间，再更新剩余 section 的 `begin`、file offset 和 length。
- 新增 `resolve_user_cow()`，供缺页处理、`copyout()` 和 syscall 输出指针验证共享同一套页复制与权限检查；内核写用户缓冲区前会完成 COW。用户指针检查从 `PAGE_BASE(addr)` 遍历，确保未对齐的跨页 buffer 不漏检末页。
- `mmaptest` 新增两个回归：移除 file-backed 映射首段后核对剩余页仍对应文件第二页；fork 后子进程将 `pipe()` 的两个 fd 输出跨匿名映射页边界，并 `read()` 到 COW BSS 缓冲区，确认父进程内容不被内核写穿。
- `qtests.py` 要求两个回归各自输出通过标记，防止只凭 `mmaptest` 总结行误判。
- 定向重建与 QEMU `qtests.py` 已通过；访客日志包含 `test munmap prefix offset: OK`、`syscall_output_cow_test: OK`、`mmaptest: all tests succeeded`，门禁输出六个 Final 标记均为 `OK`。子进程完成通过文件 marker 验证，不依赖当前 wait status 输出。
- 完整复验命令：`.\scripts\verify-wsl.ps1`。本轮退出码 0；交付审计两次 `PASS`，干净构建通过，Lab1–LabFinal 串行门禁通过。末尾输出 `Course audit, build, and serial Lab1-LabFinal gates passed in native WSL storage.`
- 当前结果日志：`docs/logs/final-regression-native.log` 中两个新回归标记均出现；`docs/logs/final-qtests-output.log` 与 `docs/logs/final-regression-summary.log` 六项 Final 全部 `OK`。
- 本步骤状态：实现和回归已验证，Lab Final 目标完成。

## 验证记录

| 时间 | 检查 | 结果 |
|---|---|---|
| 2026-12-22 | 课程 rubric 与 Git 工作区盘点 | 已完成；记录提交 `51f8a65` |
| 2026-12-22 | `scripts/verify-wsl.ps1` 当前 checkout 全量验证 | 通过；交付审计、构建及 Lab1–LabFinal 门禁成功，Final 六项 QEMU 标记全部 OK |
| 2026-12-22 | 变更后的定向 QEMU Final 回归 | 通过；两个新增边界用例及六项 Final 标记全部 OK |
| 2026-12-22 | 修复后 `scripts/verify-wsl.ps1` 完整复验 | 通过；干净构建、交付审计、Lab1–LabFinal 门禁及两个新回归全部通过 |

## 后续步骤

Lab Final 的实现、边界回归和完整验证均已完成；过程提交记录见 Git 历史。

### 步骤 3：鲁棒性与潜在课程扩展审计（2026-12-22）

用户将目标扩展为完成所有 O 标记项目（Pipe、Mmap 和自选 20 分 Bonus），并在课程要求之外进一步提升系统的完整性与鲁棒性、提前覆盖合理的新增要求。本阶段会优先查找可复现的语义缺口，围绕文件描述符错误路径、lazy user buffer、Fork/COW、Exec 参数/ELF 边界、Console 行输入和 Pipe EOF/并发行为补测试；只对有明确用户可见语义的缺口实施最小修复。

验收扩展：重新执行完整串行课程门禁，并运行 30 轮 Final QEMU 重复回归，要求每轮都显式检查核心标记和新增边界断言。每个已验证阶段独立更新本文档并提交。

#### 审计发现（实现前）

- 课程 rubric 的 O 项是 Pipe、Mmap 和自选 Bonus。仓库已含 Pipe、mmap、共享映射、`openat`、`dup3`、`FD_CLOEXEC` 及文件/共享页一致性实现；本轮补齐语义边界与实测证据，不重复造子系统。
- `fcntl(F_DUPFD*)` 对无效源 fd 绕过 `EBADF` 检查，`file_dup(NULL)` 后仍可能返回一个“成功”的空 fd。
- `wait4` 的参数次序与 AArch64/Linux syscall ABI 不同：musl 传 `(pid, status, options, rusage)`，内核函数当前按 `(pid, options, status, rusage)` 接收，导致 `wait()` 状态没有写回。
- `ppoll` 把 `fds` 验证为可读后直接写 `revents`，绕过可写权限和 Fork COW 检查。
- `user_readable/user_writeable` 只接受已经驻留的 PTE；对有效但尚未触页的 heap/anonymous mapping，合法 `read()`/`write()` buffer 会错误返回 `EFAULT`。
- Console 把 Ctrl+D EOF 永久粘在全局状态，shell 重启后无法继续交互；CRLF 输入被处理为两个换行。
- Pipe 现有测试缺少空读/满写的 `EAGAIN`、读端关闭的 `EPIPE` 和小写入并发原子性断言；实现以余量分块复制，多个 writer 可交错小于缓冲区的写入。

以上发现来自源码/ABI 对照和现有测试覆盖盘点，修复及回归尚未开始。
