#!/usr/bin/env python3
"""Static checks for WinCE smoke PE files.

Verifies the properties that made the first CI smoke.exe unrunnable
despite passing header/import greps:
  * AddressOfEntryPoint is even (ARM-mode entry, no Thumb LSB).
  * Every import thunk is the ARMv5-executable `ldr pc, [pc, #-4]`
    form and its literal word points at an IAT slot.
  * No Thumb-2 movw/movt encoding appears in .text (ARMv5TEJ cannot
    execute Thumb-2). This is a byte-pattern scan; a literal-pool
    word could in principle false-positive, in which case inspect
    the disassembly before weakening the check.
"""
import struct
import sys


def main(path):
    data = open(path, "rb").read()
    assert data[:2] == b"MZ", "not a PE file"
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    assert data[pe_off:pe_off + 4] == b"PE\0\0", "no PE signature"
    machine, nsections = struct.unpack_from("<HH", data, pe_off + 4)
    assert machine == 0x1C2, f"machine {machine:#x} != THUMB 0x1c2 (CE loader rejects ARMNT)"
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt = pe_off + 24
    entry_rva, image_base = struct.unpack_from("<I", data, opt + 16)[0], \
        struct.unpack_from("<I", data, opt + 28)[0]
    subsystem = struct.unpack_from("<H", data, opt + 68)[0]
    assert subsystem == 9, f"subsystem {subsystem} != WINDOWS_CE_GUI"
    assert entry_rva % 2 == 0, \
        f"entry RVA {entry_rva:#x} is odd (Thumb LSB on ARM-mode code)"
    # Data directories: import table is index 1.
    ndirs = struct.unpack_from("<I", data, opt + 92)[0]
    assert ndirs > 1
    import_rva, _ = struct.unpack_from("<II", data, opt + 96 + 8)

    sections = []
    sec_off = opt + opt_size
    for i in range(nsections):
        off = sec_off + i * 40
        name = data[off:off + 8].rstrip(b"\0").decode()
        vsize, vaddr, raw_size, raw_ptr = struct.unpack_from(
            "<IIII", data, off + 8)
        sections.append((name, vaddr, max(vsize, raw_size), raw_ptr))

    def rva_to_off(rva):
        for _name, vaddr, size, raw_ptr in sections:
            if vaddr <= rva < vaddr + size:
                return raw_ptr + (rva - vaddr)
        raise AssertionError(f"RVA {rva:#x} not in any section")

    # Collect IAT slot VAs from the import descriptors.
    iat_slots = set()
    desc = rva_to_off(import_rva)
    while True:
        oft, _ts, _fwd, _name, ft = struct.unpack_from("<IIIII", data, desc)
        if oft == 0 and ft == 0:
            break
        lookup = oft or ft
        i = 0
        while struct.unpack_from("<I", data, rva_to_off(lookup + 4 * i))[0]:
            iat_slots.add(image_base + ft + 4 * i)
            i += 1
        desc += 20
    assert iat_slots, "no imports found"

    text = next(s for s in sections if s[0] == ".text")
    _name, vaddr, size, raw_ptr = text
    blob = data[raw_ptr:raw_ptr + size]

    # Import thunks: ldr pc, [pc, #-4] ; .word <IAT slot VA>
    thunk = struct.pack("<I", 0xE51FF004)
    found = 0
    for i in range(0, len(blob) - 8, 4):
        if blob[i:i + 4] == thunk:
            target = struct.unpack_from("<I", blob, i + 4)[0]
            assert target in iat_slots, \
                f"thunk at {vaddr + i:#x} literal {target:#x} not an IAT slot"
            found += 1
    assert found >= 1, "no ARM import thunk found in .text"

    # Thumb-2 movw/movt halfword patterns (little-endian first halfword
    # 0xF24x/0xF2Cx with second halfword bit15 clear). Scan at 2-byte
    # alignment like a Thumb decoder would.
    for i in range(0, len(blob) - 4, 2):
        hw1, hw2 = struct.unpack_from("<HH", blob, i)
        if hw1 & 0xFBF0 in (0xF240, 0xF2C0) and not hw2 & 0x8000:
            raise AssertionError(
                f"Thumb-2 movw/movt encoding at .text+{i:#x}")
    print(f"{path}: OK entry={entry_rva:#x} thunks={found} "
          f"imports={len(iat_slots)}")


if __name__ == "__main__":
    for p in sys.argv[1:]:
        main(p)
