#!/usr/bin/env python3
"""Generate the explanatory figures used by the Lab5 report."""

from __future__ import annotations

import re
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib import font_manager
from matplotlib.patches import FancyArrowPatch, FancyBboxPatch


ROOT = Path(__file__).resolve().parent
ASSETS = ROOT / "assets"
LOG = ROOT / "logs" / "lab5-cache-test.log"
FONT = Path("/mnt/c/Windows/Fonts/NotoSansSC-VF.ttf")

if FONT.exists():
    font_manager.fontManager.addfont(FONT)
    family = font_manager.FontProperties(fname=FONT).get_name()
    plt.rcParams["font.family"] = family
else:
    plt.rcParams["font.family"] = "DejaVu Sans"
plt.rcParams["axes.unicode_minus"] = False


def box(ax, x, y, width, height, title, body, color):
    patch = FancyBboxPatch(
        (x, y),
        width,
        height,
        boxstyle="round,pad=0.02,rounding_size=0.035",
        linewidth=1.4,
        edgecolor=color,
        facecolor=f"{color}18",
    )
    ax.add_patch(patch)
    ax.text(
        x + width / 2,
        y + height * 0.68,
        title,
        ha="center",
        va="center",
        fontsize=13,
        fontweight="bold",
        color="#162033",
    )
    ax.text(
        x + width / 2,
        y + height * 0.30,
        body,
        ha="center",
        va="center",
        fontsize=9.5,
        color="#465166",
        linespacing=1.35,
    )


def arrow(ax, start, end, color="#64748B", style="-|>", width=1.7):
    ax.add_patch(
        FancyArrowPatch(
            start,
            end,
            arrowstyle=style,
            mutation_scale=13,
            linewidth=width,
            color=color,
            shrinkA=3,
            shrinkB=3,
        )
    )


def transaction_flow():
    fig, ax = plt.subplots(figsize=(14, 8.2))
    ax.set_xlim(0, 14)
    ax.set_ylim(0, 8.2)
    ax.axis("off")

    ax.text(
        0.55,
        7.55,
        "Lab5 事务生命周期与崩溃恢复窗口",
        fontsize=20,
        fontweight="bold",
        color="#14213D",
    )
    ax.text(
        0.55,
        7.15,
        "写入顺序：redo data → commit header → home blocks → clear header",
        fontsize=11.5,
        color="#526077",
    )

    box(ax, 0.55, 4.9, 2.15, 1.35, "begin_op", "分配 CacheOp\noutstanding++", "#2563EB")
    box(ax, 3.05, 4.9, 2.35, 1.35, "acquire + sync", "同块重复 sync\n更新同一快照", "#0F766E")
    box(ax, 5.75, 4.9, 1.85, 1.35, "end_op", "committed=true\n按版本排序", "#7C3AED")
    box(ax, 7.95, 4.9, 2.05, 1.35, "写日志数据", "非 obsolete 块\n写入 redo area", "#C2410C")
    box(ax, 10.35, 4.9, 1.65, 1.35, "写日志头", "发布 num_blocks\n与目标块号", "#BE123C")
    box(ax, 12.35, 4.9, 1.2, 1.35, "写回原址", "覆盖 home\nblocks", "#0369A1")

    for start, end in [
        ((2.70, 5.575), (3.05, 5.575)),
        ((5.40, 5.575), (5.75, 5.575)),
        ((7.60, 5.575), (7.95, 5.575)),
        ((10.00, 5.575), (10.35, 5.575)),
        ((12.00, 5.575), (12.35, 5.575)),
    ]:
        arrow(ax, start, end)

    arrow(ax, (13.45, 4.9), (13.45, 3.75), color="#0369A1")
    arrow(ax, (13.45, 3.55), (1.65, 3.55), color="#0369A1")
    arrow(ax, (1.65, 3.55), (1.65, 4.9), color="#0369A1")
    ax.text(7.55, 3.72, "清空日志头，释放快照并 signal_done", ha="center", fontsize=10.5, color="#0369A1")

    ax.add_patch(
        FancyBboxPatch(
            (1.25, 1.15),
            5.15,
            1.55,
            boxstyle="round,pad=0.03,rounding_size=0.04",
            linewidth=1.2,
            edgecolor="#D97706",
            facecolor="#FFF7E6",
        )
    )
    ax.text(3.83, 2.34, "提交前崩溃", ha="center", fontsize=13, fontweight="bold", color="#92400E")
    ax.text(
        3.83,
        1.73,
        "日志头仍为 0：恢复时放弃本批修改\n允许丢失尚未提交的整批事务",
        ha="center",
        va="center",
        fontsize=10,
        color="#6B4F2A",
        linespacing=1.45,
    )

    ax.add_patch(
        FancyBboxPatch(
            (7.55, 1.15),
            5.2,
            1.55,
            boxstyle="round,pad=0.03,rounding_size=0.04",
            linewidth=1.2,
            edgecolor="#059669",
            facecolor="#ECFDF5",
        )
    )
    ax.text(10.15, 2.34, "日志头已发布后崩溃", ha="center", fontsize=13, fontweight="bold", color="#047857")
    ax.text(
        10.15,
        1.73,
        "恢复时重放全部目标块\n重复恢复仍保持同一最终状态",
        ha="center",
        va="center",
        fontsize=10,
        color="#315F50",
        linespacing=1.45,
    )

    ax.plot([7.0, 7.0], [0.8, 6.75], linestyle=(0, (4, 4)), color="#CBD5E1", linewidth=1.2)
    fig.tight_layout()
    fig.savefig(ASSETS / "lab5-transaction-flow.png", dpi=180, bbox_inches="tight")
    plt.close(fig)


def cache_lifecycle():
    fig, ax = plt.subplots(figsize=(13.5, 7.3))
    ax.set_xlim(0, 13.5)
    ax.set_ylim(0, 7.3)
    ax.axis("off")

    ax.text(
        0.55,
        6.75,
        "Lab5 块缓存所有权与 LRU 生命周期",
        fontsize=20,
        fontweight="bold",
        color="#14213D",
    )
    ax.text(
        0.55,
        6.35,
        "只有 clean、pinned=false、users=0 的 LRU 块可以被淘汰",
        fontsize=11.5,
        color="#526077",
    )

    box(ax, 0.55, 4.05, 2.45, 1.45, "缓存未命中", "哈希查找失败\n必要时淘汰 LRU", "#DC2626")
    box(ax, 3.45, 4.05, 2.65, 1.45, "占用引用", "users++\n再释放全局锁", "#2563EB")
    box(ax, 6.55, 4.05, 2.65, 1.45, "等待睡眠锁", "unalertable wait\n防止对象被回收", "#7C3AED")
    box(ax, 9.65, 4.05, 3.25, 1.45, "返回给调用者", "valid=false 时 device_read\n调用者独占 Block", "#0F766E")

    for start, end in [
        ((3.00, 4.775), (3.45, 4.775)),
        ((6.10, 4.775), (6.55, 4.775)),
        ((9.20, 4.775), (9.65, 4.775)),
    ]:
        arrow(ax, start, end)

    box(ax, 4.2, 1.45, 2.55, 1.35, "sync(ctx, block)", "首次 sync 建快照\n重复 sync 吸收中间值", "#C2410C")
    box(ax, 7.25, 1.45, 2.45, 1.35, "release", "acquired=false\n释放锁后 users--", "#0369A1")
    box(ax, 10.2, 1.45, 2.65, 1.35, "回到 MRU", "下次访问前移\n可在安全时被淘汰", "#059669")

    arrow(ax, (11.2, 4.05), (5.45, 2.80), color="#0F766E")
    arrow(ax, (6.75, 2.125), (7.25, 2.125), color="#64748B")
    arrow(ax, (9.70, 2.125), (10.20, 2.125), color="#64748B")

    ax.text(
        4.7,
        0.75,
        "淘汰不变量：链表顺序提供 LRU 候选，acquired/users/pinned 共同保护正在读、等待或提交中的块。",
        ha="center",
        fontsize=10.5,
        color="#334155",
    )

    fig.tight_layout()
    fig.savefig(ASSETS / "lab5-cache-lifecycle.png", dpi=180, bbox_inches="tight")
    plt.close(fig)


def throughput_chart():
    text = LOG.read_text(encoding="utf-8", errors="replace")
    values = [float(value) for value in re.findall(r"throughput = ([0-9.]+) txn/s", text)]
    if not values:
        raise SystemExit(f"No throughput samples found in {LOG}")

    fig, ax = plt.subplots(figsize=(10.5, 4.2))
    xs = list(range(1, len(values) + 1))
    ax.plot(xs, values, color="#2563EB", linewidth=1.8, marker="o", markersize=3.2)
    average = sum(values) / len(values)
    ax.axhline(average, color="#C2410C", linestyle="--", linewidth=1.2, label=f"平均 {average:,.0f} txn/s")
    ax.fill_between(xs, values, average, color="#DBEAFE", alpha=0.45)
    ax.set_title("Lab5 `banker` 用例 30 次事务吞吐", fontsize=15, fontweight="bold", loc="left")
    ax.set_xlabel("采样序号")
    ax.set_ylabel("txn/s")
    ax.set_xticks(range(0, len(values) + 1, 5))
    ax.grid(axis="y", linestyle=":", color="#CBD5E1")
    ax.legend(frameon=False, loc="lower right")
    ax.spines[["top", "right"]].set_visible(False)
    fig.tight_layout()
    fig.savefig(ASSETS / "lab5-throughput.png", dpi=180, bbox_inches="tight")
    plt.close(fig)


def main():
    ASSETS.mkdir(parents=True, exist_ok=True)
    transaction_flow()
    cache_lifecycle()
    throughput_chart()


if __name__ == "__main__":
    main()
