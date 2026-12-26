#!/usr/bin/env python3
"""Run deterministic WAL crash cuts against independent raw images."""
import argparse
import hashlib
import json
import os
import pty
import re
import select
import shutil
import signal
import subprocess
import sys
import time
import tty
from pathlib import Path


CUT_MARKER = re.compile(rb"G06_(?:RENAME_)?CRASH_CUT ordinal=(\d+) block=(\d+)")
RECOVER_STATE = re.compile(
    r"G06_(?:RENAME_)?RECOVER (?:state|result)=(OLD|NEW)"
)
ROOT = Path(__file__).resolve().parents[2]
OP_MAX_NUM_BLOCKS = int(re.search(
    r"(?m)^#define OP_MAX_NUM_BLOCKS (\d+)$",
    (ROOT / "src/fs/cache.h").read_text(encoding="utf-8"),
).group(1))


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


class Guest:
    def __init__(self, qemu, build, image, cpus):
        master, slave = pty.openpty()
        tty.setraw(master)
        self.master = master
        self.proc = subprocess.Popen(
            [qemu, "-machine", "virt,gic-version=3", "-cpu", "cortex-a72",
             "-smp", str(cpus), "-m", "4096", "-display", "none",
             "-monitor", "none", "-serial", "stdio",
             "-global", "virtio-mmio.force-legacy=false", "-drive",
             f"file={image},if=none,format=raw,id=d0", "-device",
             "virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0", "-kernel",
             "src/kernel8.elf"],
            cwd=build,
            stdin=slave,
            stdout=slave,
            stderr=subprocess.PIPE,
            close_fds=True,
            start_new_session=True,
        )
        os.close(slave)
        self.output = bytearray()

    def pump(self, seconds, marker=None, offset=0):
        def found_marker():
            if marker is None:
                return True
            markers = marker if isinstance(marker, tuple) else (marker,)
            return any(item in self.output[offset:] for item in markers)

        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            if found_marker():
                return True
            if self.proc.poll() is not None:
                self.drain(0.1)
                return found_marker()
            ready, _, _ = select.select([self.master], [], [], 0.1)
            if ready:
                try:
                    data = os.read(self.master, 65536)
                except OSError:
                    return found_marker()
                if not data:
                    return found_marker()
                self.output.extend(data)
        return found_marker()

    def drain(self, seconds):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                break
            ready, _, _ = select.select([self.master], [], [], 0.05)
            if not ready:
                continue
            data = os.read(self.master, 65536)
            if not data:
                break
            self.output.extend(data)

    def send(self, command, marker=b"$ ", timeout=90):
        start = len(self.output)
        os.write(self.master, command)
        if not self.pump(timeout, marker, start):
            raise RuntimeError(f"timeout after {command!r}")
        return bytes(self.output[start:])

    def kill(self):
        if self.proc.poll() is None:
            os.killpg(self.proc.pid, signal.SIGKILL)
        stderr = self.proc.communicate(timeout=10)[1]
        os.close(self.master)
        return stderr


def launch(qemu, build, image, cpus):
    guest = Guest(qemu, build, image, cpus)
    if not guest.pump(180, b"$ "):
        stderr = guest.kill()
        raise RuntimeError("guest did not reach shell: " +
                           stderr.decode(errors="replace"))
    return guest


def check_safe(data):
    text = data.decode(errors="replace")
    if re.search(r"\b(?:PANIC|ASSERT(?:ION)?|PROC CORRUPTION)\b", text,
                 re.IGNORECASE):
        raise RuntimeError("fatal guest output before/after cut")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--cuts", type=int, default=12)
    parser.add_argument("--cpus", type=int, choices=(1, 2, 4), default=1)
    parser.add_argument("--operation", choices=("write", "rename", "rename-file",
                                                  "rename-indirect", "rename-empty",
                                                  "namespace-create", "namespace-unlink",
                                                  "namespace-link", "namespace-truncate"),
                        default="write")
    parser.add_argument("--qemu", default=os.environ.get(
        "QEMU_SYSTEM_AARCH64", "qemu-system-aarch64"))
    args = parser.parse_args()
    if args.cuts < 1:
        raise SystemExit("--cuts must be positive")
    args.build = args.build.resolve()
    args.output_dir = args.output_dir.resolve()
    image = args.build / "boot" / "sd.img"
    kernel = args.build / "src" / "kernel8.elf"
    if not image.is_file() or not kernel.is_file():
        raise SystemExit("build image/kernel is missing")
    args.output_dir.mkdir(parents=True, exist_ok=True)
    results = []
    for cut in range(1, args.cuts + 1):
        cut_image = args.output_dir / f"cut-{cut:02d}.img"
        shutil.copyfile(image, cut_image)
        record = {"cut": cut, "operation": args.operation,
                  "image_sha256_before": sha256(cut_image)}
        guest = launch(args.qemu, args.build, cut_image, args.cpus)
        try:
            start = len(guest.output)
            rename = args.operation.startswith("rename")
            namespace = args.operation.startswith("namespace-")
            namespace_op = args.operation.removeprefix("namespace-")
            cut_command = ("rename-file-cut" if args.operation == "rename-file" else
                           "rename-indirect-cut" if args.operation == "rename-indirect" else
                           "rename-empty-cut" if args.operation == "rename-empty" else
                           "rename-cut" if rename else
                           f"namespace-cut {namespace_op}" if namespace else
                           "crash-cut")
            # The cache checkpoint hook emits a generic WAL marker; the
            # operation-specific command and NOT_REACHED marker are tracked
            # separately below.
            marker = b"G06_CRASH_CUT ordinal="
            not_reached = (b"G06_RENAME_CUT_NOT_REACHED" if rename else
                           b"G06_NAMESPACE_CUT_NOT_REACHED" if namespace
                           else b"G06_CRASH_CUT_NOT_REACHED")
            command = f"crashtest {cut_command} {cut}\n"
            os.write(guest.master, command.encode())
            event_seen = guest.pump(120, (marker, not_reached), start)
            transcript = bytes(guest.output[start:])
            if not event_seen:
                (args.output_dir / f"cut-{cut:02d}-command.log").write_bytes(
                    transcript
                )
                raise RuntimeError(
                    "crash-cut command did not reach a cut marker: " +
                    transcript.decode(errors="replace")[-4000:]
                )
            if not_reached in transcript:
                if not guest.pump(5, b"$ ", start):
                    transcript = bytes(guest.output[start:])
                    (args.output_dir / f"cut-{cut:02d}-command.log").write_bytes(
                        transcript
                    )
                    raise RuntimeError("completed crash-cut command did not return to the shell")
                transcript = bytes(guest.output[start:])
                (args.output_dir / f"cut-{cut:02d}-command.log").write_bytes(
                    transcript
                )
                pattern = (rb"G06_RENAME_CUT_NOT_REACHED cut=(\d+) result=(-?\d+)"
                           if rename else
                           rb"G06_NAMESPACE_CUT_NOT_REACHED operation=\w+ cut=(\d+) result=(-?\d+)"
                           if namespace else
                           rb"G06_CRASH_CUT_NOT_REACHED cut=(\d+) written=(-?\d+)")
                match = re.search(pattern, transcript)
                expected_value = 0 if rename or namespace else 2048
                if (match is None or int(match.group(1)) != cut or
                        int(match.group(2)) != expected_value):
                    raise RuntimeError(
                        "operation did not finish successfully after the last WAL cut: " +
                        transcript.decode(errors="replace")[-2000:]
                    )
                record["reached"] = False
                record["output"] = transcript.decode(errors="replace")
                guest.kill()
                results.append(record)
                cut_image.unlink()
                break
            guest.drain(0.5)
            transcript = bytes(guest.output[start:])
            match = CUT_MARKER.search(transcript)
            if match is None:
                record["reached"] = False
                record["output"] = transcript.decode(errors="replace")
                guest.kill()
                cut_image.unlink()
                results.append(record)
                break
            record["reached"] = True
            record["ordinal"] = int(match.group(1))
            record["block"] = int(match.group(2))
            if record["ordinal"] != cut:
                raise RuntimeError(
                    f"requested WAL cut {cut}, observed ordinal {record['ordinal']}"
                )
            guest.kill()
            subprocess.run(["sync", "-f", str(cut_image)], check=True)
        except Exception:
            guest.kill()
            raise

        recovery = launch(args.qemu, args.build, cut_image, args.cpus)
        try:
            if args.operation == "rename-empty":
                recovery_command = b"crashtest rename-empty-recover\n"
            elif namespace:
                recovery_command = f"crashtest namespace-recover {namespace_op}\n".encode()
            elif args.operation == "rename-file":
                recovery_command = b"crashtest rename-file-recover\n"
            elif rename:
                recovery_command = b"crashtest rename-recover\n"
            else:
                recovery_command = b"crashtest crash-recover\n"
            recovery_marker = (b"G06_RENAME_POST_RECOVERY: OK" if rename
                               else b"G06_POST_RECOVERY: OK")
            try:
                out = recovery.send(recovery_command, recovery_marker, 120)
            except Exception as exc:
                (args.output_dir / f"cut-{cut:02d}-recovery-fail.log").write_bytes(
                    recovery.output
                )
                raise RuntimeError(
                    f"recovery failed at {args.operation} cut {cut}: {exc}\n" +
                    recovery.output[-4000:].decode(errors="replace")
                ) from exc
            out += recovery.send(b"echo $?\n", b"$ ", 30)
            check_safe(out)
            record["recovery"] = out.decode(errors="replace")
        finally:
            recovery.kill()

        post = launch(args.qemu, args.build, cut_image, args.cpus)
        try:
            post_command = (b"crashtest crash-postcheck\n" if namespace else
                            b"crashtest rename-postcheck\n" if rename
                            else b"crashtest crash-postcheck\n")
            post_marker = (b"G06_RENAME_POSTCHECK: OK" if rename
                           else b"G06_POSTCHECK: OK")
            try:
                out = post.send(post_command, post_marker, 90)
            except Exception as exc:
                (args.output_dir / f"cut-{cut:02d}-postcheck-fail.log").write_bytes(
                    post.output
                )
                raise RuntimeError(
                    f"postcheck failed at {args.operation} cut {cut}: {exc}\n" +
                    post.output[-4000:].decode(errors="replace")
                ) from exc
            out += post.send(b"echo $?\n", b"$ ", 30)
            check_safe(out)
            record["postcheck"] = out.decode(errors="replace")
        finally:
            post.kill()
        record["image_sha256_after"] = sha256(cut_image)
        (args.output_dir / f"cut-{cut:02d}.log").write_text(
            json.dumps(record, indent=2) + "\n", encoding="utf-8")
        results.append(record)
        cut_image.unlink()

    (args.output_dir / "summary.json").write_text(
        json.dumps({"operation": args.operation, "cuts": results,
                    "cpus": args.cpus}, indent=2) + "\n",
        encoding="utf-8",
    )
    reached = [record for record in results if record.get("reached")]
    rename = args.operation.startswith("rename")
    marker_name = "G06_RENAME_CRASH_CUTS" if rename else "G06_CRASH_CUTS"
    if rename:
        not_reached = [record for record in results if not record.get("reached")]
        if (len(not_reached) != 1 or
                not_reached[0]["cut"] != len(reached) + 1 or
                [record["ordinal"] for record in reached] !=
                list(range(1, len(reached) + 1))):
            raise RuntimeError("rename crash-cut ordinal sequence is incomplete")
        write_count = len(reached)
        if write_count < 4 or (write_count - 2) % 2 != 0:
            raise RuntimeError(f"rename WAL write count is not a checkpoint sequence: {write_count}")
        distinct = (write_count - 2) // 2
        by_ordinal = {record["ordinal"]: record["block"] for record in reached}
        log_blocks = [by_ordinal[i] for i in range(1, distinct + 1)]
        commit_header = by_ordinal[distinct + 1]
        home_blocks = [by_ordinal[i] for i in range(distinct + 2,
                                                    2 * distinct + 2)]
        clean_header = by_ordinal[2 * distinct + 2]
        if (len(set(log_blocks)) != distinct or
                len(set(home_blocks)) != distinct or
                set(log_blocks) & set(home_blocks) or
                commit_header in set(log_blocks) | set(home_blocks) or
                clean_header != commit_header):
            raise RuntimeError("rename WAL block sequence did not match redo/checkpoint layout")
        if distinct > OP_MAX_NUM_BLOCKS:
            raise RuntimeError(
                f"rename transaction exceeds OP_MAX_NUM_BLOCKS: {distinct}"
            )
        for record in reached:
            match = RECOVER_STATE.search(record["recovery"])
            expected = "OLD" if record["ordinal"] <= distinct else "NEW"
            if match is None or match.group(1) != expected:
                raise RuntimeError(
                    f"rename cut {record['ordinal']} recovered {match.group(1) if match else 'NO_STATE'}, expected {expected}"
                )
        budget = {
            "operation": args.operation,
            "cut_writes_reached": write_count,
            "distinct_home_blocks": distinct,
            "op_max_num_blocks": OP_MAX_NUM_BLOCKS,
            "commit_header_block": commit_header,
            "clean_header_block": clean_header,
        }
        (args.output_dir / "rename-budget.json").write_text(
            json.dumps(budget, indent=2) + "\n", encoding="utf-8"
        )
        print(f"{marker_name}: PASS reached={len(reached)} atomic_states=OLD/NEW "
              f"distinct_home_blocks={distinct} budget={OP_MAX_NUM_BLOCKS}")
        return
    if args.operation.startswith("namespace-"):
        not_reached = [record for record in results if not record.get("reached")]
        if (len(not_reached) != 1 or
                not_reached[0]["cut"] != len(reached) + 1 or
                [record["ordinal"] for record in reached] !=
                list(range(1, len(reached) + 1))):
            raise RuntimeError("namespace crash-cut ordinal sequence is incomplete")
        writes = len(reached)
        if writes < 4 or (writes - 2) % 2:
            raise RuntimeError(f"namespace WAL write count is invalid: {writes}")
        distinct = (writes - 2) // 2
        by_ordinal = {record["ordinal"]: record["block"] for record in reached}
        log_blocks = [by_ordinal[i] for i in range(1, distinct + 1)]
        commit_header = by_ordinal[distinct + 1]
        home_blocks = [by_ordinal[i] for i in range(distinct + 2, 2 * distinct + 2)]
        clean_header = by_ordinal[2 * distinct + 2]
        if (len(set(log_blocks)) != distinct or len(set(home_blocks)) != distinct or
                set(log_blocks) & set(home_blocks) or
                commit_header in set(log_blocks) | set(home_blocks) or
                clean_header != commit_header or distinct > OP_MAX_NUM_BLOCKS):
            raise RuntimeError("namespace WAL block sequence/budget is invalid")
        for record in reached:
            match = RECOVER_STATE.search(record["recovery"])
            expected = "OLD" if record["ordinal"] <= distinct else "NEW"
            if match is None or match.group(1) != expected:
                raise RuntimeError(
                    f"{args.operation} cut {record['ordinal']} recovered "
                    f"{match.group(1) if match else 'NO_STATE'}, expected {expected}"
                )
        budget = {"operation": args.operation, "cut_writes_reached": writes,
                  "distinct_home_blocks": distinct,
                  "op_max_num_blocks": OP_MAX_NUM_BLOCKS}
        (args.output_dir / "namespace-budget.json").write_text(
            json.dumps(budget, indent=2) + "\n", encoding="utf-8")
        print(f"G06_NAMESPACE_CRASH_CUTS: PASS operation={args.operation} "
              f"reached={len(reached)} atomic_states=OLD/NEW "
              f"distinct_home_blocks={distinct} budget={OP_MAX_NUM_BLOCKS}")
        return
    print(f"{marker_name}: PASS reached={len(reached)}")


if __name__ == "__main__":
    main()
