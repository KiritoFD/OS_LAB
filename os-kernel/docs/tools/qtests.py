#!/usr/bin/env python3
"""Run the kernel's user/mmap/shell regression tests in QEMU.

Exit non-zero on launch errors, timeouts, guest crashes, or failed test output.
Set QEMU_SYSTEM_AARCH64 to select a locally built emulator.
"""
from pathlib import Path
import os
import pty
import re
import select
import shutil
import subprocess
import sys
import tempfile
import time
import tty

from qtest_protocol import (
    fatal_lines,
    image_digest,
    verify_private_image,
    require_guest_status,
    require_guest_success,
    require_safe_transcript,
)

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD = os.environ.get("OS_BUILD", os.path.join(ROOT, "build"))
QEMU = os.environ.get("QEMU_SYSTEM_AARCH64", "qemu-system-aarch64")
COMMAND_TIMEOUT = float(os.environ.get("QTEST_COMMAND_TIMEOUT", "150"))
BOOT_TIMEOUT = float(os.environ.get("QTEST_BOOT_TIMEOUT", "180"))
DEBUG_LOG = os.environ.get("QTEST_DEBUG_LOG")
if DEBUG_LOG and not os.path.isabs(DEBUG_LOG):
    # QEMU runs with cwd=BUILD, so a relative -D path must be rooted here.
    DEBUG_LOG = os.path.join(ROOT, DEBUG_LOG)
GUEST_LOG = os.environ.get("QTEST_GUEST_LOG")
CHAR_DELAY = float(os.environ.get("QTEST_CHAR_DELAY", "0"))
CPUS = int(os.environ.get("QTEST_CPUS", "4"))
PERSISTENT = os.environ.get("QTEST_PERSISTENT", "0") == "1"
EXTENSIONS = os.environ.get("QTEST_EXTENSIONS", "1") == "1"
FAULT_INJECTION = os.environ.get("QTEST_FAULT_INJECTION", "0") == "1"
PROC_TESTS = os.environ.get("QTEST_PROC_TESTS", "0") == "1"
NO_PRESSURE = os.environ.get("QTEST_DISABLE_PRESSURE", "1") == "1"
REQUIRE_RMDIR = os.environ.get("QTEST_REQUIRE_RMDIR", "1") == "1"
PERSISTENT_RUN = int(os.environ.get("QTEST_PERSISTENT_RUN", "0"))
IMAGE = os.environ.get("QTEST_IMAGE", os.path.join(BUILD, "boot", "sd.img"))
OWN_IMAGE = "QTEST_PRIVATE_IMAGE" not in os.environ
if CPUS not in (1, 2, 4):
    raise SystemExit("QTEST_CPUS must be 1, 2, or 4")
if not os.path.isabs(IMAGE):
    IMAGE = os.path.join(ROOT, IMAGE)
if not os.path.isfile(IMAGE):
    raise SystemExit(f"bootable image does not exist: {IMAGE}")
SOURCE = Path(IMAGE)
SOURCE_HASH = image_digest(SOURCE)
if PERSISTENT and (OWN_IMAGE or not EXTENSIONS):
    raise SystemExit("persistent tests require a runner-managed extended image")
if OWN_IMAGE:
    fd, private_image = tempfile.mkstemp(prefix="qtest-", suffix=".img",
                                         dir=BUILD)
    os.close(fd)
    try:
        shutil.copyfile(SOURCE, private_image)
        verify_private_image(SOURCE, Path(private_image), SOURCE_HASH)
    except BaseException:
        os.unlink(private_image)
        raise
    IMAGE = private_image
else:
    IMAGE = os.environ["QTEST_PRIVATE_IMAGE"]
    verify_private_image(SOURCE, Path(IMAGE), os.environ["QTEST_START_HASH"])

FAMILIES = {
    "abi": ("abi-layout", "stats-proc-snapshot"),
    "fd": ("fd-dup-offset", "fd-flags-closed", "fd-limit-recovery",
           "fd-append-shared-status", "fd-ofd-shared-flags",
           "fd-exhaustion-rollback"),
    "path": ("path-dirfd", "path-dot-parent",
             "path-invalid-empty-and-trailing-slash"),
    "io": ("io-zero-length", "io-pread-pwrite-offset",
           "io-lazy-vector-pipe"),
    "pipe": ("pipe-nonblock-empty", "pipe-nonblock-full", "pipe-epipe",
             "pipe-small-nonblock-atomic", "pipe-buffered-eof",
             "pipe-invalid-flags", "pipe-atomic-small"),
    "vm": ("vm-anonymous-cow",),
    "proc": ("proc-wait-status",),
    "exec": ("exec-argv-env-cloexec", "exec-failure-preserves-fd"),
    "course": ("course-exec-exit-status",),
    "fs": ("fs-unlink-open", "fs-truncate-zero-growth",
           "fs-shared-truncate-coherence", "fs-truncate-whole-page-fault",
           "fs-shared-fsync-inode",
           "fs-shared-fsync-enospc"),
    "poll": ("poll-pipe-ready", "poll-pipe-hup", "poll-invalid-fd",
             "ioctl-console-winsize"),
    "tools": ("tools-commands",),
    "pressure": ("pressure-resources-1000",),
    "oom": ("oom-pipe2-rollback", "oom-fork-rollback",
            "oom-exec-preserves-process", "oom-cache-object-reclaim",
            "oom-shared-page-cleanup"),
}

master, slave = pty.openpty()
tty.setraw(master)
cmd = [
    QEMU,
    "-machine", "virt,gic-version=3",
    "-cpu", "cortex-a72",
    "-smp", str(CPUS),
    "-m", "4096",
    "-display", "none",
    "-monitor", "none",
    "-serial", "stdio",
    "-global", "virtio-mmio.force-legacy=false",
    "-drive", "file=" + IMAGE.replace("\\", "/") + ",if=none,format=raw,id=d0",
    "-device", "virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0",
    "-kernel", "src/kernel8.elf",
]
if DEBUG_LOG:
    cmd.extend(["-d", "int", "-D", DEBUG_LOG])
try:
    proc = subprocess.Popen(
        cmd, cwd=BUILD, stdin=slave, stdout=slave, stderr=subprocess.PIPE,
        close_fds=True,
    )
except BaseException:
    os.close(master)
    os.close(slave)
    if OWN_IMAGE:
        os.unlink(IMAGE)
    raise
os.close(slave)
buf = bytearray()


def pump(seconds, stop=None, offset=0):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            drain(0.05)
            return False
        ready, _, _ = select.select([master], [], [], 0.1)
        if ready:
            try:
                data = os.read(master, 4096)
            except OSError:
                return False
            if not data:
                return False
            buf.extend(data)
            if stop is not None and stop in buf[offset:]:
                return True
    return True


def drain(seconds):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        ready, _, _ = select.select([master], [], [], 0.05)
        if not ready:
            break
        try:
            data = os.read(master, 4096)
        except OSError:
            break
        if not data:
            break
        buf.extend(data)


def send(command, timeout=90, stop=b"$ "):
    start = len(buf)
    if CHAR_DELAY > 0:
        for byte in command:
            os.write(master, bytes([byte]))
            time.sleep(CHAR_DELAY)
    else:
        os.write(master, command)
    alive = pump(timeout, stop, start)
    output = bytes(buf[start:])
    if not alive:
        raise RuntimeError("QEMU exited during command %r" % command)
    if stop is not None and stop not in output:
        raise RuntimeError("timeout waiting for prompt after %r" % command)
    return output


def require(condition, message, output=b""):
    if not condition:
        raise RuntimeError(message + ("\n" + output.decode(errors="replace")
                                       if output else ""))


def run_family(family):
    required = FAMILIES[family]
    if family == "oom":
        out = send(b"oomtest\n", COMMAND_TIMEOUT)
        require_guest_success(
            out,
            program="oomtest",
            family=family,
            required_cases=required,
        )
    elif family == "fd":
        out = send(b"finaltests fd\n", COMMAND_TIMEOUT)
        require_guest_success(
            out,
            program="finaltests",
            family=family,
            required_cases=required[:4],
        )
        out += send(b"fdtest\n", COMMAND_TIMEOUT)
        require_guest_success(
            out,
            program="fdtest",
            family=family,
            required_cases=required[4:],
        )
    else:
        out = send(("finaltests %s\n" % family).encode(), COMMAND_TIMEOUT)
        require_guest_success(
            out,
            program="finaltests",
            family=family,
            required_cases=required,
        )
    if family == "course":
        for program in ("usertests", "mmaptest"):
            require_guest_status(out, program=program, family="course")
        require(b"vm_bonus_test: OK" in out,
                "course mmaptest omitted vm_bonus_test marker", out)
        require(b"vm_memory_boundary_checks: OK" in out,
                "course mmaptest omitted VM range/permission boundary checks", out)
        require(b"vm_page_allocation_experiment: OK" in out,
                "course mmaptest omitted physical-page allocation experiment", out)
        if FAULT_INJECTION:
            require(b"vm_split_oom_atomicity: OK" in out,
                    "mmaptest omitted VMA split OOM atomicity case", out)
    if family == "proc" and PROC_TESTS:
        command = b"proctest --functional\n" if NO_PRESSURE else b"proctest\n"
        probe = send(command, COMMAND_TIMEOUT)
        success = (b"proctest: functional tests succeeded (PID stress skipped)"
                   if NO_PRESSURE else b"proctest: all tests succeeded")
        require(success in probe,
                "process/Exec probe omitted its success marker", probe)
        status = send(b"echo $?\n", 30)
        require(re.search(rb"(?:^|\n)0\r?\n", status) is not None,
                "process/Exec probe exited unsuccessfully", status)
        out += probe + status
        print("PROCTEST: OK", flush=True)
    print("EXTENSION_%s: OK" % family.upper(), flush=True)
    return out


def persistent_fs_stats(stage):
    if not PERSISTENT:
        return
    out = send(b"df\n", 30)
    snapshot = re.search(rb"blocks: (\d+) total, (\d+) free.*"
                         rb"inodes: (\d+) total, (\d+) free", out, re.S)
    require(snapshot is not None, "persistent image stats snapshot missing", out)
    print("PERSISTENT_FS_STATS stage=%s blocks_total=%s blocks_free=%s "
          "inodes_total=%s inodes_free=%s" %
           (stage, *(int(value) for value in snapshot.groups())), flush=True)


def msync_reboot():
    """Persist a MAP_SHARED page with msync, kill before exit writeback, reboot."""
    source = IMAGE

    def run_once(image, command, stops, timeout=90):
        local_master, local_slave = pty.openpty()
        tty.setraw(local_master)
        args = [QEMU, "-machine", "virt,gic-version=3", "-cpu", "cortex-a72",
                "-smp", str(CPUS), "-m", "4096", "-display", "none",
                "-monitor", "none", "-serial", "stdio",
                "-global", "virtio-mmio.force-legacy=false",
                "-drive", "file=" + image.replace("\\", "/") +
                ",if=none,format=raw,id=d0",
                "-device", "virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0",
                "-kernel", "src/kernel8.elf"]
        child = subprocess.Popen(args, cwd=BUILD, stdin=local_slave,
                                 stdout=local_slave, stderr=subprocess.PIPE,
                                 close_fds=True)
        os.close(local_slave)
        data = bytearray()
        try:
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline and b"$ " not in data:
                ready, _, _ = select.select([local_master], [], [], 0.1)
                if ready:
                    chunk = os.read(local_master, 4096)
                    if not chunk:
                        break
                    data.extend(chunk)
            require(b"init: environment verified" in data and b"$ " in data,
                    "msync reboot QEMU did not reach shell", bytes(data))
            command_start = len(data)
            os.write(local_master, command)
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline and not any(
                    marker in data[command_start:] for marker in stops):
                ready, _, _ = select.select([local_master], [], [], 0.1)
                if ready:
                    chunk = os.read(local_master, 4096)
                    if not chunk:
                        break
                    data.extend(chunk)
            command_output = bytes(data[command_start:])
            require(any(marker in command_output for marker in stops),
                    "msync reboot command marker missing", command_output)
            return command_output
        finally:
            if child.poll() is None:
                child.kill()
            child.communicate(timeout=5)
            os.close(local_master)

    with tempfile.TemporaryDirectory(dir=BUILD) as tmp:
        image = os.path.join(tmp, "msync-reboot.img")
        shutil.copyfile(source, image)
        prepare = run_once(
            image, b"mmaptest --msync-reboot-prepare\n",
            (b"MSYNC_PREPARE: OK", b"MSYNC_PREPARE_FAIL:"))
        require(b"MSYNC_PREPARE: OK" in prepare,
                "msync prepare failed before the host power cut", prepare)
        print("MSYNC_REBOOT_STAGE stage=prepare result=PASS", flush=True)
        check = run_once(image, b"mmaptest --msync-reboot-check\n",
                         (b"MSYNC_CHECK: OK", b"MSYNC_CHECK_FAIL:"))
        require(b"MSYNC_CHECK: OK" in check,
                "msync data did not survive reboot", check)
        print("MSYNC_REBOOT_STAGE stage=reboot-check result=PASS", flush=True)
    print("MSYNC_REBOOT: OK", flush=True)


try:
    pump(BOOT_TIMEOUT, b"$ ")
    require(b"init: environment verified" in buf,
            "execve did not preserve environment strings", buf)
    require(b"envcheck: unknown syscall ENOSYS verified" in buf,
            "unknown syscalls did not return ENOSYS", buf)
    require(b"$ " in buf, "QEMU did not reach the shell prompt")
    out = send(b"usertests\n", COMMAND_TIMEOUT)
    require(not re.search(rb"error:|failed!|panic|PROC CORRUPTION", out, re.I),
            "usertests reported a failure", out)
    require(b"dup3 test ok" in out,
            "usertests did not verify dup3 descriptor semantics", out)
    if REQUIRE_RMDIR:
        require(b"RMDIR_RESOURCE_RECOVERY: OK" in out,
                "usertests did not verify unlinked-directory resource recovery", out)
    print("USERTESTS: OK", flush=True)
    persistent_fs_stats("usertests")

    out = send(b"mmaptest\n", 120)
    require(b"mmaptest: all tests succeeded" in out,
            "mmaptest did not report success", out)
    require(b"heap_test: OK" in out,
            "mmaptest did not verify heap grow/shrink and demand paging", out)
    require(b"test munmap prefix offset: OK" in out and
            b"syscall_output_cow_test: OK" in out,
            "mmaptest did not verify partial unmap and syscall COW isolation",
            out)
    require(b"vm_bonus_test: OK" in out,
            "mmaptest did not report the independent VM bonus family", out)
    print("MMAPTEST: OK", flush=True)
    print("VM_BONUS: OK", flush=True)
    persistent_fs_stats("mmaptest")

    # Use a per-run name so repeat_final.py can reuse the same disk image.
    directory = "qt-dir-%d" % os.getpid()
    filename = "qt-%d.txt" % os.getpid()
    io_filename = "qio-%x.txt" % os.getpid()
    if not PERSISTENT:
        out = send(("mkdir %s\n" % directory).encode(), 30)
        require(b"mkdir:" not in out, "mkdir command failed", out)
        send(("echo hello > %s\n" % filename).encode(), 30)
        out = send(("cat %s\n" % filename).encode(), 30)
        require(re.search(rb"(?:^|\n)hello\r?\n", out),
                "cat did not read redirected file content", out)
        out = send(b"ls\n", 30)
        require(directory.encode() in out and filename.encode() in out,
                "ls did not list the created directory and file", out)
    else:
        if PERSISTENT_RUN <= 1:
            send(b"echo persistence-anchor > persist.txt\n", 30)
        if PERSISTENT_RUN <= 2:
            out = send(b"cat persist.txt\n", 30)
            require(re.search(rb"(?:^|\n)persistence-anchor\r?\n", out),
                    "persistent image did not retain a real guest file", out)
        else:
            out = send(b"cat persist.txt\n", 30)
            require(b"cat: cannot open persist.txt" in out,
                    "persistent anchor was not reclaimed", out)
        if PERSISTENT_RUN == 2:
            out = send(b"rm persist.txt\n", 30)
            require(b"exec rm failed" not in out, "missing rm command", out)
            out = send(b"cat persist.txt\n", 30)
            require(b"cat: cannot open persist.txt" in out.splitlines(),
                    "persistent image could not reclaim anchor", out)
    out = send(b"echo device-write > console\n", 30)
    require(re.search(rb"(?:^|\n)device-write\r?\n", out),
            "console device-file write failed", out)

    out = send(("echo alpha > %s\n" % io_filename).encode(), 30)
    out = send(("cat %s\n" % io_filename).encode(), 30)
    require(re.search(rb"(?:^|\n)alpha\r?\n", out),
            "shell > redirection failed", out)
    out = send(("echo beta >> %s\n" % io_filename).encode(), 30)
    out = send(("cat %s\n" % io_filename).encode(), 30)
    require(b"alpha" in out and b"beta" in out,
            "shell >> append redirection failed", out)
    # The official image has no rm; its private disk is discarded on exit.
    if EXTENSIONS:
        out = send(("rm %s\n" % io_filename).encode(), 30)
        require(b"exec rm failed" not in out, "missing rm command", out)
        out = send(("cat %s\n" % io_filename).encode(), 30)
        require(("cat: cannot open " + io_filename).encode() in out.splitlines(),
                "shell could not reclaim its I/O fixture", out)
    out = send(b"echo piped | cat\n", 30)
    require(re.search(rb"(?:^|\n)piped\r?\n", out), "shell pipe failed", out)
    out = send(b"echo chain | cat | cat\n", 30)
    require(re.search(rb"(?:^|\n)chain\r?\n", out),
            "shell multi-stage pipe failed", out)
    out = send(b"echo quxp\x7f\x7fk\n", 30)
    require(re.search(rb"(?:^|\n)quk\r?\n", out),
            "console backspace did not edit the command", out)
    out = send(b"echo junk\x15echo clean\n", 30)
    require(re.search(rb"(?:^|\n)clean\r?\n", out),
            "console Ctrl-U command failed", out)
    print("SHELL_IO: OK", flush=True)
    persistent_fs_stats("base")

    if EXTENSIONS:
        for family in FAMILIES:
            if family == "oom" and not FAULT_INJECTION:
                continue
            if family == "pressure" and NO_PRESSURE:
                print("EXTENSION_PRESSURE: NOT RUN", flush=True)
                continue
            family_started = time.monotonic()
            run_family(family)
            print("QTEST_FAMILY_TIME family=%s seconds=%.6f" %
                  (family, time.monotonic() - family_started), flush=True)
            persistent_fs_stats(family)
        if PERSISTENT:
            out = send(("mkdir %s\n" % directory).encode(), 30)
            require(b"mkdir:" not in out, "mkdir command failed", out)
            send(("echo hello > %s\n" % filename).encode(), 30)

        out = send(("dirtest --fixture %s\n" % directory).encode(), COMMAND_TIMEOUT)
        require(b"dirtest: all tests succeeded" in out,
                "getdents64 or musl directory-stream test failed", out)
        print("GETDENTS64: OK", flush=True)

        link_name = "ql-%x.txt" % os.getpid()
        send(("echo link-source > %s\n" % link_name).encode(), 30)
        out = send(("piotest --link-fixture %s\n" % link_name).encode(),
                   COMMAND_TIMEOUT)
        require(b"piotest: all tests succeeded" in out,
                "linkat hard-link regression failed", out)
        require(b"piotest: rename replacement, nonempty target, cycle and parent links OK"
                in out, "renameat regression failed", out)
        require(b"BA6: parent alias, invalid paths and detached dirfd OK" in out,
                "rename boundary checks missing", out)
        out = send(b"ls\n", 30)
        require(link_name.encode() not in out,
                "link/rename test left its source directory entry behind", out)
        print("LINKAT: OK", flush=True)
        print("RENAMEAT: OK", flush=True)

        out = send(("piotest --fixture %s\n" % filename).encode(), COMMAND_TIMEOUT)
        require(b"piotest: all tests succeeded" in out and b"piotest: failed" not in out,
                "positioned-I/O or shared-file lifecycle test failed", out)
        print("POSITIONED_IO: OK", flush=True)
        for option, marker in (("--truncate", b"BA2: shrink/grow zero fill"),
                               ("--tool-errors", b"BC: 13 usage errors and 2 missing-file statuses OK"),
                               ("--fd-exhaust", b"BA10: fd exhaustion"),
                               ("--sync-flags", b"BA8: O_SYNC/O_DSYNC"),
                               ("--cwd", b"BA4: root, deep cwd"),
                               ("--statfs", b"BA7: last usable inode")):
            out = send(("piotest %s\n" % option).encode(), COMMAND_TIMEOUT)
            require(marker in out and b"piotest: failed" not in out,
                    "piotest %s failed" % option, out)
            print("PIOTEST %s: OK" % option, flush=True)
    else:
        persistent_fs_stats("official")
    if PERSISTENT:
        out = send(b"ls\n", 30)
        print("PERSISTENT_ROOT_LIST_BEGIN\n%s\nPERSISTENT_ROOT_LIST_END" %
              out.decode(errors="replace"), flush=True)

    # Read through the console inode, then verify Ctrl-D is one-shot: the shell
    # that launched cat remains usable and executes a fresh command.
    start = len(buf)
    os.write(master, b"cat < console\n")
    require(pump(10, b"cat < console", start),
            "shell did not start reading the console device", bytes(buf[start:]))
    os.write(master, b"console-read-payload\n\x04")
    require(pump(30, b"$ ", start),
            "console device read did not return to the shell prompt",
            bytes(buf[start:]))
    out = bytes(buf[start:])
    require(out.count(b"console-read-payload") >= 2,
            "console device-file read did not return input beyond UART echo", out)
    require(b"^D" in out and b"$ " in out,
            "one-shot Ctrl-D did not leave the current shell usable", out)
    print("FILESYSTEM_SMOKE: OK", flush=True)
    print("DEVICE_FILE: OK", flush=True)
    out = send(b"echo after-eof\n", 30)
    require(re.search(rb"(?:^|\n)after-eof\r?\n", out),
            "shell did not execute a new command after console EOF", out)
    print("CONSOLE_EOF: OK", flush=True)
    require_safe_transcript(bytes(buf))
    print("QTEST_META cpus=%d persistent=%d extensions=%d fault_injection=%d "
          "proc_tests=%d "
          "boot_timeout=%.0f "
          "image_owned=%d "
          "image=%s source_sha256=%s commit=%s" %
          (CPUS, int(PERSISTENT), int(EXTENSIONS), int(FAULT_INJECTION),
           int(PROC_TESTS),
           BOOT_TIMEOUT,
           int(OWN_IMAGE), IMAGE,
           SOURCE_HASH,
           os.environ.get("VERIFY_COMMIT", "unrecorded-source-snapshot")),
          flush=True)
    print("QTEST_RUN_META persistent_run=%d" % PERSISTENT_RUN, flush=True)
    if GUEST_LOG:
        with open(GUEST_LOG, "wb") as guest_log:
            guest_log.write(buf)
    MAIN_QTESTS_OK = True
except Exception as exc:
    if GUEST_LOG:
        with open(GUEST_LOG, "wb") as guest_log:
            guest_log.write(buf)
    print("QTESTS: FAIL:", exc, file=sys.stderr)
    print("GUEST_TAIL:", bytes(buf[-8000:]).decode(errors="replace"),
          file=sys.stderr)
    sys.exit(1)
finally:
    if proc.poll() is None:
        proc.kill()
    try:
        _, stderr = proc.communicate(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        _, stderr = proc.communicate()
    os.close(master)
    msync_failed = False
    if globals().get("MAIN_QTESTS_OK", False):
        try:
            msync_reboot()
        except Exception as exc:
            msync_failed = True
            print("QTESTS: FAIL: msync reboot", exc, file=sys.stderr)
    fatal = fatal_lines(stderr) if stderr else []
    if OWN_IMAGE and os.path.exists(IMAGE):
        os.unlink(IMAGE)
    if stderr:
        print("QEMU_STDERR:", stderr.decode(errors="replace"), file=sys.stderr)
        if fatal:
            print("QTESTS: FAIL: fatal QEMU stderr", file=sys.stderr)
            sys.exit(1)
    if image_digest(SOURCE) != SOURCE_HASH:
        sys.exit("QTESTS: FAIL: source image changed")
    print("QTEST_SOURCE_UNCHANGED: OK", flush=True)
    if msync_failed:
        sys.exit(1)
