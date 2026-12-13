#!/usr/bin/env python3
"""Static checks for the self-built WinCE DLL sample.

Verifies, without running the binary:
  * Machine 0x1c2, subsystem WINDOWS_CE_GUI, IMAGE_FILE_DLL set,
    AddressOfEntryPoint even (ARM-mode DllMainCRTStartup).
  * Export directory: the dllexport name exports are present, the
    ordinal-only export @7 exists in the address table but not in
    the name table (NONAME), every export RVA is even (ARM mode;
    the pre-mixed.md unconditional |1 would make these odd) and
    points inside .text.  The directory and its address/name
    tables are 4-byte aligned and the ordinal table 2-byte aligned:
    on ARMv5 an unaligned LDR faults or returns the stored word
    rotated, so packed tables after an odd-length DLL name string
    make the CE GetProcAddress read garbage RVAs (dll-run18:
    LoadLibraryW OK, first GetProcAddressA never returned).
  * Base relocation directory present (the DLL will not load at its
    preferred ImageBase in a CE slot; absolute pointers depend on
    .reloc being emitted -- whether the CE loader applies it is the
    QEMU measurement, this only proves we emit it).
  * .exidx present, size a multiple of 8, entries sorted by decoded
    function address (same invariant check_ehabi.py asserts for
    exe images; duplicated here in miniature so the DLL check is
    self-contained).
"""
import struct
import sys

EXPECTED_NAME_EXPORTS = {
    "wince_dll_add",
    "wince_dll_delay_add",
    "wince_dll_state",
    "wince_dll_ctor_count",
    "wince_dll_image_base",
    "wince_dll_hinstance",
    "wince_dll_throw_catch",
    "wince_dll_alloc_checksum",
    # Stage D2 cross-boundary exports.
    "wince_dll_hub_state",
    "wince_dll_hub_debug",
    "wince_dll_dtor_count",
    "wince_dll_uncaught",
    "wince_dll_throw_cross",
    "wince_dll_call_thrower",
    "wince_dll_catch_rethrow",
}

# The exe is the D2 unwind hub: crt0.c dllexport's this one symbol
# from every exe so DLLs can find the registry with
# GetModuleHandleW(NULL) + GetProcAddressA.  --hub-exe mode checks
# an exe image for exactly that (no IMAGE_FILE_DLL requirement).
HUB_EXPORT = "__wince_unwind_hub_v1"
ORDINAL_ONLY = 7
ORDINAL_ONLY_NAME = "wince_dll_ordinal_fn"


def prel31(word, rva):
    off = word & 0x7FFFFFFF
    if off & 0x40000000:
        off -= 0x80000000
    return rva + off


def main(path, hub_exe=False):
    data = open(path, "rb").read()
    assert data[:2] == b"MZ", "not a PE file"
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    assert data[pe_off:pe_off + 4] == b"PE\0\0", "no PE signature"
    machine, nsections = struct.unpack_from("<HH", data, pe_off + 4)
    assert machine == 0x1C2, f"machine {machine:#x} != THUMB 0x1c2"
    characteristics = struct.unpack_from("<H", data, pe_off + 22)[0]
    if hub_exe:
        assert not characteristics & 0x2000, "IMAGE_FILE_DLL set on exe"
    else:
        assert characteristics & 0x2000, "IMAGE_FILE_DLL not set"
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt = pe_off + 24
    entry_rva = struct.unpack_from("<I", data, opt + 16)[0]
    subsystem = struct.unpack_from("<H", data, opt + 68)[0]
    assert subsystem == 9, f"subsystem {subsystem} != WINDOWS_CE_GUI"
    assert entry_rva != 0 and entry_rva % 2 == 0, \
        f"entry RVA {entry_rva:#x} zero or odd (Thumb LSB on ARM code)"
    ndirs = struct.unpack_from("<I", data, opt + 92)[0]
    assert ndirs > 5, "too few data directories"
    export_rva, export_size = struct.unpack_from("<II", data, opt + 96)
    reloc_rva, reloc_size = struct.unpack_from("<II", data, opt + 96 + 5 * 8)
    assert export_rva and export_size, "no export directory"
    if not hub_exe:
        assert reloc_rva and reloc_size, "no base relocation directory"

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

    def section(name):
        for s in sections:
            if s[0] == name:
                return s
        raise AssertionError(f"no {name} section: {[s[0] for s in sections]}")

    _n, text_va, text_size, _p = section(".text")
    assert text_va <= entry_rva < text_va + text_size, \
        "entry RVA outside .text"

    # Export directory (IMAGE_EXPORT_DIRECTORY, 40 bytes).
    eoff = rva_to_off(export_rva)
    (_chars, _ts, _maj, _min, _dll_name, base, nfuncs, nnames,
     addr_funcs, addr_names, addr_ordinals) = struct.unpack_from(
        "<IIHHIIIIIII", data, eoff)
    assert nfuncs >= 1 and nnames >= 1, "empty export table"
    assert export_rva % 4 == 0, \
        f"export directory RVA {export_rva:#x} not 4-byte aligned"
    assert addr_funcs % 4 == 0, \
        f"export address table RVA {addr_funcs:#x} not 4-byte aligned"
    assert addr_names % 4 == 0, \
        f"export name pointer table RVA {addr_names:#x} not 4-byte aligned"
    assert addr_ordinals % 2 == 0, \
        f"export ordinal table RVA {addr_ordinals:#x} not 2-byte aligned"
    func_rvas = [struct.unpack_from("<I", data, rva_to_off(addr_funcs + 4 * i))[0]
                 for i in range(nfuncs)]
    name_to_ordinal = {}
    for i in range(nnames):
        name_rva = struct.unpack_from(
            "<I", data, rva_to_off(addr_names + 4 * i))[0]
        noff = rva_to_off(name_rva)
        end = data.index(b"\0", noff)
        name = data[noff:end].decode()
        idx = struct.unpack_from(
            "<H", data, rva_to_off(addr_ordinals + 2 * i))[0]
        name_to_ordinal[name] = base + idx

    if hub_exe:
        assert HUB_EXPORT in name_to_ordinal, \
            f"hub export {HUB_EXPORT} missing; exports={sorted(name_to_ordinal)}"
    else:
        missing = EXPECTED_NAME_EXPORTS - set(name_to_ordinal)
        assert not missing, f"missing name exports: {sorted(missing)}"
        assert ORDINAL_ONLY_NAME not in name_to_ordinal, \
            f"{ORDINAL_ONLY_NAME} exported by name despite NONAME"
        assert base <= ORDINAL_ONLY < base + nfuncs, \
            f"ordinal {ORDINAL_ONLY} outside export range base={base} n={nfuncs}"

    for ordinal in range(base, base + nfuncs):
        rva = func_rvas[ordinal - base]
        if rva == 0:
            continue  # gap in the ordinal space
        assert rva % 2 == 0, \
            f"export ordinal {ordinal} RVA {rva:#x} odd (Thumb LSB on ARM)"
        assert text_va <= rva < text_va + text_size, \
            f"export ordinal {ordinal} RVA {rva:#x} outside .text"
    if not hub_exe:
        assert func_rvas[ORDINAL_ONLY - base] != 0, \
            f"ordinal {ORDINAL_ONLY} has no function"

    # .exidx sortedness (miniature of check_ehabi.py).
    _n, exidx_va, exidx_size, exidx_ptr = section(".exidx")
    # Virtual size may exceed raw size only by zero padding; use the
    # raw-backed extent for reading entries.
    raw_size = struct.unpack_from(
        "<I", data, sec_off + [s[0] for s in sections].index(".exidx") * 40 + 16)[0]
    size = min(exidx_size, raw_size) if raw_size else exidx_size
    assert size % 8 == 0 and size >= 8, f".exidx size {size} bad"
    prev = -1
    for i in range(size // 8):
        word = struct.unpack_from("<I", data, exidx_ptr + i * 8)[0]
        fn = prel31(word, exidx_va + i * 8)
        # Entries point into .text; the final one may be the
        # __wince_text_end sentinel past .text (observed fn beyond
        # both .text and .exidx section starts).  Sortedness plus
        # staying inside the image is the invariant here;
        # check_ehabi.py does the full decode.
        size_of_image = struct.unpack_from("<I", data, opt + 56)[0]
        assert text_va <= (fn & ~1) < size_of_image, \
            f"exidx[{i}] fn {fn:#x} outside image"
        assert fn >= prev, f"exidx not sorted at {i}: {fn:#x} < {prev:#x}"
        prev = fn

    print(f"{path}: OK entry={entry_rva:#x} exports={nfuncs} "
          f"names={nnames} base={base} exidx={size // 8} reloc={reloc_size}")


if __name__ == "__main__":
    args = sys.argv[1:]
    hub_exe = "--hub-exe" in args
    for p in [a for a in args if a != "--hub-exe"]:
        main(p, hub_exe=hub_exe)
