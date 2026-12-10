import subprocess, os, pty, select, time, sys, tty

PORT = 4480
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

buf = b""
def pump(sec):
    global buf
    deadline = time.time()+sec
    while time.time()<deadline:
        r,_,_ = select.select([master],[],[],0.3)
        if r:
            try:
                d = os.read(master, 4096)
                if d: buf += d
            except OSError: return False
    return True

pump(60)
print("BOOT tail:", repr(buf[-40:]), flush=True)

for t in range(3):
    time.sleep(1.0)
    last = len(buf)
    os.write(master, ("echo P%d\n" % t).encode())
    pump(8)
    print("TRY%d:" % t, repr(buf[last:]), flush=True)

last = len(buf)
os.write(master, b"ls\n")
pump(25)
print("LS:", repr(buf[last:]), flush=True)
p.kill()
