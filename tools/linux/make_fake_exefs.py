#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write seven tiny made-up NSO modules, to exercise lift -> compile -> link -> boot on a machine with no game dump.

Nothing here comes from any game. rtld prints one line through svcOutputDebugString and calls svcExitProcess; the other
modules are a single `ret`.

    python3 tools/linux/make_fake_exefs.py OUTDIR
"""
import hashlib
import os
import struct
import sys

MESSAGE = b"hello from lifted ARM64 code on Linux"
RET, TEXT, RO, DATA, PAGE, ENTRY = 0xD65F03C0, 0x0000, 0x2000, 0x3000, 0x1000, 0x100
MOD0, EH_HDR, DYNSYM, DYNSTR, HASH, MSG = RO, RO + 0x40, RO + 0x60, RO + 0x90, RO + 0xA0, RO + 0x100


def movz(reg, imm):
    return 0xD2800000 | (imm << 5) | reg


def svc(n):
    return 0xD4000001 | (n << 5)


def adr(reg, pc, target):
    off = target - pc
    return 0x10000000 | ((off & 3) << 29) | (((off >> 2) & 0x7FFFF) << 5) | reg


def module(entry_code):
    text = bytearray(struct.pack('<I', RET) * (RO // 4))
    struct.pack_into('<II', text, 0, 0x14000000 | (ENTRY // 4), MOD0)       # b ENTRY ; offset of MOD0
    for i, word in enumerate(entry_code):
        struct.pack_into('<I', text, ENTRY + 4 * i, word)

    ro = bytearray(PAGE)

    def put(addr, blob):
        ro[addr - RO:addr - RO + len(blob)] = blob

    dyn = DATA
    bss = DATA + PAGE
    put(MOD0, b'MOD0' + struct.pack('<iiii', dyn - MOD0, bss - MOD0, bss + PAGE - MOD0, EH_HDR - MOD0))
    put(EH_HDR, struct.pack('<BBBBiI', 1, 0x1B, 0x03, 0x3B, 0, 0))          # an empty unwind table
    # one function symbol at ENTRY, so the lifter finds a function in every module
    put(DYNSYM + 24, struct.pack('<IBBHQQ', 1, 0x12, 0, 1, ENTRY, 4 * len(entry_code)))
    put(DYNSTR, b'\0entry\0')
    put(HASH, struct.pack('<IIIII', 1, 2, 1, 0, 0))                         # one bucket, two symbols
    put(MSG, MESSAGE)

    data = bytearray(PAGE)
    tags = ((4, HASH), (5, DYNSTR), (6, DYNSYM), (10, 7), (11, 24), (0, 0))
    for i, (tag, value) in enumerate(tags):
        struct.pack_into('<qQ', data, 16 * i, tag, value)

    header = bytearray(0x100)
    header[0:4] = b'NSO0'
    off = len(header)
    for i, (addr, blob) in enumerate(((TEXT, text), (RO, ro), (DATA, data))):
        struct.pack_into('<III', header, 0x10 + 0x10 * i, off, addr, len(blob))
        struct.pack_into('<I', header, 0x60 + 4 * i, len(blob))
        header[0xA0 + 0x20 * i:0xC0 + 0x20 * i] = hashlib.sha256(bytes(blob)).digest()
        off += len(blob)
    struct.pack_into('<I', header, 0x3C, PAGE)                              # bss size
    return bytes(header + text + ro + data)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    hello = [adr(0, ENTRY, MSG), movz(1, len(MESSAGE)), svc(0x27), movz(0, 0), svc(0x07), 0x14000000]
    for name in ('rtld', 'main', 'subsdk0', 'subsdk1', 'subsdk2', 'subsdk3', 'sdk'):
        with open(os.path.join(out, name), 'wb') as f:
            f.write(module(hello if name == 'rtld' else [RET]))
    print('fake ExeFS written to', out)


if __name__ == '__main__':
    main()
