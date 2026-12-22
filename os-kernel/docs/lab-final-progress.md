# Lab Final 完成记录

## 目标与验收

依据课程页面 <https://osh2025.fducslg.com/lab/lab-final> 完成 File Descriptor、Fork/Exec、Shell、Console、Pipe、Memory Management 和 Mmap。自选 Bonus 为可选项。最终验收以当前源码构建成功，并在 QEMU Final 回归中启动 Shell、通过 `usertests` 与 `mmaptest`、验证文件系统命令/重定向、Console 编辑与 EOF、设备文件读写为准。

## 过程记录

### 步骤 0：获取要求并盘点工作区（2026-12-22）

- 已读取课程页面并整理上述验收范围。
- 仓库既有文档记录过 Final 回归成功，但本次会基于当前 checkout 重新执行，不能将历史日志当作本次验证结果。
- 工作区在开始时存在多项未提交改动，尤其是 Lab6 源码、报告和测试；本任务不覆盖、不混入这些既有改动。
- 本步骤状态：要求盘点完成，源码审计与当前构建/回归待验证。

## 验证记录

| 时间 | 检查 | 结果 |
|---|---|---|
| 2026-12-22 | 课程 rubric 与 Git 工作区盘点 | 已完成；当前执行结果待补 |

## 后续步骤

1. 审计 Final 对应实现和已有验证入口。
2. 在当前源码上运行构建及串行 Final 回归；修复失败项并记录证据。
3. 完成后更新此文档和 `.agent_goal.md`，每个已验证阶段单独提交。
