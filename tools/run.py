#!/usr/bin/env python3
"""
Start Colibri OS in the emulator (QEMU).

    python3 tools/run.py                with a window, to try it out
    python3 tools/run.py script.txt     without a window, following a script
    COLIBRI_RETINA=1 python3 tools/run.py ...   screen with 2560 x 1600 pixels (Retina)
    COLIBRI_USB=1 python3 tools/run.py ...      keyboard and mouse over USB
    COLIBRI_DISK=stick.img python3 tools/run.py ...   a real (writable) FAT32 stick image instead of output/USB-Stick
    COLIBRI_BATTERY=battery.aml python3 tools/run.py ...  a laptop: pretend battery from tools/test_battery.py
    COLIBRI_NVME=ssd.img python3 tools/run.py ...     an NVMe SSD (M.2) with this image
    COLIBRI_SATA=hdd.img python3 tools/run.py ...     a SATA hard disk with this image (on the mainboard's AHCI)
    COLIBRI_AUDIO=out.wav python3 tools/run.py ...    a sound chip (HD Audio): what Colibri plays goes into out.wav
    COLIBRI_USB_AUDIO=usb.wav python3 tools/run.py ...  a USB audio output recorded separately
    COLIBRI_AUDIO=mac ...                             ... or out of this Mac's speakers
    COLIBRI_STICK_FIRST=1 ...                         start from the stick even when the SSD can start too
    COLIBRI_SSD_FIRST=1 ...                           start from the SSD (COLIBRI_NVME) first

QEMU emulates a real PC (CPU, memory, screen, PS/2, USB). The folder
output/USB-Stick acts as the USB stick.

Script: one line per step, "milliseconds command ...", e.g.
    3000 shot /tmp/a.png        save a screenshot
    3500 type Hello             type text (German keyboard layout)
    3600 key f9                 press a key (QEMU key name)
    3700 mouse 40 -20           move the mouse (relative)
    3800 click                  left click
    3900 wheel 3                scroll (positive = down)
    9000 end
COLIBRI_TCG=single runs the cores one after the other in QEMU (a check against QEMU's own multi-thread quirks).
COLIBRI_FWD=tcp:127.0.0.1:5522-:22 lets this computer connect to a port of Colibri (here: SSH).
The kernel log (serial port) is printed afterwards. In window mode it is
in build.nosync/kernel-log.txt
"""

import os
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STICK = os.path.join(HERE, "output", "USB-Stick")
BUILD = os.path.join(HERE, "build.nosync")
QEMU = "/opt/homebrew/bin/qemu-system-x86_64"
FIRMWARE = "/opt/homebrew/share/qemu/edk2-x86_64-code.fd"

# map the German layout onto US keys (QEMU thinks in US keys)
KEYS = {" ": "spc", "\n": "ret", ".": "dot", ",": "comma", "-": "slash", "z": "y", "y": "z",
        "Z": "shift-y", "Y": "shift-z", "/": "shift-7", ">": "shift-less", "<": "less",
        '"': "shift-2", ":": "shift-dot", ";": "shift-comma", "+": "bracket_right",
        "*": "shift-bracket_right", "=": "shift-0", "_": "shift-slash", "(": "shift-8",
        ")": "shift-9", "!": "shift-1", "?": "shift-minus", "%": "shift-5", "&": "shift-6",
        "#": "backslash", "'": "shift-backslash", "|": "alt_r-less", "@": "alt_r-q", "~": "alt_r-bracket_right"}


def key_for(c):
    if c in KEYS:
        return KEYS[c]
    if c.isupper():
        return "shift-" + key_for(c.lower())
    return c


def main():
    script = sys.argv[1] if len(sys.argv) > 1 else None
    sock = "/tmp/colibri-%d.sock" % os.getpid()   # short path (macOS allows max. 104 chars)
    # with a script: own log file, so several tests can run at the same time
    log = os.path.join(BUILD, "kernel-log-%d.txt" % os.getpid() if script else "kernel-log.txt")
    os.makedirs(BUILD, exist_ok=True)
    if os.path.exists(sock):
        os.remove(sock)
    cmd = [QEMU, "-machine", "q35", "-m", os.environ.get("COLIBRI_MEM", "2G"), "-cpu", "max",   # (COLIBRI_MEM=6G: more memory)
           # several cores: COLIBRI_CPUS=4 (each core a real thread on the Mac)
           "-smp", os.environ.get("COLIBRI_CPUS", "1")] + (["-accel", "tcg,thread=" + os.environ.get("COLIBRI_TCG", "multi")] if os.environ.get("COLIBRI_CPUS", "1") != "1" else []) + [
           
           "-drive", "if=pflash,format=raw,readonly=on,file=" + FIRMWARE,
           "-drive", ("if=none,id=stick,format=raw,file=" + os.environ["COLIBRI_DISK"]) if os.environ.get("COLIBRI_DISK")
                     else "if=none,id=stick,format=raw,readonly=on,file=fat:" + STICK,
           "-device", "qemu-xhci", "-device", "usb-storage,drive=stick" + (",bootindex=0" if os.environ.get("COLIBRI_STICK_FIRST") else ""),
           "-serial", "file:" + log, "-monitor", "unix:%s,server,nowait" % sock,
           "-no-reboot",
           # network: an Intel card connected to the Mac's internet (DHCP 10.0.2.15, router 10.0.2.2, DNS 10.0.2.3)
           "-netdev", "user,id=net0" + (",hostfwd=" + os.environ["COLIBRI_FWD"] if os.environ.get("COLIBRI_FWD") else ""), "-device", os.environ.get("COLIBRI_NIC", "e1000e") + ",netdev=net0"]
    if os.environ.get("COLIBRI_NVME"):
        cmd += ["-drive", "if=none,id=ssd,format=raw,file=" + os.environ["COLIBRI_NVME"], "-device", "nvme,serial=COLIBRI-TEST-1,drive=ssd" + (",bootindex=0" if os.environ.get("COLIBRI_SSD_FIRST") else "")]
    if os.environ.get("COLIBRI_SATA"):
        cmd += ["-drive", "if=none,id=hdd,format=raw,file=" + os.environ["COLIBRI_SATA"], "-device", "ide-hd,drive=hdd,bus=ide.0,rotation_rate=7200"]
    if os.environ.get("COLIBRI_AUDIO"):       # HD Audio like on a mainboard (controller + codec with a line out)
        a = os.environ["COLIBRI_AUDIO"]
        dev = "coreaudio,id=snd0" if a == "mac" else "wav,id=snd0,path=" + os.path.abspath(a)
        cmd += ["-audiodev", dev + ",out.frequency=48000,out.channels=2,out.format=s16",
                "-device", "ich9-intel-hda", "-device", "hda-output,audiodev=snd0"]
        if os.environ.get("COLIBRI_AUDIO_TWO"):   # a second sound chip (like the graphics card's HDMI): to pick between
            cmd += ["-device", "ich9-intel-hda,id=hda2", "-device", "hda-duplex,audiodev=snd0,bus=hda2.0"]
    if os.environ.get("COLIBRI_USB_AUDIO"):
        path = os.path.abspath(os.environ["COLIBRI_USB_AUDIO"])
        cmd += ["-audiodev", "wav,id=usbsnd,path=" + path + ",out.frequency=48000,out.channels=2,out.format=s16",
                "-device", "usb-audio,id=usbheadset,audiodev=usbsnd"]
    if os.environ.get("COLIBRI_BATTERY"):      # an ACPI table with a pretend battery (tools/test_battery.py)
        cmd += ["-acpitable", "file=" + os.environ["COLIBRI_BATTERY"]]
    if os.environ.get("COLIBRI_EDU"):          # QEMU's teaching device: tests that MSI arrives
        cmd += ["-device", "edu"]
    if os.environ.get("COLIBRI_PCAP"):     # record all network packets (open with Wireshark / tcpdump -r)
        cmd += ["-object", "filter-dump,id=dump0,netdev=net0,file=" + os.environ["COLIBRI_PCAP"]]
    if os.environ.get("COLIBRI_USB"):
        # keyboard and mouse over USB (our own xHCI driver) instead of PS/2
        cmd += ["-device", "usb-kbd,id=usbkbd", "-device", "usb-mouse,id=usbmouse"]
    if os.environ.get("COLIBRI_HUB"):    # keyboard + mouse behind a USB hub (like a monitor or front panel)
        cmd += ["-device", "usb-hub,port=2", "-device", "usb-kbd,id=hubkbd,port=2.1", "-device", "usb-mouse,id=hubmouse,port=2.2"]
    if os.environ.get("COLIBRI_RETINA"):
        # a big screen: the graphics card tells the firmware 2560 x 1600 (EDID)
        cmd += ["-vga", "none", "-device", "VGA,edid=on,xres=2560,yres=1600,vgamem_mb=64"]
    if script:
        cmd += ["-display", "none"]
    p = subprocess.Popen(cmd)
    if not script:
        p.wait()
        return
    m = socket.socket(socket.AF_UNIX)
    for _ in range(100):
        try:
            m.connect(sock)
            break
        except OSError:
            if p.poll() is not None:
                sys.exit("QEMU did not start.")
            time.sleep(0.1)

    def monitor(text):
        if p.poll() is not None:
            return                      # the PC was switched off
        try:
            m.sendall((text + "\n").encode())
        except OSError:
            return
        time.sleep(0.05)
        try:
            m.setblocking(False)
            got = m.recv(65536)
            if os.environ.get("COLIBRI_MONLOG"):       # keep QEMU's answers (e.g. "info registers")
                open(os.environ["COLIBRI_MONLOG"], "ab").write(got)
        except BlockingIOError:
            pass
        m.setblocking(True)

    start = time.time()
    for line in open(script):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        ms, what, *rest = line.split(None, 2) + [""]
        while (time.time() - start) * 1000 < int(ms):
            time.sleep(0.01)
        arg = rest[0] if rest else ""
        if what == "shot":
            ppm = arg + ".ppm"
            monitor("screendump " + ppm)
            time.sleep(0.4)
            from PIL import Image
            Image.open(ppm).save(arg)
            os.remove(ppm)
            print("[%6d ms] shot %s" % (int(ms), arg))
        elif what == "type":
            for c in arg:                 # about as fast as a quick person (QEMU drops keys otherwise)
                monitor("sendkey " + key_for(c))
                time.sleep(0.03)
        elif what == "key":
            monitor("sendkey " + arg)
        elif what == "mouse":
            dx, dy = arg.split()
            monitor("mouse_move %s %s" % (dx, dy))
        elif what == "monitor":           # any QEMU monitor command, e.g. device_add usb-kbd,id=k2
            monitor(rest[0] if rest else "")
        elif what == "wheel":
            monitor("mouse_move 0 0 %d" % int(arg))
        elif what == "click":
            monitor("mouse_button 1")
            monitor("mouse_button 0")
        elif what == "down":              # hold the left button (drag with "mouse", then "up")
            monitor("mouse_button 1")
        elif what == "up":
            monitor("mouse_button 0")
        elif what == "rclick":
            monitor("mouse_button 2")
            monitor("mouse_button 0")
        elif what == "end":
            break
        else:
            print("unknown script command:", what)
    if p.poll() is not None:
        print("(QEMU has ended: the PC switched itself off)")
    monitor("quit")
    p.wait(timeout=10)
    print(open(log, errors="replace").read())
    os.remove(log)


if __name__ == "__main__":
    main()
