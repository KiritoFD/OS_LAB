#!/usr/bin/env python3
"""Run the kernel's user/mmap/shell regression tests in QEMU.

Exit non-zero on launch errors, timeouts, guest crashes, or failed test output.
Set QEMU_SYSTEM_AARCH64 to select a locally built emulator.
"""
from contextlib import contextmanager
import os
from pathlib import Path
import pty
import re
import select
import shutil
import struct
import subprocess
import sys
import tempfile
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
    "-kernel", "src/kernel8.elf",
]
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
        raise RuntimeError("timeout waiting for %r after %r" % (stop, command))
    return output


def require(condition, message, output=b""):
    if not condition:
        raise RuntimeError(message + ("\n" + output.decode(errors="replace")
                                      if output else ""))


@contextmanager
def guest(image, log_suffix=""):
    global proc, master
    start = len(buf)
    master, slave = pty.openpty()
    tty.setraw(master)
    args = cmd + ["-drive", f"file={image},if=none,format=raw,id=d0",
                  "-device", "virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0"]
    if DEBUG_LOG:
        args.extend(["-d", "int", "-D", DEBUG_LOG + log_suffix])
    proc = subprocess.Popen(args, cwd=BUILD, stdin=slave, stdout=slave,
                            stderr=subprocess.PIPE, close_fds=True)
    os.close(slave)
    try:
        pump(60, b"$ ", start)
        require(b"init: environment verified" in buf[start:],
                "execve did not preserve environment strings", buf[start:])
        require(b"$ " in buf[start:], "QEMU did not reach the shell prompt")
        yield
    finally:
        if proc.poll() is None:
            proc.kill()
        _, stderr = proc.communicate(timeout=5)
        os.close(master)
        if stderr:
            print("QEMU_STDERR:", stderr.decode(errors="replace"), file=sys.stderr)


def disk_state(image):
    """Read the course superblock, allocation bitmap and live inode slots."""
    with image.open("rb") as disk:
        disk.seek(0x1CE + 8)
        lba, = struct.unpack("<I", disk.read(4))
        disk.seek((lba + 1) * 512)
        blocks, data, count, _, log, table, bitmap = struct.unpack("<7I", disk.read(28))
        disk.seek((lba + bitmap) * 512)
        used = disk.read((blocks + 7) // 8)
        disk.seek((lba + table) * 512)
        # InodeEntry is 64 bytes; type == 0 marks a free slot.
        inodes = {i for i, (kind,) in enumerate(struct.iter_unpack("<H62x", disk.read(count * 64)))
                  if kind}
        free = sum(not (used[i // 8] & (1 << (i % 8))) for i in range(blocks - data, blocks))
        space = (data, free, count - 1, count - 1 - len(inodes - {0}))
        return lba + log + 1, used, inodes, space


def check_statfs(expected):
    out = send(b"piotest --statfs\n", COMMAND_TIMEOUT)
    match = re.search(rb"(?m)^BA7: blocks/free inodes/free: (\d+) (\d+) (\d+) (\d+)\r?$", out)
    require(match and tuple(map(int, match.groups())) == expected,
            f"statfs disagrees with stopped image: expected {expected}", out)
    require(b"BA7: last usable inode, directory growth and full reclamation OK" in out
            and b"piotest: failed" not in out, "statfs lifecycle failed", out)
    print(f"BA7: guest matches image: blocks/free {expected[0]}/{expected[1]}, "
          f"inodes/free {expected[2]}/{expected[3]}", flush=True)


def sync_reboot():
    # Exercise a full disk and an abrupt stop only on a private image.
    with tempfile.TemporaryDirectory(dir=BUILD) as tmp:
        image = Path(tmp).resolve() / "ba3.img"
        shutil.copyfile(Path(BUILD) / "boot/sd.img", image)
        before = disk_state(image)
        redo, bitmap, inodes, space = before
        with guest(image, ".ba3-prepare"):
            check_statfs(space)
            out = send(b"piotest --sync\n", COMMAND_TIMEOUT)
            require(b"BA7: full disk reports zero free blocks OK" in out,
                    "statfs did not detect full disk", out)
            require(b"BA3: fd errors, sparse ENOSPC, delayed error and retry OK" in out,
                    "fsync error handling failed", out)
            out = send(b"piotest --sync-prepare\n", COMMAND_TIMEOUT,
                       stop=b"BA3: synced, mappings still live")
            require(b"$ " not in out and b"piotest: failed" not in out,
                    "writer exited before power cut", out)

        # Fail the first redo write. The failed update must not replace
        # either previously synced file on the next clean boot.
        config = image.with_suffix(".conf")
        config.write_text('[inject-error]\nevent = "write_aio"\nerrno = "5"\n'
                          f'sector = "{redo}"\nonce = "on"\n')
        with guest(f"blkdebug:{config}:{image}", ".ba3-io-error"):
            out = send(b"piotest --sync-io-error\n", COMMAND_TIMEOUT)
            require(f"[virtio] blk {redo} io error status=".encode() in out and
                    b"BA3: VirtIO write failure reported as EIO OK" in out,
                    "redo write error did not reach fsync", out)
            require(b"BA7: failed checkpoint returns EIO OK" in out,
                    "statfs returned counts after a device error", out)

        # Both BA3 files still exist: check a different allocation state on remount.
        recovered = disk_state(image)[3]
        with guest(image, ".ba3-check"):
            check_statfs(recovered)
            out = send(b"piotest --sync-check\n", COMMAND_TIMEOUT)
            require(b"BA3: reboot verified fsync, fdatasync, private isolation and EOF OK" in out,
                    "synchronized bytes did not survive reboot", out)
        require(disk_state(image) == before, "BA3/BA7 leaked blocks or inodes")
        print(f"BA3: allocation sets restored: {sum(b.bit_count() for b in bitmap)} blocks, "
              f"{len(inodes)} inodes", flush=True)
    print("FILE_SYNC: OK", flush=True)
    print("STATFS: OK", flush=True)


def run_final():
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
    directory = "qt-dir-%x" % os.getpid()
    filename = "qt-%x.txt" % os.getpid()
    out = send(("mkdir %s\n" % directory).encode(), 30)
    require(b"mkdir:" not in out, "mkdir command failed", out)
    send(("echo hello > %s\n" % filename).encode(), 30)
    out = send(("cat %s\n" % filename).encode(), 30)
    require(re.search(rb"(?:^|\n)hello\r?\n", out),
            "cat did not read redirected file content", out)
    out = send(b"ls\n", 30)
    require(re.search(rb"(?m)^%s +4000 +\d+ +\d+\r?$" % directory.encode(), out) and
            re.search(rb"(?m)^%s +8000 +\d+ +6\r?$" % re.escape(filename.encode()), out),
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

    # Read through the console inode, then use Ctrl-D to close its input side.
    start = len(buf)
    os.write(master, b"cat < console\n")
    require(pump(10, b"cat < console", start),
            "shell did not start reading the console device", bytes(buf[start:]))
    os.write(master, b"console-read-payload\n\x04")
    require(pump(30, b"$ ", start) and b"$ " in buf[start:],
            "console device read or EOF handling stalled", bytes(buf[start:]))
    out = bytes(buf[start:])
    require(out.count(b"console-read-payload") >= 2,
            "console device-file read did not return input beyond UART echo", out)
    require(b"^D" in out and b"init: starting sh" not in out,
            "cat EOF leaked into the shell", out)
    print("FILESYSTEM_SMOKE: OK", flush=True)
    print("DEVICE_FILE: OK", flush=True)

    link_name = "ql-%x.txt" % os.getpid()
    out = send(("echo link-source > %s\n" % link_name).encode(), 30)
    out = send(("piotest --link-fixture %s\n" % link_name).encode(),
               COMMAND_TIMEOUT)
    require(b"piotest: all tests succeeded" in out,
            "linkat hard-link regression failed", out)
    require(b"piotest: rename replacement, nonempty target, cycle and parent links OK" in out,
            "renameat regression failed", out)
    out = send(b"ls\n", 30)
    require(b"qt-link-alias" not in out and link_name.encode() not in out,
            "linktest left a directory entry behind", out)
    print("LINKAT: OK", flush=True)
    print("RENAMEAT: OK", flush=True)

    # cat consumed the first EOF. Send a separate one to the shell, then
    # verify that a fresh ls can open the directory again after restart.
    out = send(b"\x04", 30)
    require(b"^D" in out and b"init: starting sh" in out,
            "console Ctrl-D did not terminate and restart the shell", out)
    out = send(("ls %s\n" % directory).encode(), 30)
    require(re.search(rb"(?m)^\. +4000 +\d+ +32\r?$", out) and
            re.search(rb"(?m)^\.\. +4000 +1 +\d+\r?$", out),
            "ls could not enumerate the new directory after shell restart", out)
    print("CONSOLE_EOF: OK", flush=True)

    out = send(("dirtest --fixture %s\n" % directory).encode(), COMMAND_TIMEOUT)
    require(b"dirtest: all tests succeeded" in out,
            "getdents64 or musl directory stream test failed", out)
    out = send(b"ls\n", 30)
    require(directory.encode() not in out and filename.encode() in out,
            "ls did not skip the removed directory slot", out)
    print("GETDENTS64: OK", flush=True)

    # Exercise positional reads on the redirected file, then reclaim it so
    # repeated runs retain space for the 140-block usertests file.
    out = send(("piotest --fixture %s\n" % filename).encode(), COMMAND_TIMEOUT)
    require(b"piotest: all tests succeeded" in out and b"piotest: failed" not in out,
            "positioned file I/O regression failed", out)
    out = send(b"ls\n", 30)
    require(filename.encode() not in out and b"piotest " in out,
            "positioned I/O fixture still visible after unlink", out)
    out = send(b"piotest --cleanup qt-io.txt\n", 30)
    require(b"piotest: cleanup OK" in out,
            "Final shell I/O fixture cleanup failed", out)
    print("POSITIONED_IO: OK", flush=True)

    out = send(b"piotest --truncate\n", COMMAND_TIMEOUT)
    require(b"BA2: shrink/grow zero fill, shared mappings and errors OK" in out and
            b"piotest: failed" not in out,
            "truncate resize regression failed", out)
    print("TRUNCATE: OK", flush=True)

    out = send(b"piotest --fd-exhaust\n", 30)
    require(b"BA10: fd exhaustion leaves truncate/create side-effect free and recovers" in out and
            b"piotest: failed" not in out,
            "descriptor exhaustion rollback regression failed", out)
    print("FD_ROLLBACK: OK", flush=True)

    out = send(b"piotest --sync-flags\n", 30)
    require(b"BA8: O_SYNC/O_DSYNC status and committed writes OK" in out and
            b"piotest: failed" not in out,
            "synchronous open flags regression failed", out)
    print("SYNC_FLAGS: OK", flush=True)

    out = send(b"piotest --cwd\n", 30)
    require(b"BA4: root, deep cwd, ERANGE, bad buffer and deleted cwd OK" in out and
            b"piotest: failed" not in out,
            "getcwd path reconstruction regression failed", out)
    print("GETCWD: OK", flush=True)


try:
    with guest("boot/sd.img"):
        run_final()
    sync_reboot()
except Exception as exc:
    print("QTESTS: FAIL:", exc, file=sys.stderr)
    print("GUEST_TAIL:", bytes(buf[-8000:]).decode(errors="replace"),
          file=sys.stderr)
    sys.exit(1)
finally:
    if GUEST_LOG:
        Path(GUEST_LOG).write_bytes(buf)
