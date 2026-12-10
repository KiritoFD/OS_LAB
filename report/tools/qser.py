import subprocess, os, pty, select, time, tty, sys

i = sys.argv[1]
master, slave = pty.openpty()
tty.setraw(master)
cmd = ["qemu-system-aarch64","-machine","virt,gic-version=3","-cpu","cortex-a72","-smp","4","-m","4096",
"-display","none","-monitor","none",
"-serial","stdio",
"-global","virtio-mmio.force-legacy=false",
"-drive","file=boot/sd.img,if=none,format=raw,id=d0",
"-device","virtio-blk-device,drive=d0,bus=virtio-mmio-bus.0",
"-kernel","src/kernel8.elf"]
p = subprocess.Popen(cmd, stdin=slave, stdout=slave, stderr=open("/mnt/g/OS_LAB_debug/qerr_%s.txt"%i,"w"), close_fds=True)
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
            except OSError: return
pump(90)
last=len(buf)
print("BOOT ok" if b"$" in buf[-100:] else "BOOT BAD: %r" % buf[-80:], flush=True)
allok=True
for t, c in enumerate([b"echo hello\n", b"mkdir -d\n", b"echo a > -d/f1\n", b"echo b > -d/f2\n",
                       b"ls -d\n", b"cat -d/f1\n", b"echo x | cat | cat\n", b"ls\n"]):
    time.sleep(1.0)
    last=len(buf)
    os.write(master, c)
    pump(15)
    resp=buf[last:]
    ok = resp.rstrip().endswith(b"$") and len(resp)>2
    allok = allok and ok
    if not ok: print("cmd%d %s FAIL %r" % (t, c.decode(), resp[-70:]), flush=True)
for c, w in [(b"usertests\n", 150), (b"mmaptest\n", 90)]:
    time.sleep(1.0)
    last=len(buf)
    os.write(master, c)
    pump(w)
    resp=buf[last:]
    ok = b"ok" in resp.lower()
    allok = allok and ok
    print("%s %s tail=%r" % (c.decode(), "OK" if ok else "FAIL", resp[-100:]), flush=True)
print("SERIAL RUN %s: %s" % (i, "ALL PASS" if allok else "FAILURES"), flush=True)
p.kill(); p.wait()
