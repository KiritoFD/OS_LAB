# Final 实验回归脚本（过程性资料）

通过 pty 驱动 QEMU 串口、按提示符注入命令并自动判定的回归工具。所有脚本
从 `kernel/build` 目录运行（依赖其中的 `src/kernel8.elf` 与 `boot/sd.img`），
**必须串行执行**——QEMU 对 raw 镜像加写锁，并行实例会静默启动失败污染结论。

## 脚本

- `qser.py N` — 单机完整验证：等待 boot 提示符后注入
  `echo / mkdir / echo>重定向 / cat / ls -d / 两级管道 / ls`，随后运行
  `usertests` 与 `mmaptest`，逐项判定并输出 `SERIAL RUN N: ALL PASS / FAILURES`。
  （最终版验证脚本，报告 §3.2 的输出即来自它。）
- `qstab.py` — 早期多命令稳定性脚本（逻辑与 qser 相似）。
- `qtests.py` — 只跑 `usertests` + `mmaptest`。
- `qp.py` — 最小连通性脚本（3 次 echo + ls）。

## 用法

```bash
cd kernel/build
python3 ../report/tools/qser.py 1     # 跑一轮，看最后一行是否 ALL PASS
```

## 排查结论时用到的手段

- `qemu-system-aarch64 -s`（gdbstub）+ `gdb-multiarch -batch`：附加后
  `thread apply all bt` / 打印 `cons`、`sched_lock.locked`、
  `proc_registry[]`、`cpus[i].work`，用于定位死锁与状态损坏。
- 多次盲跑 + 每次冷启动是发现"启动顺序竞争"类问题的关键——单次运行
  几乎必然落在幸运分支。
