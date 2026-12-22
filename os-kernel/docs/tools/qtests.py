#!/usr/bin/env python3
"""Run the kernel's user/mmap/shell regression tests in QEMU.

Exit non-zero on launch errors, timeouts, guest crashes, or failed test output.
Set QEMU_SYSTEM_AARCH64 to select a locally built emulator.
"""
import os
import pty
import re
import select
import subprocess
import sys
import time
import tty

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD = os.environ.get("OS_BUILD", os.path.join(ROOT, "build"))
QEMU = os.environ.get("QEMU_SYSTEM_AARCH64", "qemu-system-aarch64")
COMMAND_TIMEOUT = float(os.environ.get("QTEST_COMMAND_TIMEOUT", "150"))
DEBUG_LOG = os.environ.get("QTEST_DEBUG_LOG")
if DEBUG_LOG and not os.path.isabs(DEBUG_LOG):
    # QEMU runs with cwd=BUILD, so a relative -D path must be rooted here.
    DEBUG_LOG = os.path.join(ROOT, DEBUG_LOG)
GUEST_LOG = os.environ.get("QTEST_GUEST_LOG")
CHAR_DELAY = float(os.environ.get("QTEST_CHAR_DELAY", "0"))

master, slave = pty.openpty()
tty.setraw(master)
cmd = [
    QEMU,
    "-machine", "virt,gic-version=3",
    "-cpu", "cortex-a72",
    "-smp", "4",
    "-m", "4096",
    "-display", "none",
    "-monitor", "none",
    "-serial", "stdio",
    "-global", "virtio-mmio.force-legacy=false",
    "-drive", "file=boot/sd.img,if=none,format=raw,id=d0",
    "-device", "virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0",
    "-kernel", "src/kernel8.elf",
]
if DEBUG_LOG:
    cmd.extend(["-d", "int", "-D", DEBUG_LOG])
proc = subprocess.Popen(
    cmd, cwd=BUILD, stdin=slave, stdout=slave, stderr=subprocess.PIPE,
    close_fds=True,
)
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
                return proc.poll() is None
            if not data:
                return proc.poll() is None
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


try:
    pump(60, b"$ ")
    require(b"init: environment verified" in buf,
            "execve did not preserve environment strings", buf)
    require(b"$ " in buf, "QEMU did not reach the shell prompt")
    out = send(b"usertests\n", COMMAND_TIMEOUT)
    require(not re.search(rb"error:|failed!|panic|PROC CORRUPTION", out, re.I),
            "usertests reported a failure", out)
    require(b"dup3 test ok" in out,
            "usertests did not verify dup3 descriptor semantics", out)
    print("USERTESTS: OK", flush=True)

    out = send(b"mmaptest\n", 120)
    require(b"mmaptest: all tests succeeded" in out,
            "mmaptest did not report success", out)
    require(b"heap_test: OK" in out,
            "mmaptest did not verify heap grow/shrink and demand paging", out)
    require(b"test munmap prefix offset: OK" in out and
            b"syscall_output_cow_test: OK" in out,
            "mmaptest did not verify partial unmap and syscall COW isolation",
            out)
    print("MMAPTEST: OK", flush=True)

    # Use a per-run name so repeat_final.py can reuse the same disk image.
    directory = "qt-dir-%d" % os.getpid()
    filename = "qt-%d.txt" % os.getpid()
    out = send(("mkdir %s\n" % directory).encode(), 30)
    require(b"mkdir:" not in out, "mkdir command failed", out)
    send(("echo hello > %s\n" % filename).encode(), 30)
    out = send(("cat %s\n" % filename).encode(), 30)
    require(re.search(rb"(?:^|\n)hello\r?\n", out),
            "cat did not read redirected file content", out)
    out = send(b"ls\n", 30)
    require(directory.encode() in out and filename.encode() in out,
            "ls did not list the created directory and file", out)
    out = send(b"echo device-write > console\n", 30)
    require(re.search(rb"(?:^|\n)device-write\r?\n", out),
            "console device-file write failed", out)

    out = send(b"echo alpha > qt-io.txt\n", 30)
    out = send(b"cat qt-io.txt\n", 30)
    require(b"alpha" in out, "shell > redirection failed", out)
    out = send(b"echo beta >> qt-io.txt\n", 30)
    out = send(b"cat qt-io.txt\n", 30)
    require(b"alpha" in out and b"beta" in out,
            "shell >> append redirection failed", out)
    out = send(b"echo piped | cat\n", 30)
    require(b"piped" in out, "shell pipe failed", out)
    out = send(b"echo chain | cat | cat\n", 30)
    require(b"chain" in out, "shell multi-stage pipe failed", out)
    out = send(b"echo quxp\x7f\x7fk\n", 30)
    require(re.search(rb"(?:^|\n)quk\r?\n", out),
            "console backspace did not edit the command", out)
    out = send(b"echo junk\x15echo clean\n", 30)
    require(b"clean" in out, "console Ctrl-U command failed", out)
    print("SHELL_IO: OK", flush=True)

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
    if GUEST_LOG:
        with open(GUEST_LOG, "wb") as guest_log:
            guest_log.write(buf)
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
    if stderr:
        print("QEMU_STDERR:", stderr.decode(errors="replace"),
              file=sys.stderr)
