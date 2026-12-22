# Lab Final 完成记录

## 目标与验收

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

## 验证记录

| 时间 | 检查 | 结果 |
|---|---|---|
| 2026-12-22 | 课程 rubric 与 Git 工作区盘点 | 已完成；记录提交 `51f8a65` |
| 2026-12-22 | `scripts/verify-wsl.ps1` 当前 checkout 全量验证 | 通过；交付审计、构建及 Lab1–LabFinal 门禁成功，Final 六项 QEMU 标记全部 OK |

## 后续步骤

1. 修复 file-backed `munmap` 前端部分取消映射时的 offset/length 更新，并增加保留页内容回归。
2. 对内核写入的 fork 后 COW 用户页做按需私有化，并增加 `pipe()`/`read()` 输出隔离回归。
3. 重跑完整构建和串行门禁，记录证据并单独提交已验证改动。
