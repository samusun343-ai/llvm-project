#!/usr/bin/env python3
"""Static checks for the WinCE EHABI smoke PE file.

Verifies, without running the binary (its personality/__cxa_* are
stubs, see ehabi_stubs.c):
  * .exidx and .extab sections exist; .exidx size is a multiple of 8.
  * Every exidx entry's prel31 decodes to a function address inside
    .text, and entries are in non-decreasing function-address order
    (the unwinder binary-searches the table; this is what LLD's
    sortExidxTable must guarantee even though ehabi_c.c defines its
    functions in reverse .text order).
  * Second words are one of: EXIDX_CANTUNWIND (0x1), inline
    compact-model opcodes (bit 31 set), or a prel31 into .extab.
  * At least one .extab entry is generic-model: its first word is a
    prel31 personality reference into .text. (Compact pr1/pr2
    entries start with 0x81/0x82 in the low byte instead.)
  * __exidx_start/__exidx_end in the COFF symbol table match the
    .exidx section bounds exactly.
  * __wince_text_start/__wince_text_end, when present in the symbol
    table (libunwind references them; the stub smoke may not), bound
    the .text section: start at its first chunk, end inside it.
    libunwind rejects PCs outside these bounds so a foreign frame
    above the image cannot alias the last .exidx entry.
"""
import struct
import sys


def prel31(word, rva):
    off = word & 0x7FFFFFFF
    if off & 0x40000000:
        off -= 0x80000000
    return rva + off


def main(path, require_symbols=False, thumb=False):
    data = open(path, "rb").read()
    assert data[:2] == b"MZ", "not a PE file"
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    assert data[pe_off:pe_off + 4] == b"PE\0\0", "no PE signature"
    machine, nsections = struct.unpack_from("<HH", data, pe_off + 4)
    assert machine == 0x1C2, f"machine {machine:#x} != THUMB 0x1c2 (CE loader rejects ARMNT)"
    symtab_ptr, nsyms = struct.unpack_from("<II", data, pe_off + 12)
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt = pe_off + 24
    subsystem = struct.unpack_from("<H", data, opt + 68)[0]
    assert subsystem == 9, f"subsystem {subsystem} != WINDOWS_CE_GUI"

    sections = []
    sec_off = opt + opt_size
    for i in range(nsections):
        off = sec_off + i * 40
        name = data[off:off + 8].rstrip(b"\0").decode()
        vsize, vaddr, raw_size, raw_ptr = struct.unpack_from(
            "<IIII", data, off + 8)
        sections.append((name, vaddr, vsize, raw_size, raw_ptr))

    def section(name):
        for s in sections:
            if s[0] == name:
                return s
        raise AssertionError(f"no {name} section in {path}: "
                             f"{[s[0] for s in sections]}")

    text = section(".text")
    exidx = section(".exidx")
    extab = section(".extab")
    _, text_va, text_vs, _, _ = text
    _, exidx_va, exidx_vs, exidx_raw, exidx_ptr = exidx
    _, extab_va, extab_vs, extab_raw, extab_ptr = extab
    assert exidx_vs % 8 == 0, f".exidx size {exidx_vs} not multiple of 8"
    assert exidx_vs >= 8, ".exidx is empty"
    assert extab_vs >= 4, ".extab is empty"

    kinds = {"cantunwind": 0, "inline": 0, "extab": 0}
    odd_fn = 0  # Thumb functions: exidx prel31 must carry the LSB
                # so landing pads resume in Thumb mode (mixed.md)
    prev_fn = -1
    count = exidx_vs // 8
    extab_targets = []
    for i in range(count):
        entry_rva = exidx_va + i * 8
        w0, w1 = struct.unpack_from("<II", data, exidx_ptr + i * 8)
        assert not w0 & 0x80000000, f"entry {i}: fn word bit31 set"
        fn = prel31(w0, entry_rva)
        assert text_va <= fn < text_va + text_vs, \
            f"entry {i}: fn RVA {fn:#x} outside .text"
        odd_fn += fn & 1
        assert fn >= prev_fn, \
            f"entry {i}: fn RVA {fn:#x} < previous {prev_fn:#x} (unsorted)"
        prev_fn = fn
        if w1 == 0x1:
            kinds["cantunwind"] += 1
        elif w1 & 0x80000000:
            kinds["inline"] += 1
        else:
            target = prel31(w1, entry_rva + 4)
            assert extab_va <= target < extab_va + extab_vs, \
                f"entry {i}: extab target {target:#x} outside .extab"
            kinds["extab"] += 1
            extab_targets.append(target)
    assert kinds["extab"] >= 1, "no extab-referencing exidx entry"

    # Generic-model personality reference: an extab entry whose first
    # word is a prel31 into .text (compact entries start 0x81/0x82).
    personalities = 0
    for target in extab_targets:
        off = extab_ptr + (target - extab_va)
        (w,) = struct.unpack_from("<I", data, off)
        if w & 0xFF in (0x81, 0x82):
            continue
        if not w & 0x80000000:
            pers = prel31(w, target)
            if text_va <= pers < text_va + text_vs:
                personalities += 1
    assert personalities >= 1, \
        "no generic-model personality prel31 into .text found in .extab"

    if thumb:
        # Whole-program -mthumb: compiled functions are Thumb, so
        # their exidx entries must point at odd addresses.  A few
        # even entries are legitimate (ARM assembly islands such
        # as libunwind register save/restore, linker thunks), so
        # require a majority, not all.
        assert odd_fn * 2 > count, \
            f"only {odd_fn}/{count} exidx entries point at odd " \
            "(Thumb) function addresses"

    # __exidx_start/__exidx_end from the COFF symbol table. The
    # symbol table is only written with /debug:symtab (which also
    # disables GC), so CI links twice: once normally for the table
    # checks above, once with --symbols for the bounds check.
    if not (symtab_ptr and nsyms):
        assert not require_symbols, "no COFF symbol table"
        print(f"{path}: OK exidx_entries={count} kinds={kinds} "
              f"odd_fn={odd_fn} "
              f"extab_bytes={extab_vs} personalities={personalities} "
              f"exidx=[{exidx_va:#x},{exidx_va + exidx_vs:#x}) "
              f"(symbols not checked)")
        return
    strtab_off = symtab_ptr + nsyms * 18
    (strtab_size,) = struct.unpack_from("<I", data, strtab_off)
    found = {}
    i = 0
    while i < nsyms:
        off = symtab_ptr + i * 18
        name_bytes = data[off:off + 8]
        value, secnum = struct.unpack_from("<Ih", data, off + 8)
        naux = data[off + 17]
        if name_bytes[:4] == b"\0\0\0\0":
            (stroff,) = struct.unpack_from("<I", name_bytes, 4)
            end = data.index(b"\0", strtab_off + stroff)
            name = data[strtab_off + stroff:end].decode()
        else:
            name = name_bytes.rstrip(b"\0").decode()
        if name in ("__exidx_start", "__exidx_end",
                    "__wince_text_start", "__wince_text_end"):
            assert 1 <= secnum <= nsections, \
                f"{name}: bad section number {secnum}"
            found[name] = sections[secnum - 1][1] + value
        i += 1 + naux
    assert found.get("__exidx_start") == exidx_va, \
        f"__exidx_start {found.get('__exidx_start')} != .exidx VA {exidx_va:#x}"
    assert found.get("__exidx_end") == exidx_va + exidx_vs, \
        f"__exidx_end {found.get('__exidx_end')} != .exidx end " \
        f"{exidx_va + exidx_vs:#x}"
    # Text bounds are only required when the link referenced them
    # (libunwind does; the stub smoke does not, and an unreferenced
    # synthetic need not reach the symbol table).  When present they
    # must bracket every function in the table: the start is the
    # first .text chunk (at the section VA unless alignment padding
    # precedes it) and the end is the last chunk's end, inside the
    # section (trailing padding may follow it).
    if "__wince_text_start" in found or "__wince_text_end" in found:
        tstart = found.get("__wince_text_start")
        tend = found.get("__wince_text_end")
        assert tstart is not None and tend is not None, \
            f"text bounds incomplete: start={tstart} end={tend}"
        assert text_va <= tstart < text_va + text_vs, \
            f"__wince_text_start {tstart:#x} outside .text"
        assert tstart < tend <= text_va + text_vs, \
            f"__wince_text_end {tend:#x} not in ({tstart:#x}, " \
            f"{text_va + text_vs:#x}]"
        assert tstart <= prev_fn < tend, \
            f"last exidx fn {prev_fn:#x} outside text bounds " \
            f"[{tstart:#x}, {tend:#x})"

    if thumb:
        # Whole-program -mthumb: compiled functions are Thumb, so
        # their exidx entries must point at odd addresses.  A few
        # even entries are legitimate (ARM assembly islands such
        # as libunwind register save/restore, linker thunks), so
        # require a majority, not all.
        assert odd_fn * 2 > count, \
            f"only {odd_fn}/{count} exidx entries point at odd " \
            "(Thumb) function addresses"
    print(f"{path}: OK exidx_entries={count} kinds={kinds} "
          f"odd_fn={odd_fn} "
          f"extab_bytes={extab_vs} personalities={personalities} "
          f"exidx=[{exidx_va:#x},{exidx_va + exidx_vs:#x})")


if __name__ == "__main__":
    args = sys.argv[1:]
    require = "--symbols" in args
    thumb = "--thumb" in args
    for p in args:
        if p not in ("--symbols", "--thumb"):
            main(p, require, thumb)
