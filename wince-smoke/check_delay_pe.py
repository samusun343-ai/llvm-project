#!/usr/bin/env python3
"""Static checks for a WinCE delay-load PE (design/delayload.md).

Usage: check_delay_pe.py <exe> <delay-loaded-dll-name>

Verifies what the ARM delay-load implementation must produce, so a
CI link failure mode is caught before QEMU:
  * delay import directory (data directory 13) present, with a
    descriptor for the named DLL, Attributes bit 0 set (RVA mode);
  * the named DLL absent from the normal import directory;
  * every delay IAT slot initially even (ARM thunk, no Thumb LSB --
    including under --thumb-entry), inside .text, and pointing at
    an ARM thunk: ldr ip, [pc, #0] / b tailMerge / .word &slot;
  * the branch target is the ARM tail-merge (push {r0-r3,r11,lr} /
    mov r1, ip / ldr r0, [pc, #16] / ldr ip, [pc, #16] / blx ip /
    mov ip, r0 / pop {r0-r3,r11,lr} / bx ip) whose literals are
    this descriptor's VA and an in-image helper VA
    (__delayLoadHelper2);
  * no Thumb-2 delay thunk/tail-merge bytes for this DLL (implied
    by the exact shape checks above).

The runtime half (loader behaviour, first-call resolution) is
delay_run.cpp's job; this only inspects the file.
"""
import struct
import sys

THUNK_LDR_IP = 0xE59FC000
TAIL_MERGE = [
    0xE92D480F,  # push {r0, r1, r2, r3, r11, lr}
    0xE1A0100C,  # mov  r1, ip
    0xE59F0010,  # ldr  r0, [pc, #16]
    0xE59FC010,  # ldr  ip, [pc, #16]
    0xE12FFF3C,  # blx  ip
    0xE1A0C000,  # mov  ip, r0
    0xE8BD480F,  # pop  {r0, r1, r2, r3, r11, lr}
    0xE12FFF1C,  # bx   ip
]


def main(path, dll_name):
    data = open(path, "rb").read()
    assert data[:2] == b"MZ", "not a PE file"
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    assert data[pe_off:pe_off + 4] == b"PE\0\0", "no PE signature"
    machine, nsections = struct.unpack_from("<HH", data, pe_off + 4)
    assert machine == 0x1C2, f"machine {machine:#x} != THUMB 0x1c2"
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt = pe_off + 24
    entry_rva = struct.unpack_from("<I", data, opt + 16)[0]
    image_base = struct.unpack_from("<I", data, opt + 28)[0]
    size_of_image = struct.unpack_from("<I", data, opt + 56)[0]
    subsystem = struct.unpack_from("<H", data, opt + 68)[0]
    assert subsystem == 9, f"subsystem {subsystem} != WINDOWS_CE_GUI"
    assert entry_rva % 2 == 0, f"entry RVA {entry_rva:#x} is odd"
    ndirs = struct.unpack_from("<I", data, opt + 92)[0]
    assert ndirs > 13, f"only {ndirs} data directories"
    import_rva = struct.unpack_from("<I", data, opt + 96 + 1 * 8)[0]
    delay_rva, delay_size = struct.unpack_from("<II", data, opt + 96 + 13 * 8)
    assert delay_rva, "no delay import directory"

    sections = []
    sec_off = opt + opt_size
    for i in range(nsections):
        off = sec_off + i * 40
        name = data[off:off + 8].rstrip(b"\0").decode()
        vsize, vaddr, raw_size, raw_ptr = struct.unpack_from(
            "<IIII", data, off + 8)
        sections.append((name, vaddr, max(vsize, raw_size), raw_ptr))
    text = next(s for s in sections if s[0] == ".text")

    def rva_to_off(rva):
        for _name, vaddr, size, raw_ptr in sections:
            if vaddr <= rva < vaddr + size:
                return raw_ptr + (rva - vaddr)
        raise AssertionError(f"RVA {rva:#x} not in any section")

    def rd32_rva(rva):
        return struct.unpack_from("<I", data, rva_to_off(rva))[0]

    def cstr_rva(rva):
        off = rva_to_off(rva)
        end = data.index(b"\0", off)
        return data[off:end].decode()

    # Normal imports must not contain the delay-loaded DLL.
    normal = []
    if import_rva:
        desc = rva_to_off(import_rva)
        while True:
            oft, _ts, _fwd, name_rva, ft = struct.unpack_from(
                "<IIIII", data, desc)
            if oft == 0 and ft == 0:
                break
            normal.append(cstr_rva(name_rva))
            desc += 20
    assert dll_name.lower() not in [n.lower() for n in normal], \
        f"{dll_name} is in the normal import table {normal}"

    # Find the delay descriptor for the named DLL.
    desc_rva = None
    desc = None
    off = rva_to_off(delay_rva)
    while True:
        fields = struct.unpack_from("<IIIIIIII", data, off)
        if not any(fields):
            break
        attrs, name_rva = fields[0], fields[1]
        assert attrs & 1, f"delay descriptor attrs {attrs:#x}: not RVA mode"
        if cstr_rva(name_rva).lower() == dll_name.lower():
            desc_rva = delay_rva + (off - rva_to_off(delay_rva))
            desc = fields
        off += 32
    assert desc is not None, f"no delay descriptor for {dll_name}"
    _attrs, _name, module_rva, iat_rva, int_rva = desc[:5]
    assert module_rva and iat_rva and int_rva, "descriptor field is zero"

    count = 0
    while rd32_rva(int_rva + 4 * count):
        count += 1
    assert count >= 1, "delay INT is empty"

    for i in range(count):
        int_entry = rd32_rva(int_rva + 4 * i)
        slot_va = image_base + iat_rva + 4 * i
        initial = rd32_rva(iat_rva + 4 * i)
        assert initial % 2 == 0, \
            f"IAT[{i}] initial {initial:#x} is odd (Thumb LSB on ARM thunk)"
        thunk_rva = initial - image_base
        assert text[1] <= thunk_rva < text[1] + text[2], \
            f"IAT[{i}] thunk RVA {thunk_rva:#x} not in .text"
        w0, w1, w2 = (rd32_rva(thunk_rva), rd32_rva(thunk_rva + 4),
                      rd32_rva(thunk_rva + 8))
        assert w0 == THUNK_LDR_IP, \
            f"thunk[{i}] word0 {w0:#010x} != ldr ip, [pc, #0]"
        assert w1 & 0xFF000000 == 0xEA000000, \
            f"thunk[{i}] word1 {w1:#010x} is not ARM b"
        assert w2 == slot_va, \
            f"thunk[{i}] literal {w2:#x} != IAT slot VA {slot_va:#x}"
        imm24 = w1 & 0xFFFFFF
        if imm24 & 0x800000:
            imm24 -= 0x1000000
        tail_rva = thunk_rva + 12 + (imm24 << 2)
        assert text[1] <= tail_rva < text[1] + text[2], \
            f"tail-merge RVA {tail_rva:#x} not in .text"
        words = [rd32_rva(tail_rva + 4 * j) for j in range(8)]
        assert words == TAIL_MERGE, \
            f"tail-merge at {tail_rva:#x} is {[hex(w) for w in words]}"
        desc_literal = rd32_rva(tail_rva + 32)
        helper_literal = rd32_rva(tail_rva + 36)
        assert desc_literal == image_base + desc_rva, \
            f"tail-merge descriptor literal {desc_literal:#x} != " \
            f"{image_base + desc_rva:#x}"
        assert image_base <= helper_literal < image_base + size_of_image, \
            f"helper literal {helper_literal:#x} not in image"
        what = (f"ordinal {int_entry & 0xFFFF}" if int_entry & 0x80000000
                else f"name {cstr_rva(int_entry + 2)}")
        print(f"  delay[{i}] {what} thunk={thunk_rva:#x} "
              f"tail={tail_rva:#x} helper={helper_literal:#x}")

    print(f"{path}: OK delay {dll_name} count={count} "
          f"normal_imports={normal} delay_size={delay_size}")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("usage: check_delay_pe.py <exe> <delay-loaded-dll-name>")
    main(sys.argv[1], sys.argv[2])
