import subprocess, os, pty, select, time, tty

master, slave = pty.openpty()
tty.setraw(master)
cmd = ["qemu-system-aarch64","-machine","virt,gic-version=3","-cpu","cortex-a72","-smp","4","-m","4096",
"-display","none","-monitor","none",
"-serial","stdio",
"-global","virtio-mmio.force-legacy=false",
"-drive","file=boot/sd.img,if=none,format=raw,id=d0",
"-device","virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0",
"-kernel","src/kernel8.elf"]
p = subprocess.Popen(cmd, stdin=slave, stdout=slave, stderr=subprocess.DEVNULL, close_fds=True)
os.close(slave)
buf=b""
def pump(sec):
    global buf
    deadline=time.time()+sec
    while time.time()<deadline:
        r,_,_=select.select([master],[],[],0.3)
        if r:
            try:
                d=os.read(master,4096)
                if d: buf+=d
            except OSError: return False
def send(c, wait=30):
    global buf
    last=len(buf)
    os.write(master, c)
    pump(wait)
    return buf[last:]

pump(90)
cmds = [
  (b"echo hello\n", b"hello"),
  (b"mkdir -d\n", b""),
  (b"echo a > -d/f1\n", b""),
  (b"echo b > -d/f2\n", b""),
  (b"ls -d\n", b"f1"),
  (b"cat -d/f1\n", b"a"),
  (b"cat -d/f2\n", b"b"),
  (b"echo x | cat | cat\n", b"x"),
  (b"ls\n", b"console"),
  (b"usertests\n", b"unlink; ok"),
  (b"mmaptest\n", b"all tests succeeded"),
]
allok = True
for c, expect in cmds:
    r = send(c, 60)
    ok = expect in r and r.rstrip().endswith(b"$")
    allok = allok and ok
    print("CMD %-22s %s" % (c.decode(), "OK" if ok else "FAIL %r" % r[-80:]), flush=True)
print("STABILITY:", "ALL PASS" if allok else "SOME FAIL", flush=True)
p.kill()
