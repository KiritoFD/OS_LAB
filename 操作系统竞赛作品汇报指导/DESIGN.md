# DESIGN.md — 操作系统 PJ 竞赛作品汇报准备

## 全局视觉约定（学术风 · 浅色 · 纯排版）

### ① 画布与安全区
- 画布 1280×720，左右安全边距 40px（内容宽 1200px）
- 母版模式：**A3** — 深蓝顶条（高 80px，标题并入顶条，白字），C 区 y=80–660（高 580px ≥ 476px）
- 页眉 A3=80；标题在主标位 y20–70；C 区 y80–660；页脚 y660–700
- 封面 / 目录 / 章节扉页 / 结尾可省略顶条与页脚，其余页严格遵守 A3

### ② 配色方案（蓝白浅灰，宝蓝主导，全篇不换）
- 主蓝 `#1E4FA8`（顶条、编号、强调）；藏蓝 `#0E3F8C`（深底、章节、重点）
- 浅蓝 `#E8EFF8` / `#F0F5FC`（卡片底、表头）；中蓝 `#3D7BD9`（链接、描边、图表第二色）
- 警示红 `#D9534F`（重点/警示，单页 ≤3%）；数据黄 `#FFC107`（金句/核心数字，单页 ≤3%）
- 文本 `#1A2230`（主）/ `#4A5568`（副）/ `#8B97A8`（辅助）
- 线框 `#D6DCE5` / `#E5E7EB`；背景 `#FFFFFF` / `#F7F9FC`
- 配比：蓝族 35–55%，白底 30–55%，浅蓝 0–35%，红+黄 ≤5%，金色 = 0
- 禁：紫粉玫红、橙绿大色块、彩虹渐变、纯黑大底

### ③ 字体系统（≤2 套）
- 中文：思源黑体（主）；思源宋体/Times 仅用于封面英文长标题
- 字号阶梯：封面中文主标 76 / 封面英文长标 52 / 章节大数字 180 / 主标 36 / 卡内标题 26 / 正文 22–24 / 表格 18–20 / KPI 巨数字 96 / 页脚 14
- 正文 ≥22px，卡内标题 ≥24px（学术风硬下限）

### ④ 视觉母题
- 深蓝顶条（A3，全篇内容页统一），顶条左侧小字标识 "OS · PROJECT"
- 页脚左 "操作系统课程 · 竞赛作品汇报准备"，右页码 `NN / 13`
- 卡片统一：淡描边 TC-6（1px `#D6DCE5`，圆角 8），浅底 `#F7F9FC`

### ⑤ 配图清单（纯排版，无位图）
| 文件 | 用途 | 生成方式 | 真实内容 | 使用页 |
| --- | --- | --- | --- | --- |
| 无位图 | 全篇 | 结构化 SVG | 流程链、时间轴、维度矩阵、分层内核示意 | P2–P12 |
- L1 视觉类型统一为「结构化流程/示意 SVG」，不混摄影/插画/3D

## 逐页字段表

### P1 封面
- title: 操作系统 PJ · 竞赛作品汇报准备
- type: cover / role: hero / rhythm: peak
- layout: 学术封面（浅底 + 顶部深蓝细条 + 中央论文式标题 + 底部信息带）
- visual: 纯排版，细线分隔与色块，无位图
- density: 字数约 60 / 图 0 / 留白约 30%
- anti_pattern: 禁止满版深蓝大底；禁止烟花金装饰；禁止人物照
- description: 中文主标 + 英文长标题 "Competition Project Report — Preparation & Evaluation" + 副标（汇报安排 / 作品标准）+ 底部"操作系统课程 · 2026 年 12 月"

### P2 目录
- title: 目录 CONTENTS
- type: catalog / role: supporting / rhythm: valley
- layout: 左侧深蓝栏 + 右侧三条编号条目
- visual: 编号 01/02/03 深蓝方块 + 中文标题 + 一行摘要
- density: 字数约 90 / 图 0 / 留白约 25%
- anti_pattern: 禁止圆球编号；禁止英文比中文抢眼
- description: 01 下周汇报安排（P4–P5）；02 赛程规划：初赛到决赛（P7）；03 什么是好的竞赛作品（P9–P12）

### P3 章节扉页 01
- title: 01 下周汇报安排与表达
- type: section / role: transition / rhythm: transition
- layout: 章节扉页（巨型数字 + 标题 + 子要点）
- visual: 巨型数字 01（180px 藏蓝）+ 3 条子要点
- density: 字数约 75 / 图 0 / 留白约 30%
- anti_pattern: 禁止 PART 字样；禁止与封面雷同
- description: 大数字 01 + 标题 + 子要点：提前准备、每组 5 分钟、讲清做什么/进展/计划

### P4 汇报总览（数据锚点页）
- title: 每组 5 分钟，讲清三件事
- type: content / role: supporting / rhythm: valley
- layout: 数据强调（5e）— 左侧 KPI 巨数字 5 + 右侧三段式
- visual: KPI 巨数字 5（96px）+ 三张淡描边卡
- density: 字数约 200 / 图 0 / 留白约 15%
- anti_pattern: 禁止大留白；禁止三张深蓝实色卡
- description: 5 分钟锚点；做什么（题目/目标）、进展如何（代码/文档）、后续计划（初赛→决赛）三张卡，底部结论条

### P5 三段式详解
- title: 5 分钟怎么分配
- type: content / role: supporting / rhythm: valley
- layout: 流程时间轴（5c）— 三段横向节点串 + 底部强调条
- visual: 三节点流程 SVG（做什么 → 进展如何 → 后续计划）+ 节点卡
- density: 字数约 260 / 图 0（SVG）/ 留白约 12%
- anti_pattern: 禁止等宽空卡；禁止无连接散卡
- description: 做什么=题目与目标（解决什么问题、目标是什么）；进展如何=演示代码与文档（跑得起来、看得明白）；后续计划=从初赛到决赛的路线与分工

### P6 章节扉页 02
- title: 02 赛程规划：从初赛到决赛
- type: section / role: transition / rhythm: transition
- layout: 章节扉页（同 P3 锁定样式）
- visual: 巨型数字 02 + 3 条子要点
- density: 字数约 70 / 图 0 / 留白约 30%
- anti_pattern: 禁止换扉页样式；禁止 PART 字样
- description: 大数字 02 + 标题 + 子要点：明确节点、倒排进度、逐级打磨

### P7 时间轴：初赛到决赛
- title: 后续计划：把节奏排到决赛
- type: content / role: supporting / rhythm: valley
- layout: 流程时间轴（5c）— 四阶段横向时间轴
- visual: 四节点时间轴 SVG（当前准备 → 初赛提交 → 复赛答辩 → 决赛冲刺）
- density: 字数约 240 / 图 0（SVG）/ 留白约 15%
- anti_pattern: 禁止节点重叠；禁止无动作要点
- description: 四阶段，每阶段一句动作要点 + 输出物（代码可跑、文档齐、演示清晰、答辩打磨）

### P8 章节扉页 03
- title: 03 什么是好的竞赛作品
- type: section / role: transition / rhythm: transition
- layout: 章节扉页（同 P3 锁定样式）
- visual: 巨型数字 03 + 3 条子要点
- density: 字数约 75 / 图 0 / 留白约 30%
- anti_pattern: 禁止换扉页样式；禁止 PART 字样
- description: 大数字 03 + 标题 + 子要点：今天同学提问引出，从深/新/质量好三个维度回答

### P9 三维度总览
- title: 好作品，从三个维度看
- type: content / role: supporting / rhythm: valley
- layout: 三栏并列（5b）— 三张同款淡描边卡，一张凸显
- visual: 深 / 新 / 质量好 三张卡 + 顶部引导条
- density: 字数约 270 / 图 0 / 留白约 12%
- anti_pattern: 禁止多张深蓝实色卡；禁止散碎无连接
- description: 深=做扎实、新=有突破、质量好=可维护；三卡并列，底部共享结论条"三者不必全占，但至少要在一个维度站得住"

### P10 维度一 · 深
- title: 维度一 · 追求"深"
- type: content / role: supporting / rhythm: valley
- layout: 综合复杂（5i）— 左侧分层内核 SVG + 右侧三段详述
- visual: 分层内核结构 SVG（应用/系统调用/核心模块/引导）+ 三要点卡
- density: 字数约 250 / 图 0（SVG）/ 留白约 12%
- anti_pattern: 禁止只有口号无实例；禁止空卡
- description: 较完整内核（核心模块完整：进程/内存/文件系统/中断）；在典型指令集如 RISC-V 开发板跑起来；用 oscomp 等测试工具验证

### P11 维度二 · 新
- title: 维度二 · 追求"新"
- type: content / role: supporting / rhythm: valley
- layout: 关键词矩阵 + 证据条（5h）— 左侧主张 + 右侧 OSDI '26 真实议题
- visual: 主张卡 + OSDI '26 真实论文列表（证据条）+ 链接
- density: 字数约 250 / 图 0 / 留白约 12%
- anti_pattern: 禁止杜撰论文；禁止堆砌无解读的标题列表
- description: 某一方面性能突破或解决关键场景问题；引用 OSDI '26 真实议题（Strata 长上下文 KV 缓存 5×、ECHO 稀疏注意力卸载 2.1×、DirectKV 零拷贝卸载、LMetric 调度）作为参照，每条一句解读 + 链接

### P12 维度三 · 质量好
- title: 维度三 · 质量好
- type: content / role: supporting / rhythm: valley
- layout: 2×2 关键词矩阵（5h）+ 底部结论条
- visual: 文档 / 代码清晰 / 可维护性 / AI 边界明确 四象限 + 结论条
- density: 字数约 250 / 图 0 / 留白约 12%
- anti_pattern: 禁止四张等宽等高空卡；禁止每卡各压结论条
- description: 文档完整（能复现）、代码清晰（能读懂）、可维护性好（能接续）、AI 使用边界明确（哪些自己写、哪些借助工具、如何验证）

### P13 结尾 / 感谢页
- title: 把作品做到"深、新、稳"
- type: ending / role: hero / rhythm: peak
- layout: 收束金句 + 落款（延续封面体系）
- visual: 大字金句 + 三条行动提示 + OSDI 链接
- density: 字数约 100 / 图 0 / 留白约 35%
- anti_pattern: 禁止只写"谢谢"占满页；禁止烟花金装饰
- description: 金句收束 + 三个行动（定题目与目标、亮代码与文档、排初赛到决赛计划）+ OSDI '26 参考链接
