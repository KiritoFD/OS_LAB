# OS_LAB

复旦大学《操作系统（H）》课程实验与操作系统设计赛项目汇总。外层仓库用于公开提交和交付；完整 AArch64 内核源码、构建环境、Lab0–Lab6/Final 报告、总体设计、优化记录和验证证据位于 [`os-kernel/`](os-kernel/)。

## 内核项目

内核基于 QEMU `virt` 和 AArch64，覆盖启动、内存管理、进程调度、异常与系统调用、用户虚拟内存、VirtIO 块设备、日志文件系统、管道、Shell 和 `mmap`。项目还包含可复现的构建脚本、课程测试、性能与可靠性实验、阶段报告和 PDF。

从 WSL2 Ubuntu 24.04 的 Linux 原生目录克隆后构建和运行：

```bash
cd ~
git clone https://github.com/KiritoFD/OS_LAB.git
cd OS_LAB/os-kernel
./scripts/setup-wsl.sh --install   # 首次安装依赖，需要 sudo
./scripts/build.sh
./scripts/run.sh
```

QEMU 启动后会在串口显示内核启动、块设备测试、MBR 分区和 shell 提示符。前台退出按 `Ctrl+C`。不要在 `/mnt/*` Windows 挂载盘上构建或运行 QEMU，原生 Linux 文件系统的磁盘镜像 I/O 更快。

## Lab Final

- [当前交付清单、缺口及验证顺序](os-kernel/docs/FINAL-PLAN.md)
- [课程报告](os-kernel/docs/24300240055-final.pdf) · [可编辑源稿](os-kernel/docs/24300240055-final.md)
- [验证记录](os-kernel/docs/FINAL-VALIDATION.md) · [评分与缺陷覆盖](os-kernel/docs/FINAL-COVERAGE.md) · [Bonus](os-kernel/docs/FINAL-BONUS.md)

## 文档入口

- [内核项目说明](os-kernel/README.md)
- [系统总体设计](os-kernel/docs/DESIGN.md)
- [竞赛交付审计](os-kernel/docs/COMPETITION-AUDIT.md)
- [交接与验证记录](os-kernel/docs/HANDOVER.md)
- [Lab0–Lab6 和 Final 实验报告](os-kernel/docs/)
- [阶段优化记录](os-kernel/docs/optimization-01-baseline.md)
- [验证脚本与原始日志](os-kernel/docs/tools/README.md)

## 本地 WSL 自动验证

在 Windows PowerShell 从仓库根目录运行：

```powershell
.\scripts\verify-wsl.ps1
```

脚本将 `os-kernel/` 源码快照复制到 WSL 的 `/tmp` Linux 原生文件系统，执行交付审计、环境检查、干净构建和串行 Lab1–LabFinal 门禁，再把本轮日志同步回 `os-kernel/docs/logs/`。首次环境缺包时可加 `-InstallDependencies`；这会调用项目环境脚本安装 Ubuntu 包。QEMU raw 镜像始终只由串行测试使用。

G00–G11 分层入口使用独立脚本；PowerShell 负责把源码复制到唯一 WSL-native `/tmp` 目录，所有 Linux 构建和 QEMU 均在该目录运行：

```powershell
.\scripts\verify-final-wsl.ps1 -Profile quick -Cpus 4
# 长回归单独选择，含 30 轮独立镜像和 10 轮复用镜像。两个入口均禁用压力测试。
.\scripts\verify-final-wsl.ps1 -Profile release
```

当前源若未生成可启动镜像，profile 明确输出 BLOCKED，不启动 QEMU。验证 runner 位于 `os-kernel/src/user/finaltests/`，只安装到 opt-in `OS_LAB_EXTENDED_IMAGE=ON` 镜像；官方 1000-block image 默认文件列表不变。镜像 mkfs 会在写入前核对二进制总 block/inode 预算。

完整源码快照在 2026-12-10 从课程内层工作副本导出，来源提交为 `d0cd6d8`，同时包含导出时内层工作区尚未提交的文件修改。快照不含内层 Git 元数据、编译目录、生成的 musl 库和可重新生成的磁盘镜像；构建脚本会按需生成这些产物。为兼容 Windows 文件系统保留名，快照将驱动头文件 `src/driver/aux.h` 改名为 `src/driver/aux_device.h`，并同步更新引用；内层工作副本保持原样。
