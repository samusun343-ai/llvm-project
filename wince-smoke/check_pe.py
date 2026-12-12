#!/usr/bin/env python3
"""Static checks for WinCE smoke PE files.

Verifies the properties that made the first CI smoke.exe unrunnable
despite passing header/import greps:
  * AddressOfEntryPoint is even (ARM-mode entry, no Thumb LSB).
    With --thumb (whole-program -mthumb build, design/thumb.md)
    the entry RVA must instead be odd: the Thumb LSB comes from
    the entry symbol value, and an even entry there means the
    loader would start Thumb code in ARM mode.  Everything else
    is identical in both modes -- in particular the import thunk
    stays the ARM form below in a Thumb program too (Thumb
    callers interwork into it via the linker's BL->BLX rewrite),
    so --thumb does not relax the thunk checks.
  * Every import thunk is the ARMv5-executable double-dereference
    form (`ldr ip, [pc, #0]` / `ldr pc, [ip]`) and its literal word
    points at an IAT slot.  The single-dereference form
    (`ldr pc, [pc, #-4]` with an IAT-slot literal) jumps to the IAT
    slot itself and wedged the first non-dllimport coredll call
    (emutls startup); it is rejected explicitly.  That encoding is
    still valid for range-extension thunks, whose literal is a code
    address, not an IAT slot.
  * (Thumb-2 absence is checked by disassembly grep in CI, not by
    byte-pattern scan here: ARM instruction words and literal pools
    contain halfwords matching the movw/movt pattern, so a raw scan
    false-positives on any sufficiently large ARM-mode .text --
    observed when libunwind joined the hello link.)
"""
import struct
import sys


def main(path, thumb=False):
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
    if thumb:
        assert entry_rva % 2 == 1, \
            f"entry RVA {entry_rva:#x} is even (Thumb entry without LSB; " \
            "loader would enter Thumb code in ARM mode)"
    else:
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

    # Delay-load IAT slots (data directory index 13): delay thunks
    # have the same double-dereference shape, with the literal
    # pointing at a delay IAT slot instead of a regular one.
    delay_iat_slots = set()
    if ndirs > 13:
        delay_rva, _ = struct.unpack_from("<II", data, opt + 96 + 13 * 8)
        if delay_rva:
            desc = rva_to_off(delay_rva)
            while True:
                attrs, _name, _handle, delay_iat, delay_int = \
                    struct.unpack_from("<IIIII", data, desc)
                if delay_iat == 0 and delay_int == 0:
                    break
                if not attrs & 1:  # VA form, not RVA form
                    delay_iat -= image_base
                    delay_int -= image_base
                lookup = delay_int or delay_iat
                i = 0
                while struct.unpack_from(
                        "<I", data, rva_to_off(lookup + 4 * i))[0]:
                    delay_iat_slots.add(image_base + delay_iat + 4 * i)
                    i += 1
                desc += 32
    iat_slots |= delay_iat_slots

    text = next(s for s in sections if s[0] == ".text")
    assert text[1] <= (entry_rva & ~1) < text[1] + text[2], \
        f"entry RVA {entry_rva:#x} outside .text"
    _name, vaddr, size, raw_ptr = text
    blob = data[raw_ptr:raw_ptr + size]

    # Import thunks: ldr ip, [pc, #0] ; ldr pc, [ip] ; .word <IAT slot VA>
    thunk = struct.pack("<II", 0xE59FC000, 0xE59CF000)
    # Broken single-dereference form: ldr pc, [pc, #-4] ; .word <IAT slot VA>
    broken = struct.pack("<I", 0xE51FF004)
    found = 0
    for i in range(0, len(blob) - 8, 4):
        if blob[i:i + 8] == thunk:
            target = struct.unpack_from("<I", blob, i + 8)[0]
            assert target in iat_slots, \
                f"thunk at {vaddr + i:#x} literal {target:#x} not an IAT slot"
            found += 1
        elif blob[i:i + 4] == broken:
            target = struct.unpack_from("<I", blob, i + 4)[0]
            assert target not in iat_slots, \
                f"single-dereference import thunk at {vaddr + i:#x} " \
                f"jumps to IAT slot {target:#x} itself"
    assert found >= 1, "no ARM import thunk found in .text"

    print(f"{path}: OK entry={entry_rva:#x} thunks={found} "
          f"imports={len(iat_slots)}"
          + (" thumb" if thumb else ""))


if __name__ == "__main__":
    args = sys.argv[1:]
    thumb = "--thumb" in args
    args = [a for a in args if a != "--thumb"]
    assert args, "usage: check_pe.py [--thumb] <exe>..."
    for p in args:
        main(p, thumb=thumb)
