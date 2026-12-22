# OS_LAB — LabFinal 全量实现、可靠性加固与 Bonus 扩展执行规格

**版本：** 2026-12-22 / v1.0  
**目标：** 以最高工程标准完成 LabFinal 全部基础与 O 项、完整实现本规格定义的 Bonus 功能；将现有内核从「能通过课程测试」提升为可长时间运行、可解释、可复现、具有明确 Unix 语义的 AArch64 教学操作系统。  
**执行方式：** 主 Agent 负责架构、集成、验收和交付；允许同时运行最多 **5 个 Subagent**，使用独立 worktree、构建目录和测试镜像。  
**本规格是开发任务，不是成绩承诺。** 课程正式评分和自选 Bonus 的认定以最终发布的 eLearning/课程要求为准。

---

## 0. 结论、基线与执行纪律

### 0.1 必须完成的结果

1. Lab0–Lab6 原始能力完整保留，LabFinal 的 FD、Fork、Exec、Shell、Console、Pipe、Heap/Lazy/COW、Mmap 全部实现；全部 100 分对应的技术项通过真实 QEMU 验证。
2. 完成第 6–8 节的三组 Bonus：增强 Unix 文件系统、完整虚拟内存映射、系统可观测性与用户工具。所有明确列出的功能均须交付；不能用计划、stub、接口声明、报告或仅能运行的演示代替实现。
3. 修复第 3 节所有已知缺陷，主动审计同类问题；将修复转化为独立回归用例。若某项经当前源码和测试证明已修复，关闭该项并记录证据，不重复开发。
4. 正常工作负载、非法输入、资源不足、并发、进程退出、重启及持久化路径全部覆盖；不允许用户态输入导致内核 Panic、内核内存泄漏、挂死、越权或破坏文件系统。
5. 在最终同一 commit 上完成干净构建、官方测试、扩展测试、压力测试、崩溃恢复、性能复测、30 次连续 Final 全套回归及最终报告；交付可复现源码和原始日志。
6. 时间充足：不以最低通过门槛提前结束，不人为设置开发时间上限。优先根因修复、整体设计和证据质量，不进行无意义的循环实验或代码膨胀。

### 0.2 固定参考

| 来源 | 基线/链接 | 用途 |
|---|---|---|
| 自有仓库 | https://github.com/KiritoFD/OS_LAB | 实际开发对象 |
| 自有基线 | `1f40ee024d1fd931738b49de3d184711889c245f` | 2026-12-22 审计时 main；开始执行时重新核对 HEAD |
| 最近功能提交 | `feb75d403fe3eda33c35ad27681ed531b68d45fe` | 已修改 wait4、部分 fcntl/ppoll、Lab6 目录项索引等 |
| COW/部分 munmap 修复 | `40c4cb4d01ae806e646379a62d0314391452583c` | 已有前缀解除映射与 syscall 输出 COW 修复 |
| 2025 Final | https://osh2025.fducslg.com/lab/lab-final | 去年正式要求参考；若站点不可用则用下方历史 Markdown |
| 2025 文档历史 | https://github.com/JiaXtian/OS-26Fall-FDU.github.io/tree/99d7dd12f8e8cf7cc180a9e0479978a999227a66/docs/lab | 旧版任务/评分对照 |
| 2026 文档 | https://jiaxtian.github.io/OS-26Fall-FDU.github.io/lab | 今年已发布课程页面 |
| 2026 Final 公开源文档 | https://github.com/JiaXtian/OS-26Fall-FDU.github.io/blob/main/docs/lab/lab-final.md | 当前公开源码；导航未列出，正式发布前按高置信草案处理 |
| 上游课程代码 | https://github.com/rfieldsy/OS-26Fall-FDU/tree/final | 今年课程框架与测试的原始来源 |
| 上游 Final 基线 | `1715f9b9df06add448bc58c4ab37def818a3d296` | 当前可获取的公开 final 分支；实施前重新 fetch 核对 |

已有材料优先阅读：`os-kernel/README.md`、`docs/DESIGN.md`、`docs/HANDOVER.md`、`docs/COMPETITION-AUDIT.md`、`docs/lab-final-progress.md`、`docs/24300240055-final.md`、`docs/tools/README.md`、`.agent_goal.md`。本文使用的 `src/`、`docs/`、`scripts/` 路径除特别说明外，均相对于外层仓库的 `os-kernel/`。

### 0.3 实施纪律

- 先确认实际仓库根目录、工作区、分支、HEAD、上游课程分支、已有本地修改、WSL 环境和依赖。保留用户未提交改动，禁止 reset --hard、清空用户工作树、覆盖历史实验或 force push。
- 课程框架的 ABI、磁盘格式、测试接口、已有性能优化均是兼容约束。不得为了新功能牺牲原始课程测试；修改接口应保留兼容入口或明确迁移方案。只为正确性改变性能优化时，必须保留 A/B 与解释。
- 原始课程测试逻辑和断言必须保持；允许框架规定的上下文 TODO、宿主架构适配和测试注册；扩展测试另建文件/目标。若当前测试已经修改，保留其有效扩展，同时恢复/单独运行可追溯的上游原始用例，记录差异。
- 不可通过删除断言、吞错误、放宽测试、延长 timeout 掩盖死锁、固定返回 0、伪造串口输出、硬编码测试文件名或特殊 PID、修改统计口径来通过门禁。
- 新增标准系统调用按 AArch64/Linux syscall 编号与寄存器约定接入 musl；课程自定义 syscall 保留。支持的语义、参数范围、错误码应明确；未实现的调用或不支持的旗标返回可解释错误，不冒充成功。
- 先构建可复现失败用例，再修根因，再执行定向和关联回归。所有修复、性能改变、功能新增、架构重构分别形成小而可审查的提交。
- 无线程/完整信号/VFS/网络等前提下，提供清晰的单进程地址空间并发模型。不得对未实现的 POSIX 语义宣称完全兼容 Linux。第 9 节明确范围之外的子系统不属于本轮必做。
- 不得用宿主 Linux 的 syscall、文件或线程实现替代 guest 内核行为。测试辅助程序、故障注入、统计开关可以运行在宿主机；被验证的真实功能必须在 guest 中发生。
- 所有设计讨论、进度、真实日志及未完成问题写入仓库；只有通过可验证门禁才允许关闭任务。主动保留实际遇到的失败证据，不伪造 AI 使用记录或人工核验过程。

## 1. 课程评分覆盖矩阵

依据今年公开 Final 源文档，分值与去年一致：基础 85 + Pipe 5 + Mmap 10 = 100；自选 Bonus 20。不能把已经计入 100 分的能力再次申报为自选功能。

| ID | 分值 | 必做实现 | 证据要求 |
|---|---:|---|---|
| C-FD | 15 | 全局 file table、进程 FD 表、file_alloc/stat/read/write/dup/close、init/free_oftable、namex、close/chdir、fd2file/fdalloc/create、设备 inode I/O | 官方 usertests + 路径、共享偏移、资源耗尽、设备文件测试 |
| C-FORK | 10 | fork、页表/section 复制、COW、上下文、FD/cwd 引用、父子关系 | fork 返回值、父子隔离、共享偏移、wait/reap、生命周期 |
| C-EXEC | 20 | ELF 装载、初始堆/栈、参数和环境复制、权限、TPIDR_EL0/q0、用户指针检查、copyout（课程可选但本项目必做） | init→shell、env/argv、失败回滚、指令权限、寄存器保持 |
| C-SHELL | 15 | init.S→/init→sh，cat 单文件、mkdir；完整 shell 命令执行 | echo/ls/mkdir/cat、cd、重定向及真实命令输出 |
| C-CON | 10 | 回显、退格、Ctrl+U/Ctrl+D、console_read/write、设备分派 | PTY 字节级输入输出、EOF 恢复、满缓冲区、并发 |
| C-PIPE | 5 O | pipe.c、pipe2、端点、阻塞/唤醒与 EOF | 真实跨进程生产消费、关闭、非阻塞、原子写入 |
| C-VM | 15 | sbrk、Lazy Allocation、共享零页、COW、pgfault、vmmap、权限与 TLB | 物理页统计、heap 收缩、跨页/未驻留 syscall buffer、隔离 |
| C-MMAP | 10 O | mmap/munmap、文件映射、MAP_PRIVATE/MAP_SHARED、fork、部分解除映射 | 官方 mmaptest + 独立 VM 扩展测试 |
| B | 20 O | 自选系统组件扩充；本规格完整实现三组 Bonus | 独立功能/性能/可靠性证据，不与基础任务重复计分 |

最终维护 `docs/FINAL-COVERAGE.md`：每个 ID、子要求、源文件/函数、独立测试名、实际日志路径、对应 commit、PASS/FAIL/NOT RUN。禁止以「已实现」替代证据。

## 2. Phase 0：仓库核对、Baseline 与构建基础

### 2.1 基线

- 使用 `git status --short`、`git log -n 15`、`git diff`、`git branch -avv` 识别工作区与提交。课程上游 fetch 到独立 remote/ref，不覆盖自有仓库或直接将整套旧实现重新 merge 进来。
- 阅读上游 final 的官方任务文件、测试与构建规则，与当前源码逐模块做 diff。记录今年正式通知或上游更新导致的任何新增/删除要求。
- WSL/Linux 原生文件系统中执行现有 `./scripts/setup-wsl.sh`（默认检查；确有缺包才 `--install`）、`./scripts/build.sh`、`./scripts/verify.sh`，或外层 PowerShell `scripts/verify-wsl.ps1`。保存 baseline 真实失败和通过记录。
- 检查 `verify_all.sh` 的 Gate 是否仍实际运行原始 Lab1–6/Final 测试，不仅检查退出码；核对 `qtests.py`、`repeat_final.py` 的 marker 列表及 raw image 复用方式。
- 固定工具版本、构建选项、镜像生成参数、主机环境。保留 baseline 与最终源码快照/哈希；为后续 A/B 准备独立构建环境。

### 2.2 已知已有实现，不重复造轮子

当前公开仓库已实现 file table 空闲栈、inode/cache 优化、基本 Shell、fork/COW、ELF argv/envp、file-backed mmap、共享文件页、FD 扩展、设备文件分派。已有历史 Lab5 23/23、Lab6 8/8、Final 六项通过与 30 轮日志。它们是复测参考，不代表当前 HEAD 新增测试已通过。

`feb75d4` 已经修改 `wait4(pid, status, options, rusage)`、`wait_pid`、部分 `fcntl` 和 `ppoll` 指针检查；`40c4cb4` 已经修复文件映射前缀裁剪及驻留 COW 输出。继续补测试、边界和统一语义即可。不得按照旧 `.agent_goal.md` 的待办描述重复重写已经正确的功能。

## 3. Phase 1：必须关闭的缺陷清单（P0）

这些问题来自基线源码静态审计。执行时逐项复现、确认、修复、提交证据；扩展审计发现的同类问题加入本表。

| ID | 基线现象/风险 | 根因或定位 | 验收摘要 |
|---|---|---|---|
| D01 | 合法未触页 buffer 返回 EFAULT | `syscall.c` 只检查驻留 PTE | read/write/readv/writev/pipe/exec 等合法 lazy buffer 成功 |
| D02 | `copyout` 可能为没有合法 section 的地址创建页 | `pt.c` 将构造新地址空间与普通用户访问混合 | 普通用户非法地址不新增映射；Exec 构造入口分离 |
| D03 | 用户地址上界不一致、PTE/section 权限判断不完整 | `syscall.c` 与 `paging.h` 的 USER_TOP 不同；section_at 按页取整 | 唯一地址策略，溢出/跨页/NX/PROT_NONE/真正 RO 检查 |
| D04 | Ctrl+D 后全局 eof 粘住，重启 shell 仍 EOF | `console.c`、`console.h` | EOF 事件可消费；新 shell 实际执行命令 |
| D05 | CRLF 双换行、输入缓冲区满后不能提交行 | `console_intr`/ring | CRLF、满环、回绕、长行、编辑/EOF 精确回归 |
| D06 | Pipe 读可能等待填满请求，明明有数据也不返回 | `pipe_read` | 空时阻塞；有数据读至当前可用量即返回 |
| D07 | 多 writer 的小写入交错/小非阻塞写部分成功 | `pipe_write` 分段与锁释放后竞争 | 原子上限以内 all-or-nothing；大写允许短写 |
| D08 | Pipe/Console 等待事件计数积累、丢唤醒与关闭竞争风险 | `sem.c`、pipe/console 等待循环 | 事件与条件有正确的同步；并发压力无挂死、无无界忙等 |
| D09 | `fcntl(F_DUPFD*)` 关闭的合法编号测试缺失 | `sysfile.c` 已部分修复；现有测试只测 -1 | close 一个有效 fd 后，F_DUPFD/F_DUPFD_CLOEXEC 均 EBADF |
| D10 | `wait4` ABI 已修但覆盖不足 | `sysproc.c`、`proc.c` | 指定子进程/WNOHANG/退出码/ECHILD/EFAULT/重复 wait |
| D11 | `ppoll` revents 与 events、就绪数、timeout、pipe 状态错误 | `sysfile.c` | 真正 readiness、每 fd 计一次、阻塞/超时/关闭唤醒 |
| D12 | 未知 ioctl 可触发 ASSERT | `sysfile.c` | ENOTTY/EINVAL/EBADF；TIOCGWINSZ 正确输出 |
| D13 | `F_GETFL` 丢访问模式，F_SETFL/偏移并发问题 | `file.c`、`sysfile.c` | mode 保留；dup/fork 共享状态；lseek 与 I/O 同步 |
| D14 | FD 耗尽时 openat/pipe2 等存在创建/截断副作用与回滚风险 | `sysfile.c`、file/ inode | 失败资源和文件内容不被意外破坏；引用正确 |
| D15 | 全局单向 mmap_hint 消耗所有进程地址空间，释放后不复用 | `sysfile.c` | 进程级空洞查找，重复映射回收，非固定 hint 合法处理 |
| D16 | fork 前未触页的共享匿名映射之后可能分配不同页 | `paging.c`、`proc.c` | 共享匿名 backing object；父子与多代 fork 真正共享 |
| D17 | mmap 长度/偏移 int 截断、只写 FD 可读映射、类型/溢出边界 | `sysfile.c` | 64 位 ABI、合法权限、拒绝不支持 flag，文件大小边界 |
| D18 | sbrk 增长与已有映射碰撞、区间边界不统一 | `paging.c` | 检测重叠、下溢/上溢、失败 break 不变 |
| D19 | 共享文件页写回忽略部分写/失败，无明确 dirty 和 EOF 限制 | `paging.c`、`file.c` | 内容一致、不因映射长度擅自扩展文件，写回失败可观测 |
| D20 | mmap 分割/解除映射涉及多个 section 时 OOM 可能部分提交 | `unmap_range` | 预分配元数据、完整验证与清理；明确错误语义 |
| D21 | file I/O 中日志事务与 inode 锁序可能反转 | `file.c`、`sysfile.c`、`paging.c` | 全局锁序/事务预留审计，重压与故障注入无死锁 |
| D22 | 设备 inode 持锁阻塞读可能阻塞写；pipe offset 并发写 | `file.c` | 不持 inode 锁等待 terminal 输入；同步或消除无意义 offset |
| D23 | QEMU 断言可被 UART 回显命令触发，重复测试只检查 marker | `qtests.py`、`repeat_final.py` | 输出行/状态/内容断言，超时与 panic 检测，负例验证门禁本身 |
| D24 | 测试镜像重复使用产生文件/目录占用，历史日志未必对应 HEAD | `repeat_final.py`、qtests | 私有镜像、清理、单独持久化模式、commit/镜像哈希 |
| D25 | 用户 SIMD/FP 上下文仅保存 q0，潜在异步抢占寄存器破坏 | `trap.S`、`proc.h`、`swtch.S` | 完整用户 GPR/SIMD/FPCR/FPSR/TLS 上下文不串扰，压力实测 |
| D26 | OOM、ENOSPC、非法路径、失效 fd 等资源错误路径不足 | allocator/FS/syscall/proc | 分配失败安全退出、原始测试契约保留、无 leak/Panic |
| D27 | 已有报告仍把持久 EOF 视为正确；记录与实际代码不同步 | `docs/24300240055-final.md` 等 | 最终报告更新为真实设计，所有结果对应同一最终 commit |
| D28 | 共享文件映射与 inode 生命周期/截断/普通写入可能不一致 | shared-page registry、inode/file | inode 身份稳定、截断不复活旧数据、映射关闭正确回收 |

## 4. Phase 1–2：内存管理、地址空间、异常与系统调用

**Owner A1（VM）与 A2（进程/Exec）共同定义接口；共同文件按第 10 节 ownership 执行。**

### 4.1 统一地址空间模型

- 定义唯一用户 VA 上界、合法区间检查和 overflow-safe `[begin,end)` 计算；普通 syscall 不接受 kernel VA、NULL 非零长度 buffer、越界或 wraparound。
- 保留上游 Lab3 测试所需地址与 init.S 的特殊 bootstrap 约定（当前从 VA 0 执行）。bootstrap 的临时页不能成为普通 syscall 随意访问或 COW 的漏洞；需核对其引用/释放来源。不要简单扩大或缩小 USER_TOP 破坏课程测试。
- section/VMA 元数据区分页对齐范围、逻辑长度、文件 offset、权限及 backing object；完整支持 private/shared、anonymous/file、heap/stack、ELF 已装载段。明确页粒度与最后一页的可访问语义；不能把页对齐后的尾部当成无限制合法区间。
- VM 区间有序、互不重叠；将 `mmap_hint` 改为进程局部查找并复用 hole，合理使用 addr hint；不再为其他进程消耗全局虚拟地址。`MAP_FIXED` 替换前完成参数、元数据和资源预检查，保护内核及项目内部保留区域；用户程序自己替换合法用户区域的行为按文档约定处理。
- 长度使用 `size_t`/64 位、文件 offset 使用 `off_t`/64 位。所有加法、乘法、页对齐计算检查溢出，不用先截断后检查。
- 课程 sbrk 接口返回旧 break；核对课程对 PAGE_SIZE 对齐的约定；musl `brk` 需要字节级绝对 break，内部统一管理，若公开 sbrk 必须页对齐则由 wrapper 强制，不能损坏 musl 兼容。扩张检查与其他 section 重叠，收缩释放完整脱离的页；保留尾页按明确规则处理，不把整页回收与字节清零混为一谈。

### 4.2 VM 访问 API 与安全性

建议接口（名称可适配既有风格，但语义必须一致）：

```c
int vm_check_range(struct pgdir *pd, u64 va, usize len, unsigned access);
int vm_ensure_page(struct pgdir *pd, u64 va, unsigned access);
int vm_prepare_user_range(struct pgdir *pd, u64 va, usize len, unsigned access);
int copyin(struct pgdir *pd, void *dst, void *user_src, usize len);
int copyout(struct pgdir *pd, void *user_dst, void *src, usize len);
int copyout_build(struct pgdir *new_pd, void *dst, const void *src, usize len);
```

- `READ/WRITE/EXEC` 权限来自 VMA/PTE；已有驻留页与未驻留页均遵循同一规则。写入真正 RO/PROT_NONE/NX 指令访问必须拒绝。AArch64 无法在常见 EL0 页权限模型中严格表达只写不读的情况，按 Linux/AArch64 可表达的权限语义记录，不虚假宣称。
- `vm_ensure_page` 是用户页异常与 syscall buffer fault-in 的共享核心；禁止通过修改 FAR 寄存器或制造内核异常复用 trap 路径。对非法参数返回错误，用户态真实保护异常只终止违规进程。
- 普通 `copyout` 禁止为任意地址无条件分配页；`copyout_build` 仅供 Exec/init 在明确合法新布局上创建页面。内核必须通过用户页物理映射访问，不能将未经完整验证的用户指针用于直接写入。
- 先预检跨页权限与地址，避免因后续页非法引起明显副作用；必要时提前 fault-in/COW/pin 用户缓冲区，再进入 pipe 自旋锁、inode 锁、日志事务等关键路径。避免持自旋锁进行可能休眠的页分配、文件缺页读取或磁盘 I/O。对进程退出、VMA 修改及共享 backing 页释放定义生命周期保护；当前单进程无多线程时可利用该不变量，但应明确。
- syscall 层区分 `len==0` 与非法非零长度指针；读写 64 位长度、`iovec` 数组乘法、`SSIZE_MAX`/合理 IOV_MAX、路径最大长度、NUL 终止、跨页字符串、输出结构体初始化均统一验证。未知系统调用返回 `-ENOSYS`。错误不触发 kernel ASSERT。
- 所有系统调用按 Linux ABI 审计，包括 `read/write/readv/writev`, `pipe2`, `fcntl`, `ioctl`, `ppoll`, `stat`, `clock_gettime`, `gettimeofday`, `wait4`, `execve`, `mmap`。不得直接使用未准备的用户指针，尤其 `revents`、status、fd[2]、time/stat 输出。

### 4.3 Page Fault、零页和 COW

- 共享全零页永远不可被用户或内核直接写入、不可被普通引用计数回收；读缺页可映射零页，写缺页可直接建立私有零页，保证实际分配数量。
- 区分 translation fault、permission fault、data abort、instruction abort、write/read；非法或不支持的异常不能被误解释为普通 COW。用户态 fault 失败处理正确、内核态 bug 仍由内核故障机制报告。
- fork 复制 VMA 与已驻留页；私有可写页在父/子同时 write-protect，真实只读与 COW 状态明确区分。共享页按对象共享，不进入私有 COW。先增加引用再发布 PTE；失败回滚 child 页表和所有引用。父亲留下等价的只读 COW 状态可接受但必须保证可继续写，无错误或泄漏。
- 每次页表更新、权限降低、解除映射、替换页、跨 CPU 失效必须执行正确的 AArch64 TLB 与内存屏障序列。不得在其他 CPU 仍可能通过旧 PTE 访问时提前释放物理页；可先采用正确的全局 shootdown，再优化。
- 支持大量连续 fork/exit、跨页 syscall 输出、未驻留和已驻留的组合；统计物理页、页表页、VMA、共享对象及 COW 分配。回收不只看最终总页数，按对象类别核对。
- 可选性能点（不作为正确性前提）：唯一私有页引用时直接恢复可写、避免无意义复制；只有在引用检查与同步严格正确后保留。

### 4.4 文件与匿名共享 backing object

- `MAP_SHARED|MAP_ANONYMOUS` 引入独立引用计数对象，持有按页索引的 backing frames，fork 复制对象引用。父子在映射建立后均未触页、先后 fault、同时 fault、部分解除映射、多代 fork、父先退出均须一致。元数据无需一次分配整段物理页。
- 文件共享页按稳定 inode 身份 + 页 offset 统一索引。对象存活与 fd/cwd/目录链接无关；关闭/删除原文件名不影响已经存在的映射。inode 不得在映射或在途 I/O 存活时被回收复用。
- shared page 首次加载去重，竞态输家正确释放；加载、读写、截断、回收定义锁序和状态机，不持 spinlock 执行磁盘 I/O；不得因等待同一把 inode lock 形成递归死锁。
- 普通 `read/pread` 观察共享映射最新内容；普通 `write/pwrite` 更新相关共享页；写回只覆盖文件有效范围，不以 mmap length 自动增长文件。file EOF 后最后一页零填充，完整位于 EOF 之后的页访问应按本项目契约报用户 fault（现有信号子系统不完整时可终止进程）；原课程 mmaptest 允许建立比文件更长的映射，但不要求非法页可读写。
- `ftruncate`/`O_TRUNC` 缩小文件时失效相关映射、清零有效末页尾部、禁止 dirty 页复活被截断数据；重新增长的数据为零。私有已复制页面与文件-backed 未复制页面行为分别设计并实测。避免 raw inode number 复用污染 cache。
- Dirty tracking 至少做到「未写过的共享页不写回、已写页不丢数据」。优先软件写保护 + 首次写 fault 标记 dirty；若无法安全重置所有仍可写 alias 的 PTE，不得贸然清 dirty，宁可保持保守 dirty 状态。`msync`、unmap、exit 的同步失败与后续重试/错误记录要明确；不可忽略写回返回值。并发写入期间定义可线性化的同步点/快照语义，测试同步后读到的内容。
- 注册表容量不应导致静默失败。优先动态对象/分桶管理；若保留固定上限，达到上限返回 ENOMEM，完整清理并可复用；测试必须覆盖耗尽再恢复。现有 1024 slots 不得被误用为全部地址空间的永久限制。

### 4.5 `munmap`/权限变更不变量

- 前/中/后裁剪、覆盖多段、区间含空洞、长度非页倍数、重复 munmap、固定映射替换；剩余 `file_offset`/逻辑 length、引用计数和权限正确。中间切割预分配全部可能用到的元数据，OOM 不破坏尚应保留的映射。
- VMA、PTE、共享页引用、页表页同步回收；重复 map/unmap 不应累积空页表页直至 OOM。写回失败的处理不得悄悄丢失数据；显式操作可返回错误，exit 路径需定义安全清理与错误可观测方式。
- 不允许 mmap/munmap/mprotect 错误破坏 heap 识别、栈或其他段的元数据。`MAP_FIXED`/mprotect 与 VMA 拆分使用共享的区间修改事务，避免多个互相矛盾的实现。

## 5. Phase 1–3：进程、Exec、FD、Console、Pipe、Shell 与 FS 基础加固

### 5.1 A2：进程生命周期与 AArch64 上下文

- `fork` 父返回 child PID、子返回 0，子初始状态完整继承用户上下文、TLS、FD 表（独立条目、同一 open file object）、cwd 和 VMA；失败清除 PID、Proc、kstack、页表、共享引用；不可存在可调度的半初始化进程。
- `wait4` 真实 ABI `(pid, status, options, rusage)`，至少支持 pid=-1/指定正 PID、WNOHANG、正确退出状态。错误/无子进程不写 status；未实现进程组/完整 rusage 必须明确拒绝或提供正确受限值，不返回未初始化数据。新增多子进程乱序退出、重复 wait、跨页/COW status、非法 status、被打断等待。尽可能保留 Linux 兼容 errno 和 wait status 编码。
- 孤儿重挂、僵尸回收、PID 重用、最后一次上下文切换与释放顺序、kill 与 DEEPSLEEPING、CPU 间调度竞态；确保无 UAF、双重释放、重复入队、永不唤醒等待者。保留 Lab2/3 的原始语义。
- 审计 `UserContext`、`trap.S`、`swtch.S`、首次用户态构造、栈帧偏移、trap 入口来自 EL0/EL1 的区别。当前只保存 q0；目标支持完整 x0–x30、sp_el0、elr_el1、spsr_el1、TPIDR_EL0、q0–q31、FPCR/FPSR 的用户上下文正确保存恢复，核对内核编译器是否使用 SIMD 及 EL1 上下文切换。扩大 frame 时核对 4KiB kernel stack 深度与对齐，必要时调整内核栈分配策略；不得单纯增加栈数据导致 overflow。静态断言 + 汇编专用测试。若选择等效 lazy FP/SIMD context 方案，需达到同等语义并提供更严格验证。
- 真实测试：使用不同线程指针/寄存器哨兵值的多个用户进程，经 syscall、timer preemption、fork 后仍正确；使用显式汇编检查全部向量寄存器而非依赖编译器偶然使用 q0。异常、非法指令、只读写入、NX fetch 等只杀违规用户进程，不导致整个内核停机。

### 5.2 A2：Exec 完整语义

- 保留并强化现有「构建新 pgdir→校验→提交」结构。检查 ELF64、ELFDATA2LSB、EM_AARCH64、支持的 ET_EXEC/静态 ET_DYN 策略、PHDR 个数/位置/乘法溢出、p_filesz<=p_memsz、文件与 VA 边界、对齐、入口位于可执行段；按真实 ELF 的合法段对齐/重叠策略装载，不能误拒正常 musl 程序或放行恶意溢出。
- 保留原始静态用户程序兼容；明确不支持动态链接器、未实现重定位或解释器时返回 ENOEXEC。正确处理 BSS、文件尾页清零、段权限、16B 初始栈对齐、argv/envp/AT_NULL 及 musl 所需 auxv。Stack Guard 与用户地址空间区间正确。
- 旧地址空间中的指针数组和字符串全部通过安全访问 API 复制；处理 lazy 页、跨页、NULL/空向量、超长、不终止、非法向量指针、整数溢出；定义 ARG_MAX/每字符串上限，E2BIG 与 EFAULT 区分。
- 成功提交之后更新 PC/SP 和用户寄存器、TLS/FP 状态按新程序语义初始化；保留 PID、PPID、cwd 与非 CLOEXEC FD，关闭全部 CLOEXEC。失败不得损坏旧程序、旧映射、FD、cwd、进程资源或可运行性；禁止先关闭再验证。
- `envcheck` 保留，新增 `execprobe` 与 `exectest`：子进程用已知 argv/envp/继承的 cwd 和 fd 执行新程序，真实检查 FD 是否关闭、共享偏移是否保留；失败 Exec 仍可继续执行并访问原数据、仍保有 CLOEXEC FD。对非法 ELF/入口、截断 header、OOM、参数边界做系统测试。

### 5.3 A3：FD、file table、路径、文件读写

- 保留全局有界文件表 free list 优化、独立 OFD 与 per-process fd flags。`dup/dup3/F_DUPFD/F_DUPFD_CLOEXEC` 共享 offset/状态标志而非 inode 内容副本；独立 `open` 的 offset 独立。`close` 清除 fd 与 flags，最后引用释放底层对象；`fork`/`exec`/exit 引用匹配。
- `fdalloc`/`openat`/`pipe2` 两阶段资源预留、提交及回滚；返回 `EMFILE`/`ENFILE`/`ENOMEM` 区分。FD 耗尽时不能意外截断已有文件或残留半创建文件；失败路径不泄漏 open file、inode、管道端点。
- `F_GETFL` 返回 access mode 与支持的状态 flags；`F_SETFL` 只修改可变标志，不改变读写访问模式。`F_GETFD/F_SETFD` 针对 fd 条目；`dup3(old==new)` EINVAL、无效 fd EBADF、目标替换正确。对 musl 的 dup2 wrapper 提供兼容行为；不擅自定义不存在的 AArch64 syscall。
- `lseek` 使用 OFD 级同步，与同一文件对象 read/write/append 原子更新 offset；pipe/device 不可 seek 的类型返回 ESPIPE。使用同一同步机制访问共享状态 flags。`O_APPEND` 在 inode 级保证选取文件末尾与写入的必要原子性；多个并发 append 不相互覆盖。大写允许分事务，但不得造成已承诺的小记录追加语义失效。
- regular file、directory、device、pipe 类型检查与 `fstat` 一致；设备/管道支持正确类型统计，禁止对目录做普通写入。保留现有 `ls` 所需的目录读取兼容方式（迁移到规范 getdents64 见 Bonus）。不对不支持权限的磁盘格式宣称 Unix DAC 已实现。
- 路径解析验证绝对路径、相对 cwd、dirfd、AT_FDCWD、`.`、`..`、重复 `/`、根目录、末尾 `/`、空路径、组件长度、目录类型、父路径不存在。沿用当前 14-byte 固定名称槽与上游约定，不擅自改磁盘格式。真实文件路径在进入 inode 层前完整复制。
- `O_CREAT/O_EXCL/O_TRUNC/O_APPEND/O_DIRECTORY/O_CLOEXEC` 正确相互作用；错误 errno 尽量标准化。拒绝不支持的语义，不在参数不合法时先修改磁盘。打开后 unlink，直到最后 inode 引用释放前仍可读写；硬链接加入后链接计数与打开引用分别管理。
- `read/write/readv/writev` 短读/短写、零长度、错权限、越界、EOF、跨页、非连续 buffer、多个 iovec 的 offset 和错误传播正确。保留 musl stdio 行输入行为，同时不要为适配某个用户程序破坏通用 syscall 语义。

### 5.4 A4：Console、UART、Pipe 与 poll

**Console**

- ring 的读、已提交、正在编辑位置维持不变量；回显与实际提交区分，退格和 Ctrl+U 不删除已提交字符。DEL/BS、CR、LF、CRLF、普通字符、Ctrl+D、满环及长行全部定义并实现。
- Ctrl+D 是一次 EOF 事件：若先读到字符，先返回字符并保留 EOF 边界给下一次读；空 EOF 返回 0 后可接收新输入。修复全局 `cons.eof` 持久状态。PTY 验证退出 shell、init 重启后实际执行新命令；设备文件 cat 遇 EOF 后 shell 能继续读。
- 满缓冲区有强制可读/合理分段提交规则；不得因无法插入换行而卡住读者。重复回显、竞争输入、读端非阻塞模式、多个 reader、输出锁序均需测试。设备 inode 不应在阻塞 Console 读期间持有会阻碍独立写操作的 inode 锁。
- UART 输入保持单消费者、IRQ/轮询/CPU 路径正确，保留既有 VirtIO ACK 与 UART race 修复。未知 ioctl 返回 ENOTTY，不触发 ASSERT；实现有效 fd 的 TIOCGWINSZ 输出（固定终端尺寸可作为教学配置，明确记录），检查用户输出缓冲区。

**Pipe**

- 管道对象生命周期由实际读/写 open file object 的最后引用决定，dup/fork/close/exit 均正确；读写端同时关闭后最后一次释放，唤醒等待者不访问已释放对象。
- 空管道且存在 writer 时阻塞；有可用数据时返回当前可读字节，不等满整个 request。无 writer 时读尽现有数据，之后返回 0；无 reader 时返回 EPIPE（若未实现完整 SIGPIPE，明确本项目只返回错误）。零字节 I/O 合法。
- 建议提升原子写入上限至 POSIX 常见 4096 bytes：使用独立页分配而不是 `kalloc(sizeof(Pipe)+4096)`（当前 slab 最大 2KiB）。容量至少等于声明的 PIPE_BUF；容量与原子写入上限一致或明确区分。若现有用户头文件 PIPE_BUF 更大，必须实现与公开契约一致的原子性。
- 对 `n <= PIPE_BUF`，等待整个记录可容纳后在锁下提交，非阻塞空间不足时 EAGAIN 不部分写；多个 writer 不交错。大写可以分块、短写、阻塞；信号/kill/关闭在部分完成时返回实际字节数。用户 buffer 复制/缺页在不持自旋锁时准备，避免 lock 内睡眠；长写以合理 chunk 处理。
- 等待/唤醒用条件式循环与可靠事件通知（可实现 wait queue/condition abstraction），确保释放对象锁到休眠之间无丢唤醒。避免 per-byte post 引起无界积累和虚假唤醒。保证 IRQ-safe lock order；wait node OOM/中断处理不能解引用 NULL。多读者/多写者不饥饿到无法结束。

**poll/ppoll**

- 对每个 `pollfd` 根据请求 events 设置 `POLLIN/POLLOUT`，始终返回适用的 `POLLERR/POLLHUP/POLLNVAL`；负 fd 忽略。一个 fd 最多计一次，即使多个事件就绪。
- Pipe 的 readiness 与 buffer/端点状态一致：有数据可读、空且 writer 存在不可读、写端关闭 HUP、读端关闭 ERR；Console 按可提交输入/EOF 决定可读，普通文件按正常语义就绪。不得把所有对象视为 always ready。
- 支持 zero/finite/infinite timeout、monotonic deadline、kill 中断、`nfds=0` 的计时等待。通过事件序列/订阅与睡眠握手避免 busy-loop、丢唤醒；不在持有跨设备 spinlock 时等待。若完整信号掩码尚不支持，显式说明并拒绝不支持的 sigmask 操作；保留 musl 正常用法。

### 5.5 A4：Shell 与用户体验

- 保持上游 init.S→/init→sh 与 stdin/out/err。`cat` 支持单文件及 stdin（可支持多文件）、mkdir/ls/echo、cd 必须可运行；保留已有 `>`, `>>`, `<`, 多级 `|`, `;`, `&`, 括号。
- parser 错误、空行、未知命令、参数上限、长命令、重定向打开失败、fork/pipe 失败均正常报错并返回可用 shell。管道子进程关闭未使用的 fd，父子正确等待，后台子进程有回收策略，不积累 zombie。允许简化 quoting 规则，但支持至少单引号、双引号和反斜杠的常见命令输入，并写明未实现的高级 shell 展开。
- 独立测试验证实际 stdout 行、stderr、退出状态与文件内容；不能仅查找输入命令字符串。提供可用的 shell 状态查询（例如 `$?` 或显式状态工具），便于自动测试 guest 命令结果；不需要完整 Bash 语言。
- 新工具加入 `src/user/CMakeLists.txt` 与 `boot/CMakeLists.txt` 的统一注册清单；避免新增程序只编译未进入镜像。当前 `FSSIZE=1000`、单文件 `INODE_MAX_BYTES=140*512=71680`；新增静态 musl 程序可能使镜像容量不够。构建前计算空间，保留官方镜像配置及磁盘格式，单独提供扩展/压力镜像配置或多调用工具方案；确保所有正式程序均能真实安装与 exec。

### 5.6 A3：FS 事务、并发与资源不足

- 阅读 `cache.c`/`cache.h`/`inode.c`/`file.c`/`block_device.c`/`virtio_blk.c`。构建锁序表：OFD、操作序列化锁、inode、log reservation、block cache、shared backing、sched/IRQ。规定所有需要资源预留的路径不得持有会阻止其他事务完成的锁去等待日志空间。明确 `begin_op/end_op` 可休眠；不持全局 spinlock 进行 I/O。
- 当前 `OP_MAX_NUM_BLOCKS=10`。普通大写与映射写回按真实 distinct blocks 预算拆分，保留每次事务 crash-consistent。需要原子跨目录操作时使用可证明的事务预算；必要时扩展有界可变 reservation API，同时保持原始 begin_op 契约与日志容量/测试。不得把应原子的 rename 拆成多个可见中间状态的提交。
- 保持 Lab5 cache 23 项、Lab6 inode 8 项独立 Mock 语义。目录 lookup/insert/remove 返回的是索引还是字节偏移，以当前上游接口为准；`feb75d4` 已修改调用方，所有目录消费者审计。硬链接计数由相应上层操作统一维护，避免重复计数。
- 对教学框架可能使用 ASSERT/PANIC 表达内部不变量的原始 Mock API，保留测试契约；为用户态可触达的 ENOSPC/ENOMEM 等提供 fallible 路径与一致回滚，不能通过删除原始断言伪造测试成功。
- 文件系统满、inode 表满、达到最大文件长度、超长名称、重名、间接块分配失败、FD 表满、页分配失败、磁盘异常：已成功的写入返回真实字节数，未成功的操作无非法目录项/bitmap 泄漏；能够释放资源并继续使用。避免 OOM/ENOSPC 引发内核 panic。
- 启动顺序验证 VirtIO→MBR→superblock→日志恢复→root inode→init；核对分区边界、超级块结构及镜像容量。不要硬编码 Mock 布局，也不要用预制结果文件代替镜像生成。
- 重启和故障注入使用独立 raw 镜像副本，按日志提交点验证事务恢复，避免并行写同一镜像。真实硬件掉电与设备缓存刷新只在实际支持并测得时声明；课程单块原子写假设必须保留在报告中。

## 6. Bonus A：完整增强 Unix 文件子系统（主 Bonus，全部实施）

目标是把现有缓存、inode、目录、块分配和 file table 的优化整合成可操作、可测量、具有新增用户语义的完整项目，而非堆积 syscall 名称。

| ID | 功能 | 规范/验收 |
|---|---|---|
| BA1 | `pread64/pwrite64` | 显式 64 位 offset；不改变 OFD offset；与普通 I/O 和 mmap 一致；非法 offset/非 seekable 类型返回错误。对 O_APPEND 的 pwrite 行为选择并记录 POSIX/Linux 差异，不能无意改共享偏移。 |
| BA2 | `ftruncate`/`truncate` | 普通文件缩小回收数据块及空的间接块，增长部分零填充；尾块清零；非法 size/权限/文件类型/ENOSPC 正确；与共享映射、打开 FD、目录链接一致。保留最大文件大小，支持可预期错误。 |
| BA3 | `fsync/fdatasync` | 合法 regular fd，同步可观察的脏共享文件页及日志提交，返回真实错误；当前同步提交路径可在已持久化时快速返回。若支持 VirtIO FLUSH，则正确协商/提交并验证；否则明确只保证课程块设备模型中的持久性。 |
| BA4 | `getcwd` | 根据真实目录关系解析绝对路径，root 返回 `/`，支持深目录、chdir、rename 后 cwd；空间不足 ERANGE；已删除 cwd 有明确行为。 |
| BA5 | `linkat` | 硬链接共享 inode、修改可见、nlink 正确；禁止目录硬链接、重名失败、源不存在/flag 不支持安全处理；unlink 最后一项后有打开引用的 inode 不释放。 |
| BA6 | `renameat` | 同目录、跨目录、覆盖 regular file、合法目录移动；拒绝非空目录替换/类型不匹配/祖先循环/root 移动；更新 `..`、nlink、cwd 视图；同 inode/no-op 处理；操作原子并经崩溃注入验证。 |
| BA7 | `statfs/fstatfs` | 真实块/inode 总量和空闲量，与 bitmap、inode 状态及事务一致；统计非伪造固定常量；资源释放后变化正确。 |
| BA8 | `O_SYNC`/`O_DSYNC` | 保存状态标志；写入按支持的同步契约提交，实际等待必要持久化。当前每事务同步时复用已有机制，但给出差异与真实测试；不得只接受 flag 不实现行为。 |
| BA9 | `getdents64` | 正确的 AArch64/Linux dirent64 结构、record length 对齐、目录偏移、EOF、缓冲区过小和空槽跳过；更新 ls 或提供兼容入口；保留原始目录 ABI 测试。 |
| BA10 | `mkdirat/unlinkat/newfstatat/openat` 及 FD 扩展 | 完整 dirfd/flag/errno、设备文件、close-on-exec、共享偏移、引用生命周期；已有能力保留并强化。 |
| BA11 | 有界资源回收及错误路径 | FD、inode、块、file-backed VMA、log slots、cache pin、pipe 的联合压力；每类耗尽后可回收再分配；失败事务完整性。 |

实现说明：不改变 12 direct + 128 indirect blocks 的基础磁盘格式，不引入 ext4/FUSE/VFS 作为捷径。`ftruncate` 可采用零填充实际分配而不是稀疏文件；但增长后的读必须是零，ENOSPC 处理正确。`renameat` 原子性是主 Bonus 质量关键，不能仅实现 `link+unlink` 并称原子。对事务预算不足先验证容量并安全失败，若正常支持范围频繁遇到该限制，必须扩展 reservation 并重新跑崩溃恢复，不能以此作为常态功能缺失的借口。

### 6.1 性能与创新证据

复用现有阶段性历史 A/B，至少重跑代表性 6 项：块位图高占用扫描、inode 分配、目录末项/未命中、文件表高占用、间接块 I/O、批量释放；有条件复跑全部已保留优化的微基准。原始参考位于 `docs/optimization-*.md`、`docs/COMPETITION-AUDIT.md` 与对应 logs。

新增真实 QEMU benchmark（不能仅依靠 host Mock）：

- sequential create/write/read/unlink、大小文件混合、直接/间接块边界、大目录查找成功/失败、并发 append、open/close、fd 高占用；
- `pread/pwrite` 与 seek+read/write 对照、`ftruncate`/unlink 回收、rename、fsync/同步写；
- 共享映射与显式 read/write 的访问成本和写回；
- 分离冷/热 cache、低/高占用、单/多进程；保存设备请求次数、逻辑操作数、吞吐、P50/P95（样本足够时）、实际分配/释放计数。

公平对照：同一上游/自有基线、功能等价、同样镜像布局/数据、编译 flags、CPU/QEMU/WSL 环境、预热、独立重复与顺序交替；至少 5 轮成对测量。历史 173x/769x 等是特殊负载微基准，禁止称作全系统加速或乘积。性能门禁见第 12 节。

## 7. Bonus B：完整虚拟内存映射子系统（全部实施）

| ID | 功能 | 规范/验收 |
|---|---|---|
| BB1 | `mprotect` | `PROT_READ/WRITE/EXEC/NONE`，对齐与完整范围检查、VMA 分割/合并、权限升级受 backing 原始能力限制、COW 与真实 RO 分离；跨 CPU TLB 生效。 |
| BB2 | `msync` | `MS_SYNC` 真正同步有效共享脏页；支持 `MS_ASYNC` 的明确语义（教学内核可同步执行而非假装后台写回）；未支持 flag 明确拒绝。无效范围、private/anonymous 的适用行为文档化并测试。 |
| BB3 | 共享匿名对象 | 采用第 4.4 节对象模型，支持未触页 fork、alias lifetime、多进程共享、解除/退出回收。 |
| BB4 | VMA hole allocator | 进程级地址布局、hole reuse、合理 hint、固定映射、冲突预检查、区间 split/merge。长期映射不耗尽地址空间或元数据。 |
| BB5 | 共享文件页与 dirty tracking | 共享 alias、普通 I/O 双向一致、正确写回、失败处理、EOF/truncate/unlink 生命周期。 |
| BB6 | `madvise(MADV_DONTNEED)` | 私有匿名页丢弃后读零，私有文件页丢弃后从 backing 重新加载；共享文件页必要时先同步再 drop alias；共享匿名对象不能因单进程 discard 破坏其他 alias 数据。对不支持的范围/flag 明确报错。 |
| BB7 | Page fault/COW/VM 统计 | 真实统计 translation fault、COW fault、zero page hit、file fault、物理页分配、共享页及 VMA 数；提供进程/系统级一致快照供 vmstat。 |
| BB8 | Guard page、NX 与权限异常 | 明确 stack guard、PROT_NONE、只读数据、非执行页；非法访问只终止违规进程，其他 shell/进程继续运行。 |

实验必须有：64MiB 未触页申请的物理页消耗、稀疏触页、fork 后增量 COW、匿名共享对照、mprotect 权限切换、DONTNEED 后回收再缺页、`msync` 后重启文件检查。通过真实统计说明物理页与页表开销，不只展示运行时间。系统没有 swap，不能将匿名 discard 宣称为保留旧内容的换页。

## 8. Bonus C：系统可观测性、进程控制与用户工具（全部实施）

- syscall/ABI：实现 `getppid`、受限 `kill`、`nanosleep`/时钟等待、进程列表快照、内存/VM/文件系统/块设备统计接口；使用版本化共享结构和明确 syscall 编号，避免冲突课程 `pstat`/`sbrk` 等。不得将内核指针、未初始化结构或未授权的内存内容泄漏给用户。
- kill 采用当前教学内核的退出/alert 机制；支持 `sig=0` 存活检测及明确的终止信号子集（至少 SIGTERM/SIGKILL），保护 kernel/root/idle 与 PID 复用竞争。未实现的信号、进程组、handler、mask 等按文档约定返回错误，不声称完整 POSIX signal。正常退出/被终止在 wait status 中可辨认。
- sleep/nanosleep 使用真实 monotonic deadline 或 timer/wait queue，不 busy wait；被中断时合理返回 EINTR 和剩余时间。验证 CPU 不被无意义占满、其他进程继续运行。
- 提供 `ps`（PID、PPID、state 等）、`kill`、`sleep`、`free`（页/内存）、`vmstat`、`df`、`iostat`、`pwd`、`rm`、`touch`、`wc`，另提供 `mv`/`ln` 作为 rename/link 的直观验收工具。每个工具调用真实 guest syscall/统计，支持合理参数、错误信息及退出状态。
- `ps` 不遍历悬空 Proc 指针；锁保护下一致 snapshot，有限容量/分页查询，release locks 后复制到用户。`free`/`vmstat`/`df`/`iostat` 统计真实系统活动，说明单位和范围；使用原子计数或锁保护，不因采样扰动核心路径。
- Shell 可演示：`mkdir d; cd d; pwd`、`echo hello > a; ln a b; mv b c; cat c; rm a`、`echo hello | wc`、`sleep`/后台任务与 `ps`/`kill`、`df` 前后变化。可用多调用用户程序节省镜像空间，所有命令必须实际可运行，而不是仅打印帮助。

## 9. 范围与兼容边界

高标准不等于无限功能。全部实现第 1–8 节，不引入完整 VFS/多文件系统挂载、网络协议栈、swap、动态链接器、线程/TLS 多线程生命周期、完整 POSIX 信号/权限/用户组、SMP 调度算法重写、GUI、USB 等新子系统。这些与当前课程框架不成比例，不属于本轮目标。若正式 Final 新增其中任何要求，以正式 rubric 为准单独制定增量。

本轮依旧是 AArch64 + QEMU virt + musl 静态用户态 + 教学日志文件系统。保留磁盘结构与课程容量语义；扩展测试镜像允许放大分区/块数和 inode 数，但不修改官方测试阈值或磁盘格式。所有未支持的通用 Linux 接口应有明确错误/范围，而不是 stub 成功。

## 10. 五个 Subagent 并行开发协议

### 10.1 分工与唯一写入所有权

主 Agent 是唯一集成负责人，负责 Phase 0、跨模块接口冻结、冲突裁决、最终合并、全局锁序、最终验收与交付。可同时启动最多 5 个 Subagent。Agent 不是按测试文件平均分配，而是按架构和数据所有权分工。

| Agent | 主责与任务范围 | 独占源码/文档区域（默认） | 关键交付 |
|---|---|---|---|
| A1 — VM | D01–03、D15–20、D28 的 VM 部分；全部 Bonus B | `kernel/paging.c/.h`, `kernel/pt.c/.h`, `kernel/mem.c/.h`, `aarch64/mmu.h`, `kernel/syscall.c/.h`；独立 VM 测试 | 统一 fault-in/copy API、COW、共享匿名/文件对象、VMA、mprotect/msync/madvise、VM 统计 |
| A2 — Process/Exec | D10、D25、进程 OOM 与生命周期；Bonus C 的进程控制 | `kernel/proc.c/.h`, `kernel/exec.c`, `kernel/sysproc.c`, `kernel/sched.c/.h`, `aarch64/trap.c`, `aarch64/trap.S`, `aarch64/swtch.S`；独立进程/Exec/寄存器测试 | 完整上下文、fork/wait/exec/exit/kill/sleep、资源回收 |
| A3 — FS/FD | D09、D13–14、D21–22、D26、D28 的 FS 部分；全部 Bonus A | `fs/file.*`, `fs/inode.*`, `fs/cache.*`, `fs/block_device.*`, `fs/fs.*`, `fs/defines.h`（保持格式）、`kernel/sysfile.c` 的所有者；独立 FS/FD 测试与基准 | 事务与锁序、完整 FD、文件操作扩展、持久化、性能验证 |
| A4 — IPC/Terminal/Shell | D04–08、D11–12、D22 的 IPC 部分；Bonus C 工具 | `kernel/console.*`, `fs/pipe.*`, `common/sem.*`, `driver/uart.*`、需要的 IRQ/clock/virtio 变更经协调；`user/sh`, `user/init`, 用户工具及独立 IPC 测试 | EOF、pipe、poll readiness、等待通知、shell、真实命令工具 |
| A5 — Verification | D23–24、D27，全部验收、压力/故障注入、文档证据 | `docs/tools/*`, `scripts/*`, 外层 `scripts/verify-wsl.ps1`, 统一用户测试注册和构建/镜像清单、`docs/FINAL-*`；新增集成测试 | 自动化门禁、原始上游测试保全、测试 harness、最终覆盖矩阵/结果汇总 |

共享热点文件由主 Agent 协调，禁止同时多人随意改动：`sysfile.c`、`proc.h`、`paging.h`、`file.h`、`sem.h`、`syscallno.h`、`core.c`、`CMakeLists.txt`、`boot/CMakeLists.txt`、`mkfs` 和构建配置。

- A1 实现 VM 模块 API；A3 负责 `sysfile.c` 中 mmap/munmap/mprotect/msync/madvise syscall wrapper 的接入，或者主 Agent 预先抽出 `sysvm.c` 交给 A1。禁止 A1、A3 并行编辑同一 wrapper 文件。
- A4 实现 Console/Pipe/Poll 的核心函数和独立模块；A3 接入 `pipe2`、ioctl、ppoll 的 wrapper 与文件分派。必要时在 Phase 0 抽出 `sysipc.c`，所有调用名和 ABI 统一注册，防止重复 define_syscall。
- A2 负责进程结构、fork/exit、调度和 trap；A1 提供 VM fork/teardown API。A4 的等待队列依赖 A2 的调度接口，不擅自修改 sched.c。所有底层同步重构共同评审。
- A3/A1 联合维护文件共享页一致性：A3 提供不递归获取 inode lock 的读写/size/flush/truncate hook，A1 定义 backing object 与引用、dirty 状态。双方先确认调用图和锁序再编码；不得各自实现一套文件缓存。
- A5 管理测试 program/镜像注册与门禁；各 Agent 在独立路径编写自己的测试，向 A5 提交新增目标清单和 marker。A5 不修改业务逻辑以迁就测试，发现 bug 开 issue/交给 owner。
- stats 结构及自定义 syscall 编号由主 Agent 统一分配；各 owner 提供采样接口，A4 实现用户工具，A5 集成测试。

### 10.2 并行流程与交接（不使用共享可写工作区）

1. 主 Agent 保存用户工作区状态、锁定工作基线 `BASE`，在可控的独立 Linux 目录建立集成分支 `final-hardening`（或遵循实际 repo 分支规范）；在有未提交修改时，不把它们自动吸入新提交。基线信息记录 `docs/FINAL-WORKLOG.md`。
2. 确认 Subagent 具备真实独立 worktree、分支和工作目录的能力；启动 A1–A5，每个分支从同一已确认基线创建，例如 `final/vm`、`final/proc`、`final/fs`、`final/ipc`、`final/verify`。主 Agent 下发本规格、各自范围、依赖及共享接口所有权。
3. 每个 Agent 使用独立 `build-*`、测试目录、`sd.img`、日志、QEMU 串口/进程。共享只读源码/依赖缓存可接受，任何 raw 镜像不得被多个 QEMU 同时写。物理 CPU 负载高时限制并行构建/QEMU 数量，性能 A/B 串行执行。禁止为提速跳过测试。
4. 第一轮各 Agent 先审计、编写失败回归、定义接口与锁序；A5 同时固化 baseline 和增强测试驱动。所有涉及跨模块的签名/结构/锁序在实现前由主 Agent 确认，形成 `docs/FINAL-INTERFACES.md`。可以并行完成互不依赖的基础修复，不等待所有设计才开始。
5. 第二轮先合入可独立验证的基础层提交：A1 的访问/映射 API，A2 的上下文和生命周期，A3 的 FD/事务基础，A4 的 IPC/Console 修复。对相互依赖的部分使用接口先行的独立小提交；在临时集成分支联合验证后再推进。禁止将未通过相关门禁的实现直接当作完成品。
6. 第三轮并行交付完整 Bonus：A1/A3 联合实现共享文件页、truncate、msync；A2/A4 联合完成等待/进程控制/工具；A5 持续运行扩展门禁和负例，并在最终集成上执行端到端测试。
7. 每个 Agent 必须提交：变更清单、缺陷复现、设计及锁序、新增测试及命令、真实输出、未覆盖点、commit SHA、对其他 Agent 的接口需求。主 Agent 合并前实际审查 diff 和证据，不接受仅口头声称完成。
8. 合并顺序按真实依赖 DAG 决定，不机械按编号；基础 ABI/VM、生命周期/等待、文件/IPC、交叉一致性、工具/构建、最终测试与文档依次形成可运行里程碑。合并后重新执行受影响模块回归，最终所有测试只认同一集成 commit。
9. 若当前执行环境不支持 Subagent/worktree，主 Agent 应按这五个任务包逐项串行完成，并明确记录实际执行方式，不能虚构 Subagent 已运行。禁止各 Agent 再自行无限递归派生子任务。

### 10.3 统一接口交付协议

主 Agent 在第一轮审查后确认下面的接口契约（不要求盲目使用指定命名）：

| 交叉接口 | 提供者→使用者 | 必须约定 |
|---|---|---|
| vm_prepare_user_range / copyin/out | A1→A2/A3/A4 | 权限、fault-in、COW、是否睡眠、错误码、内存生命周期 |
| vm_clone / vm_teardown / exec build | A1↔A2 | 所有权转移、失败回滚、TLB、页面引用 |
| file read/write at、inode size、truncate、flush | A3↔A1 | inode 锁、log reservation、共享页通知、写回错误 |
| file flags、pipe readiness、console readiness | A3↔A4 | 共享状态同步、事件 mask、poll 唤醒、对象引用 |
| wait queue/kill/deadline | A2↔A4 | scheduler lock、IRQ、丢唤醒、超时、取消与资源回收 |
| stats snapshots | A1/A2/A3/A4→A4/A5 | 版本、单位、锁、真实计数、用户结构 ABI |
| user binaries/markers | A1–A4→A5 | 名称、编译和镜像安装、期望退出状态、测试依赖 |

接口变更必须同步更新所有调用方、原始课程测试适配及文档；不能靠循环依赖、未初始化全局变量、临时 stub 或静默降级完成集成。

## 11. 测试规范：独立回归、错误注入与长期压力

### 11.1 测试组织

优先在现有仓库结构内增加独立测试，避免将所有扩展塞进官方 `usertests`/`mmaptest`。

```text
os-kernel/
  src/user/
    usertests/           # 保留课程文件测试及有效历史扩展
    mmaptest/            # 保留课程映射测试及有效历史扩展
    fdtest/              # FD/路径/文件操作与 errno
    exectest/            # ELF/参数/回滚/权限
    execprobe/           # Exec 后实际观察 cwd/FD/env/argv
    proctest/            # fork/wait/kill/资源回收/上下文
    pipetest/            # IPC/并发/close/非阻塞/poll
    vmtest/              # VMA/Heap/COW/共享/权限/统计
    fsstress/            # 真实文件系统并发和资源压力
    fsbench/             # guest 端到端性能
    ostools/             # 可选 multi-call 工具实现
  src/fs/bench/          # 已有 host 单元/A-B + 新增事务故障注入
  src/test/              # 保留原始 Lab1–3 等内核测试
  docs/tools/            # 门禁、PTY 驱动、独立镜像、验证清单
  docs/FINAL-*.md         # 设计、覆盖、验证、Bonus、工作记录
```

实际文件名可适配仓库，但上述每个测试族都必须存在且可运行。为控制镜像和测试程序大小，可将多个测试编译成一个可选择 test family 的 runner；其每项仍须独立报告。所有新增二进制进入构建及镜像，mkfs 的文件名/文件大小/块数不突破磁盘格式。

### 11.2 强制用例矩阵（各 family 的最小行为集合）

以下分号分隔条目均需建立可执行断言；可采用参数化测试覆盖组合。优先完整覆盖语义，不以凑出某个测试数字为目标。预计 150–220 个可命名场景；不能用大量相似 happy path 替代异常与并发路径。

| Family | 强制覆盖行为 |
|---|---|
| FD1：描述符 | 最低可用 FD；dup 共享 offset；独立 open offset；dup3 target 替换/同 fd；F_DUPFD lower bound；关闭但范围合法 FD；CLOEXEC set/clear；F_GETFL mode；共享 O_APPEND/O_NONBLOCK；FD/全局 file table 满后回收；重复 close；错误 flags；FD 耗尽 open/pipe 回滚 |
| FD2：路径 | root、绝对/相对路径、cwd、dirfd、`.`/`..`、重复斜杠、末尾 `/`；空/超长/无 NUL；非目录中间项；路径不存在；跨页 path；O_EXCL 冲突；O_DIRECTORY；打开后 unlink；硬链接；删除/移动 cwd；getcwd buffer 不足 |
| FD3：I/O | 零字节、错权限、read EOF、短读/写、跨页 buffer、多个 iovec、过大 iovcnt/len；lseek 正负与溢出；并发共享 offset；O_APPEND 多进程记录；pread/pwrite 不改 offset；目录与设备/pipe 类型；fstat/getdents64 边界 |
| Exec | 正常 init/sh；多 argv/env、空向量、跨页和 lazy 参数；E2BIG/EFAULT；非法 magic、架构、文件头/PHDR 截断、p_memsz/p_filesz、地址溢出、非法 entry、NX；BSS 零；16B stack；OOM 中途失败；失败后旧映射/FD/cwd 完整；成功后 CLOEXEC 实际关闭、非 CLOEXEC 保留、PID/cwd 保留 |
| Proc | fork 父子返回；共享 FD/独立 fdflags；匿名和文件 VMA；多代 fork；父先退出/子先退出；多个子进程乱序；waitpid 特定/any/WNOHANG/ECHILD/无效 status；退出码与终止状态；孤儿与 zombie；PID 重用；进程创建失败；大量 fork/exit 回收；GPR/TLS/FP/SIMD 抢占隔离 |
| VM1：Heap | sbrk(0)、增长、缩小、下溢/上溢、与 VMA 冲突；未触页无数据页增长；稀疏读零/写入；收缩释放、重长清零；多代 COW；只读/非法页/内核地址/NX fault；退出全部回收 |
| VM2：Syscall Memory | read 到未驻留 heap/anon；write 从 lazy zero 页；文件-backed 未触页 buffer；跨页读写；第二页非法；COW status/pipefd/stat/revents；只读/PROT_NONE 输出；NULL/整数溢出/非法地址；失败无额外非法映射 |
| VM3：Mmap | private file RO/RW；shared file 双向一致；close/unlink 后存活；同文件多 alias；文件 offset 非零、最后一页、EOF 外完整页；首/中/尾解除映射；跨多个 VMA/空洞；重复 munmap；MAP_FIXED 替换；合理 hint；64 位 offset/length；RO fd shared writable 拒绝；write-only fd；invalid flags；未驻留共享匿名 fork 及并发 fault；部分 unmap 与对象回收 |
| VM4：Bonus | mprotect RO/RW/NX/NONE、权限升级限制、split/merge；msync 数据写回与重启；无脏页无需重复写；截断/增长与映射一致；madvise 私有匿名/文件及共享 alias；map/unmap 10000 次地址复用；共享对象/页表元数据无泄漏；映射上限耗尽后恢复 |
| Pipe | 读空等待；短读；写满等待；O_NONBLOCK 空/满；小写 all-or-nothing；大写短写；EOF 有剩余/无剩余；EPIPE；dup/fork endpoint；reader/writer close race；多 writer 原子记录；多 reader 数据无丢失/重复；等待者 kill；copyout 错误；pipe2 回滚；poll readiness/HUP/ERR/timeout |
| Console | 正常行、CR/LF/CRLF；BS/DEL；Ctrl+U；空行 EOF；带数据 EOF；新 shell 真正恢复；cat device EOF 后交互；ring wrap；满 ring/长行；非阻塞；读写并发；PTY 输出回显与命令结果区分 |
| Poll/Time | events mask；单 fd 多事件只计一次；负 fd/POLLNVAL；普通文件、pipe/console 状态；零/有限/无限等待；nfds=0；无效 timespec/overflow；事件与 timeout 竞争；kill 中断；nanosleep 非忙等及剩余时间 |
| FS1：事务 | 直接/间接边界；inode/cache 空槽复用；文件、块、inode 耗尽；grow/shrink 与尾部清零；多进程 create/open/read/write/append/unlink；同名竞争；rename 跨目录/覆盖/循环/非空目录；硬链接/nlink；日志预算耗尽；锁序压力；统计真实变化 |
| FS2：持久化 | 创建/写/append/truncate/rename/link/unlink 后重启；shared mmap/msync/fsync 后重启；日志恢复不同 crash cut；重复恢复幂等；有效目录项/块映射/bitmap 一致；恢复后可继续写入 |
| Shell/Tools | init→sh；echo/ls/mkdir/cat/cd/pwd；重定向/append/stdin；二级/三级管道；`;`、后台、括号、引号/转义；错误命令/参数/资源不足后恢复；ps/kill/sleep/free/vmstat/df/iostat/rm/touch/wc/mv/ln；退出状态；无 zombie |

### 11.3 故障注入与 invariants 检查

- 增加显式的测试构建选项与 deterministic fault injection，仅在测试模式激活；禁止在正常运行中以测试文件名/常量特判。对 alloc、file_alloc、inode/block allocate、VMA split、fork page table、Exec segment、log reservation、共享页创建等关键分配点进行失败注入。
- 每项失败前后核对对象计数与可见状态；验证失败后系统仍可继续分配、打开文件、启动进程、读写目录。不接受「没有崩溃但功能已损坏」。
- 保存内核资源计数：物理数据页/页表页/slab 对象/Proc/PID、file table 活跃项、inode 引用与链接、pipe 对象、VMA、共享 backing、缓存 pin 和日志 reservation。允许合法有界 cache 预热与常驻对象，不能以 cache 为借口掩盖持续线性增长。
- Debug invariant 检查：文件表 free-list 无环/无重复，已使用/空闲互斥；VMA 不重叠；引用非负；pipe occupancy 不超容量；目录链接与 bitmap 正确；scheduler 对象只在合法队列；日志 slots 与事务预算一致。生产版禁用高开销全量扫描，但保留内部必要 ASSERT。
- FS crash injection 区分宿主 Mock 真实故障测试与 guest 镜像测试。Guest 在选定事务提交边界故意终止 QEMU，或使用确定性写入前缀/测试 hook，重启同一副本验证恢复。不以正常退出模拟突然 crash；不破坏唯一的用户磁盘镜像。
- 至少对 create/write/rename/truncate/link/unlink 的代表性事务覆盖日志写入前、日志数据部分写、commit header 写入后、checkpoint 部分完成、header 清除后；期望恢复为事务前或事务后状态，不可出现中间不变量破坏。较大写入的多个独立事务允许符合已提交前缀，而非假设整个大 write 一定原子。

### 11.4 压力与资源回收

| 场景 | 最低验收规模（允许提高，不得为隐藏失败而降低） |
|---|---|
| 地址空间 | 单进程 10000 次 map/touch/unmap；多个进程分别执行；含部分 unmap/mprotect 循环；地址和元数据复用 |
| Proc/PID | 累计 1000 次 fork/exit/wait，覆盖 PID 重用及多代 fork；多批并发 children，规模适配真实可用资源 |
| FD | 重复 fd 分配/关闭至少 10000 次；per-process 满表；全局满表用原始真实实现的 host bench 或安全 guest 压力镜像，回收后再满表 |
| Pipe | 4 writer + 4 reader 等并发组合，累计不少于 10000 条可校验记录；512/4096 边界、不同记录长度、阻塞/非阻塞、close/kill race；无重复/丢失/交错 |
| FS | 至少 4 个并发 worker，数千次 create/write/read/append/rename/unlink 或等价参数化操作；覆盖高占用与满盘；独立 stress 镜像；每条数据有校验和/模式验证 |
| Shared VM | 多进程并发 fault/读写共享匿名和共享文件，至少 1000 次同步或生命周期轮次；有同步约束的结果严格检查 |
| IRQ/Scheduler | I/O 负载与 compute/sleep/kill 并发；多个 CPU；DEEPSLEEPING 不被错误唤醒；重复初始化、退出和切换无状态破坏 |
| 长时混合 | 至少 2 小时真实 guest 混合 FS、IPC、进程、VM 工作负载；分段记录吞吐和资源计数；可继续执行命令，无卡死/Panic/持续资源增长 |

压力用例可分批进行，以课程最大文件大小/磁盘布局/单进程 FD 限制为约束；不得通过扩大官方测试的容量或减少操作验证来虚假通过。扩展镜像和正式教学镜像均须至少一次全功能回归。

## 12. 最终验收 Gate：全部必过，性能须有证据

每个 Gate 在 `docs/FINAL-VALIDATION.md` 中记录命令、环境、commit、日志及明确 PASS/FAIL。A5 负责 harness，主 Agent 对最终状态负责。阶段中失败允许修复，但最终必须全部重新通过。

| Gate | 项目 | 通过标准 |
|---|---|---|
| G00 | 源码与构建审计 | 当前代码干净、无意外未提交变更；审计通过；无新增编译警告或未解释告警；可从源码生成 musl/ELF/镜像 |
| G01 | Lab0–6 官方回归 | 原始 Lab0 四核启动证据；Lab1 3 次 kalloc PASS 与 Usage；Lab2 proc；Lab3 VM/user_proc 及公平性；Lab4 I/O/MBR；Lab5 23/23；Lab6 8/8。测试应真实执行，保留完整日志 |
| G02 | Final 官方功能 | shell 启动、echo/ls/mkdir/cat、原始 usertests、mmaptest、Console、Pipe、heap/COW、设备文件；逐项检查实际输出 |
| G03 | 全部 D01–D28 和扩展语义 | 所有已知缺陷有复现或代码确认及独立测试；第 11.2 节全部场景 PASS；无跳过核心项目 |
| G04 | Bonus A/B/C | BA1–BA11、BB1–BB8、第 8 节工具均在 QEMU 可验证；每个功能可运行、可解释、有 errno/边界测试 |
| G05 | 并发/资源/错误注入 | 第 11.3、11.4 节满足；无 hang、panic、未解释 leak、无持续增长；失败后可恢复 |
| G06 | 持久化/崩溃恢复 | 独立镜像重启验证、真实 crash cut/Mock 故障注入、事务不变量与数据校验均通过 |
| G07 | 1/2/4 CPU 配置 | 默认四核全套；若上游 NCPU 为固定 4，则添加受控编译配置与正确启动适配，不破坏默认；单核/双核运行主要生命周期、VM、IPC、FS 扩展及压力子集，证明不是依赖固定调度时序 |
| G08 | 重复 Final | 同一最终 commit 默认 4 核连续 30 次完整 Final 基础 + 全部常规扩展测试（不含小时级压力每轮），30/30 无重试掩盖；每轮真实 guest 输出与 marker 完整；另做至少 10 轮复用镜像的持久化/重复运行检查 |
| G09 | 性能 A/B | 第 6.1、7 节代表性历史微基准及真实 QEMU benchmark；至少 5 次成对重复；完整原始数据，单位与口径；统计有意义的性能变化、回退及原因 |
| G10 | 长时混合 | 不少于 2 小时的第 11.4 节混合工作负载，期间和结束后均能正确执行功能测试 |
| G11 | 最终交付 | 新鲜 clone/worktree 的可复现完整构建；所有测试和报告对应最终 commit；必要 PDF 和源码提交材料完成；无伪造证据 |

**性能要求：** 正确性优先。以 Phase 0 同环境 baseline 为准，默认不接受稳定、可归因的核心路径显著退化；对大于约 10% 的中位数回退开展 profile、修复与复测，若是不可避免的正确性/功能成本，记录 A/B、原因和替代方案。不要把随机波动设为硬阈值，也不要牺牲同步与错误处理换速度。保留现有主要优化的机制及证据，复测不一定重现历史绝对倍率。

### 12.1 Harness 硬性要求

- `qtests.py` 的 PTY 驱动读取真实输出，区分输入回显、独立 stdout 行、失败信息、shell prompt；每个命令有明确起止边界。检查真实 guest 退出状态（通过专用 runner 或可验证协议），不依靠字符串子集匹配。
- 现有 `send()`、`pump()`、`require()` 等逻辑需审计：QEMU 退出、串口中断、超时、stderr、panic、fatal/error/FAIL 标记、无限循环均视情况失败。预期的负例错误输出与真正失败分开处理，避免误报；不得因允许负例就忽略所有 error。
- 每项测试使用唯一可核对的 case ID，输出真实 PASS/FAIL、实际结果及预期。runner 在任何失败后退出非零并保留日志；test driver 不能替 guest 直接打印通过 marker。
- 对 harness 进行负例自测：人为让一个 guest case 失败、只回显命令不输出结果、移除一个 marker、模拟超时或进程异常退出，确认 harness 确实报告失败。
- 每轮在独立临时镜像/快照中运行，或明确启用持久化模式并清理命名资源；禁止累计 `qt-dir-*` 等耗尽正常镜像。每个 run 保存原始 guest log、host log、seed、CPU 数、镜像/commit/配置标识、退出状态和耗时。清理 QEMU 子进程与文件锁。
- 新增统一入口，例如 `./scripts/verify-final.sh --profile quick|full|stress|release`（可沿用现有 `verify.sh` 并加参数）。quick 用于开发定向回归，full 执行 G01–G04，stress 执行 G05/G06/G10，release 执行完整 G00–G11；不能将 release 简化为 quick。
- Host Mock/UBSan、真实 AArch64 QEMU 与历史性能记录分开归档。宿主 sanitizer 通过不能代替真实内核调度与磁盘测试；可用 ASan/UBSan/TSan 补强适用的 host 模块，但不得声称它们覆盖了整个内核。

## 13. 实施里程碑与退出条件

| Milestone | 执行重点 | 退出条件 |
|---|---|---|
| M0 — Baseline | 主 Agent + A5，核对正式/草案要求、仓库、上游、测试与环境；5 个 Agent 分配 | baseline 日志、源/测试哈希、所有权表、接口初稿、失败清单 |
| M1 — 根因修复 | A1–A4 并行，A5 建 harness；D01–D28 中可独立修复项 | 缺陷有独立回归；原始关键测试不退化；接口冻结 |
| M2 — 内核一致性 | VM、FD/FS、进程/IPC 交叉集成；锁序、引用、分配失败 | C-FD/FORK/EXEC/SHELL/CON/PIPE/VM/MMAP 全部 PASS；基本压力与权限测试通过 |
| M3 — Bonus 全量 | BA1–BA11、BB1–BB8、BC 工具；QEMU 实际验证 | 所有功能完成，不留 stub；独立 Bonus 证据；跨模块测试通过 |
| M4 — 可靠性与性能 | 资源耗尽、故障注入、持久化、长时、A/B、并发调试 | G05/G06/G09/G10 通过；发现的缺陷回到 owner 修复，不直接修改门禁 |
| M5 — Release | 主 Agent + A5：干净源码、1/2/4 核、30+10 轮、完整报告 | G00–G11 最终同版本全部 PASS；完整交付可复现 |

M0–M5 不按固定时长切割，可在依赖允许时并行推进；不许因某个局部测试过早宣布全部完成。若正式要求发布后有额外任务，立即更新覆盖矩阵，先完成官方新增要求，再继续自选 Bonus。若遇实际环境阻塞，记录具体命令、失败日志、受影响 Gate 和可行的替代路径；未验证项不标 PASS。

## 14. 最终报告、代码与证据交付

### 14.1 文档

- `docs/FINAL-COVERAGE.md`：课程项、所有 D/BA/BB/BC、源文件/函数、测试 case、原始日志、最终状态。
- `docs/FINAL-INTERFACES.md`：跨模块接口、锁序/等待语义、对象所有权、ABI、磁盘契约、地址布局、错误码。
- `docs/FINAL-BONUS.md`：主 Bonus A 的文件子系统功能扩充与性能，Bonus B 的内存对象/权限/写回，Bonus C 的真实工具；与课程基础项区分，给出设计图/关键不变量/实验结果。
- `docs/FINAL-VALIDATION.md`：G00–G11 的可复现命令、环境、配置、结果、原始日志索引；真实失败和修复记录；性能对照、资源变化及结论。
- `docs/FINAL-WORKLOG.md`：每个 Subagent 的任务、分支、提交、接口交接、复现结果、问题关闭记录。只记录实际完成的工作。
- 更新 `docs/DESIGN.md`、`docs/HANDOVER.md`、`docs/COMPETITION-AUDIT.md`、`docs/lab-final-progress.md`、外层 README、`os-kernel/README.md`、`docs/tools/README.md` 中过时事实与命令，保留历史结果口径。
- 更新 `docs/24300240055-final.md`，生成正式 `24300240055-final.pdf`；正文建议 12–18 页，若覆盖需要更多页则按内容调整，不用长代码/全日志充页。以正式课程报告要求为准，附实际运行日志与截图。

报告重点：环境与 commit；9 项评分覆盖；文件表/引用与路径；ELF/argv/envp/资源 commit point；Fork/COW/共享零页；用户内存权限；Console EOF/Pipe 并发；mmap 对象/写回；主 Bonus 功能与对照；三组实际 Bonus 验证；正常/异常/并发/持久化实验；关键调试问题与真实解决过程；如实记录模型工具使用及人工参与。不能写「持久 EOF」为正确实现，不能把已有历史日志冒充新测试。

### 14.2 交付检查

1. 固定最终源码 commit，记录 upstream final ref 与正式要求版本；若课程要求 `final-dev`/`final-submission` 或压缩包，生成符合要求的分支/包，检查报告对应 commit。
2. clean checkout/worktree 按 README 一键构建、生成全新镜像、验证。避免依赖本地绝对路径、私有缓存、预生成镜像或未提交 musl 修改。
3. 保留实际 log 与必要截图，按 commit/日期/测试 family 组织；不要把大量构建目录、重复二进制、raw 镜像、临时 agent 文件混入提交。保留有价值的历史实验。
4. 提交前全局检查 TODO/FIXME、空函数、`return 0` stub、异常 ASSERT、未检查分配、直接用户指针访问、潜在锁反转、未处理 I/O 错误、资源释放与文档偏差。区分原始注释标签与真实未实现功能。
5. 只有主 Agent 完成全部合并、review 与最终 Gate 后才更新 `.agent_goal.md` 为完成状态。需要 push 时遵循实际用户授权；禁止擅自提交课程 eLearning 或覆盖用户未授权分支。

## 15. Definition of Done — 必须同时成立

- 课程当前可见的 100 分对应全部技术功能真实实现；正式发布后核对并纳入任何新增要求。自选 Bonus 的全部明确功能（BA1–BA11、BB1–BB8、BC）完成且有独立证据。
- D01–D28 逐项关闭，执行期间新发现的相关缺陷也有修复和回归；没有已知可复现的本规格范围内功能错误、死锁、资源泄漏或数据不一致。
- G00–G11 全部 PASS；默认四核连续 30/30 完整回归、10/10 持久化复用检查，长期混合压力通过。没有跳过用例、隐藏失败或拿历史结果替代当前验证。
- 完整代码、原始官方测试、扩展测试、性能与可靠性数据、架构/锁序文档、报告 PDF 对应同一交付版本；可由第三方按命令复现。
- 每个 Agent 的变更已合并并经过跨模块审计；无未合入孤立分支、临时 fallback、伪实现、残留测试特判或未说明的性能退化。
- 最终对用户提供简明交付摘要：最终 commit、完成项总数、真实 Gate 状态、30/30 与长时结果、Bonus A/B/C、主要性能数据、复现入口、尚未解决的环境阻塞（如有）。不能把未通过项说成完成。
