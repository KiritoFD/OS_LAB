#!/usr/bin/env python3
"""Independent guest IPC, Console, poll, shell, and tool regression."""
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

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD = os.environ.get("OS_BUILD", os.path.join(ROOT, "build"))
QEMU = os.environ.get("QEMU_SYSTEM_AARCH64", "qemu-system-aarch64")
TIMEOUT = float(os.environ.get("IPC_QTEST_TIMEOUT", "60"))
GUEST_LOG = os.environ.get("IPC_QTEST_GUEST_LOG")
IMAGE = os.environ.get("QTEST_IMAGE", os.path.join(BUILD, "boot", "sd.img"))
OWN_IMAGE = "QTEST_IMAGE" not in os.environ
if not os.path.isabs(IMAGE):
    IMAGE = os.path.join(ROOT, IMAGE)
if OWN_IMAGE:
    fd, private_image = tempfile.mkstemp(prefix="ipc-qtest-", suffix=".img",
                                         dir=BUILD)
    os.close(fd)
    shutil.copyfile(IMAGE, private_image)
    IMAGE = private_image

master, slave = pty.openpty()
tty.setraw(master)
proc = subprocess.Popen(
    [QEMU, "-machine", "virt,gic-version=3", "-cpu", "cortex-a72", "-smp", "4",
     "-m", "4096", "-display", "none", "-monitor", "none", "-serial", "stdio",
     "-global", "virtio-mmio.force-legacy=false", "-drive",
     "file=" + IMAGE.replace("\\", "/") + ",if=none,format=raw,id=d0", "-device",
     "virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0", "-kernel", "src/kernel8.elf"],
    cwd=BUILD, stdin=slave, stdout=slave, stderr=subprocess.PIPE, close_fds=True)
os.close(slave)
output = bytearray()


def pump(marker, timeout=TIMEOUT, offset=0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if marker in output[offset:]:
            return True
        if proc.poll() is not None:
            return False
        ready, _, _ = select.select([master], [], [], 0.1)
        if ready:
            try:
                data = os.read(master, 4096)
            except OSError:
                return False
            if not data:
                return False
            output.extend(data)
    return marker in output[offset:]


def send(data, marker=b"$ ", timeout=TIMEOUT):
    start = len(output)
    os.write(master, data)
    if not pump(marker, timeout, start):
        raise RuntimeError("timeout waiting for %r after %r" % (marker, data))
    return bytes(output[start:])


def require(condition, what):
    if not condition:
        raise RuntimeError(what)


def send_bytes(data, delay=0.002):
    for byte in data:
        os.write(master, bytes([byte]))
        time.sleep(delay)


try:
    require(pump(b"$ ", 60), "guest did not reach shell")
    start = len(output)
    os.write(master, b"ipctest\n")
    require(pump(b"IPC_WAIT_EOF", 90, start), "IPC tests did not reach Console EOF")
    for marker in (b"IPC_POLL_IOCTL: OK", b"IPC_PIPE_ATOMIC: OK",
                   b"IPC_CLOSE_WAKE: OK", b"D22_DEVICE_WAIT_WRITE: OK"):
        require(marker in output[start:], "missing IPC result " + marker.decode())

    start = len(output)
    os.write(master, b"payload\x04")
    require(pump(b"IPC_WAIT_FULL", 30, start), "Console one-shot EOF/full-input stage stalled")
    require(b"CONSOLE_EOF_ONESHOT: OK" in output[start:],
            "Ctrl-D did not return buffered bytes then one-shot EOF")

    start = len(output)
    os.write(master, b"x" * 127 + b"\r")
    require(pump(b"IPC_WAIT_FULL_EOF", 30, start),
            "full Console ring did not submit")
    require(b"CONSOLE_FULL_RING: OK" in output[start:] and
            b"CONSOLE_RING_WRAP: OK" in output[start:],
            "full Console ring payload or wrap was not submitted exactly")

    start = len(output)
    send_bytes(b"x" * 127 + b"\x04")
    require(pump(b"IPC_WAIT_RESUME", 30, start),
            "full Console ring plus Ctrl-D did not complete")
    require(b"CONSOLE_FULL_EOF: OK" in output[start:],
            "full Console Ctrl-D did not preserve buffered bytes and EOF")

    start = len(output)
    os.write(master, b"resume\r\n")
    require(pump(b"IPC_WAIT_D05_LINES", 30, start),
            "D05 line-ending stage did not start")
    require(b"CONSOLE_RESUME: OK" in output[start:],
            "new Console input after EOF was not accepted")

    start = len(output)
    send_bytes(b"cr\rlf\ncrlf\r\nafter\r")
    require(pump(b"IPC_WAIT_D05_EDIT", 30, start),
            "D05 editing stage did not start")
    require(b"CONSOLE_LINE_ENDINGS: OK" in output[start:],
            "CR, LF, or CRLF normalization failed")

    start = len(output)
    send_bytes(b"ab\x08C\rab\x7fC\rdiscard\x15keep\r")
    require(pump(b"IPC_WAIT_D05_LONG", 30, start),
            "D05 long-line stage did not start")
    require(b"CONSOLE_EDIT_KEYS: OK" in output[start:],
            "BS, DEL, or Ctrl-U editing failed")

    start = len(output)
    send_bytes(b"L" * 160 + b"\r")
    require(pump(b"IPC_WAIT_D05_RECOVER", 30, start),
            "D05 recovery stage did not start")
    require(b"CONSOLE_LONG_LINE: OK" in output[start:],
            "overlong line did not submit the full ring segment")

    start = len(output)
    send_bytes(b"recover\r")
    require(pump(b"$ ", 30, start),
            "shell did not resume after IPC tests")
    require(b"CONSOLE_LONG_LINE_RECOVERY: OK" in output[start:] and
            b"IPCTEST: OK" in output[start:],
            "console did not recover after an overlong line")

    out = send(b"echo 'hello world' \"three four\" five\\ six\n")
    require(b"hello world three four five six" in out,
            "shell quote/backslash tokenization failed")
    send(b"missing-command-for-status\n")
    out = send(b"echo $?\n")
    require(b"127" in out, "shell did not preserve command exit status")
    out = send(b"echo '$?'\n")
    require(b"$?" in out, "shell expanded status inside single quotes")
    out = send(b"echo \\$?\n")
    require(b"$?" in out, "shell expanded escaped status")
    out = send(b"echo malformed |\n")
    require(b"syntax error" in out, "shell did not recover from a trailing pipe")
    out = send(b"echo 'unterminated\n")
    require(b"syntax error" in out, "shell did not recover from an open quote")
    out = send(b"echo recovered\n")
    require(b"recovered" in out, "shell did not recover after parser errors")
    directory = "d%d" % os.getpid()
    out = send(("mkdir %s; cd %s; pwd\n" % (directory, directory)).encode())
    require(("/" + directory).encode() in out,
            "shell cd did not persist through semicolon list")
    out = send(b"touch a; echo 'guest words' > a; cat a; wc -w a; rm a\n")
    require(b"guest words" in out and b"2" in out,
            "filesystem multicall tool workflow failed")
    out = send(b"echo hello | wc -w\n")
    require(re.search(rb"(?:^|\n)1\r?\n", out) is not None,
            "echo-to-wc guest pipeline failed")
    out = send(b"cd ..; pwd\n")
    require(re.search(rb"\r?\n/\r?\n", out) is not None,
            "pwd did not return the guest filesystem root")
    start = len(output)
    out = send(b"echo background &; echo foreground\n")
    command_end = output.index(b"\n", start) + 1
    require(b"foreground" in output[command_end:],
            "shell did not run the foreground command after background launch")
    require(pump(b"background", 10, command_end),
            "shell background cleanup/list execution failed")
    start = len(output)
    os.write(master, b"\x04")
    require(pump(b"init: starting sh", 30, start),
            "one-shot EOF did not restart the shell")
    require(pump(b"$ ", 30, start), "restarted shell did not reach prompt")
    start = len(output)
    os.write(master, b"echo after-eof-restart\n")
    require(pump(b"$ ", 30, start),
            "restarted shell did not execute a command after EOF")
    require(b"after-eof-restart" in output[start:],
            "restarted shell command had no guest output")
    if GUEST_LOG:
        with open(GUEST_LOG, "wb") as guest_log:
            guest_log.write(output)
    print("IPC_QTESTS: OK", flush=True)
except Exception as exc:
    if GUEST_LOG:
        with open(GUEST_LOG, "wb") as guest_log:
            guest_log.write(output)
    print("IPC_QTESTS: FAIL:", exc, file=sys.stderr)
    print(bytes(output[-8000:]).decode(errors="replace"), file=sys.stderr)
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
    if OWN_IMAGE and os.path.exists(IMAGE):
        os.unlink(IMAGE)
    if stderr:
        print("QEMU STDERR:", stderr.decode(errors="replace"), file=sys.stderr)
