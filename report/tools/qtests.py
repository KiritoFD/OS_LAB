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

pump(60)
r = send(b"usertests\n", 90)
print("USERTESTS:", repr(r[-400:]), flush=True)
r = send(b"mmaptest\n", 60)
print("MMAPTEST:", repr(r[-300:]), flush=True)
p.kill()
