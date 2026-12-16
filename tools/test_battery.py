#!/usr/bin/env python3
"""
A pretend battery for the test PC (QEMU has none)

    python3 tools/test_battery.py battery.aml [start percent] [keys] [surface]
    COLIBRI_BATTERY=battery.aml python3 tools/run.py script.txt

Writes an ACPI table (SSDT) with a battery, a mains plug and a screen whose
brightness can be set -- the same kind of little programs a laptop's maker puts
into the firmware. Each time the battery is read it loses 1 percent; at 3 percent
the plug goes in and it charges again.
"keys": each reading also presses "darker", the way laptops report such keys.
"surface": the battery sits behind a "SAN" device like on a Microsoft Surface
(the chip itself is not there, so reading it has to fail politely).
"""
import struct
import sys


def pkg(data):                          # a length, then the data (the length counts itself)
    n = len(data)
    if n + 1 < 0x40:
        return bytes([n + 1]) + data
    for k in (1, 2, 3):
        t = n + 1 + k
        if t < 1 << (4 + 8 * k):
            return bytes([k << 6 | t & 15]) + bytes((t >> (4 + 8 * i)) & 255 for i in range(k)) + data
    raise ValueError


def num(v):
    return b"\x00" if v == 0 else b"\x01" if v == 1 else b"\x0a" + bytes([v]) if v < 256 else \
        b"\x0b" + struct.pack("<H", v) if v < 65536 else b"\x0c" + struct.pack("<I", v)


def text(s): return b"\x0d" + s.encode() + b"\0"
def name(n, value): return b"\x08" + n + value
def package(*items): return b"\x12" + pkg(bytes([len(items)]) + b"".join(items))
def method(n, args, body): return b"\x14" + pkg(n + bytes([args]) + body)
def device(n, body): return b"\x5b\x82" + pkg(n + body)
def scope(n, body): return b"\x10" + pkg(n + body)
def ret(v): return b"\xa4" + v
def store(a, b): return b"\x70" + a + b
def subtract(a, b, to): return b"\x74" + a + b + to
def add(a, b, to): return b"\x72" + a + b + to
def when(cond, body): return b"\xa0" + pkg(cond + body)
def less(a, b): return b"\x95" + a + b
def equal(a, b): return b"\x93" + a + b
def index(p, i): return b"\x88" + p + num(i) + b"\x00"
def otherwise(body): return b"\xa1" + pkg(body)


ARG0 = b"\x68"
LOCAL0 = b"\x60"
FULL = 45000                            # mWh


def battery(percent, keys):
    step = FULL // 100
    return device(b"BAT0", name(b"_HID", b"\x0c\x41\xd0\x0c\x0a") + name(b"_STA", num(0x1F)) +
                  name(b"LEFT", num(FULL * percent // 100)) + name(b"PLUG", num(0)) +
                  name(b"BSTP", package(num(1), num(9000), num(0), num(11400))) +
                  method(b"_BIF", 0, ret(package(num(0), num(50000), num(FULL), num(1), num(11400), num(2500), num(1000), num(100), num(100),
                                                 text("TEST-01"), text("0"), text("LION"), text("Colibri")))) +
                  method(b"_BST", 0,
                         when(equal(b"PLUG", num(0)), subtract(b"LEFT", num(step), b"LEFT") +
                              when(less(b"LEFT", num(3 * step)), store(num(1), b"PLUG") + b"\x86AC0_" + num(0x80))) +
                         otherwise(add(b"LEFT", num(step), b"LEFT") + when(b"\x94LEFT" + num(FULL), store(num(FULL), b"LEFT"))) +
                         store(b"LEFT", index(b"BSTP", 2)) +
                         store(num(1), index(b"BSTP", 0)) +
                         when(equal(b"PLUG", num(1)), store(num(2), index(b"BSTP", 0))) +
                         (b"\x86LCD0" + num(0x87) if keys else b"") + ret(b"BSTP"))) + \
        device(b"AC0_", name(b"_HID", text("ACPI0003")) + method(b"_PSR", 0, ret(b"\\\x2f\x03_SB_BAT0PLUG")))


def screen():
    return device(b"LCD0", name(b"_ADR", num(0x400)) + name(b"NOW_", num(80)) +
                  method(b"_BCL", 0, ret(package(num(100), num(50), *[num(v) for v in range(0, 101, 10)]))) +
                  method(b"_BCM", 1, store(ARG0, b"NOW_")) + method(b"_BQC", 0, ret(b"NOW_")))


def surface():
    """_BST puts its question into a buffer for the SAN device, as the Surface's own table does"""
    uart = struct.pack("<BBBBHBH", 1, 0, 3, 0, 0x35, 1, 10) + struct.pack("<IHHBB", 115200, 32, 32, 0, 0xC0) + b"\\_SB.U0\0"
    line = b"\x8e" + struct.pack("<H", len(uart)) + uart + b"\x79\x00"                        # UartSerialBus, end
    region = b"\x5b\x80SAND\x09" + num(0) + num(256)                                        # GenericSerialBus
    field = b"\x5b\x81" + pkg(b"SAND\x05" + b"\x02\x11" + pkg(num(len(line)) + line) +     # Connection (...)
                              b"\x03\x05\x0f\xff" + b"SANF\x08")                          # raw bytes there and back
    part = [b"LEN_", b"KIND", b"GRUP", b"TRGT", b"INST", b"WANT", b"CMD_"]
    ask = method(b"ASK_", 1, b"\x08BUFF\x11" + pkg(num(260)) +
                 b"".join(b"\x8cBUFF" + num(i + 1) + n for i, n in enumerate(part)) +
                 b"".join(store(v, n) for v, n in zip([num(8), num(1), num(2), num(1), num(1), num(1), ARG0], part)) +
                 store(store(b"BUFF", b"SANF"), b"BUFF") + ret(b"BUFF"))
    question = b"\\\x2f\x03_SB__SANASK_"
    san = device(b"_SAN", name(b"_HID", text("MSHW0091")) + region + field + ask)
    info = package(num(0), num(50000), num(FULL), num(1), num(7500), num(0), num(0), num(0), num(0), text("S"), text("0"), text("LION"), text("M"))
    return san + device(b"BAT0", name(b"_HID", b"\x0c\x41\xd0\x0c\x0a") + name(b"_STA", num(0x1F)) +
                        method(b"_BIF", 0, store(question + num(2), LOCAL0) + ret(info)) +
                        method(b"_BST", 0, store(question + num(3), LOCAL0) + store(question + num(0x20), LOCAL0) +
                               ret(package(num(1), num(5000), num(20000), num(7500)))))


def main():
    out = sys.argv[1]
    percent = int(sys.argv[2]) if len(sys.argv) > 2 else 40
    body = scope(b"\\_SB_", surface() if "surface" in sys.argv else battery(percent, "keys" in sys.argv) + screen())
    head = b"SSDT" + struct.pack("<I", 36 + len(body)) + b"\x02\x00" + b"COLIBR" + b"TESTBATT" + struct.pack("<I", 1) + b"CLBR" + struct.pack("<I", 1)
    table = bytearray(head + body)
    table[9] = -sum(table) & 255
    open(out, "wb").write(table)
    print("%s: %d bytes" % (out, len(table)))


if __name__ == "__main__":
    main()
