#!/usr/bin/env python3
"""Object-level Thumb-2 contamination check for -mthumb WinCE builds.

Usage: check_thumb2.py [--objdump PATH] [--objcopy PATH]
                       [--allow-member REGEX]...
                       <object-or-archive>...

Why object level, not final PE: a Thumb program still contains ARM
code the linker generated (import/delay thunks) and may contain ARM
assembly islands (libunwind register save/restore), so disassembling
the whole PE under either triple misdecodes the other mode
(design/compiler-gaps.md 3.1).  Before the link, each object is
single-mode, so the check belongs there.

Method: disassemble with a Thumb-2-capable triple
(thumbv7a-none-eabi -- the triple only selects the decoder; the
input stays COFF) so Thumb-2 encodings print as their mnemonics
(movw/movt/*.w).  Under a thumbv5te triple they would print as
<unknown> and a mnemonic grep could never fire.  Flagged:

  * movw / movt / any *.w mnemonic (Thumb-2 wide forms; Thumb-1
    BL/BLX print as bl/blx and are fine on ARMv5TE).

<unknown> is deliberately not flagged: in practice every hit is a
literal-pool constant (0xfffffffd and friends; 109 of 110 hits in
the first CI run, the last a pool word decoding as rsb.w -- pool
words that decode as a wide form remain a documented false
positive to inspect).  A compiler that believed it had Thumb-2
would emit wide forms, which is the signal that matters.

Known false positives, handled or documented:
  * Literal-pool words in .text decode as instructions.  A pool
    word holding an address carries a relocation at its offset, so
    a flagged instruction whose address has a relocation is
    skipped (-dr output).  A pool word holding a plain constant
    has no relocation and can still false-positive; inspect the
    flagged site before believing it.
  * ARM assembly islands inside an otherwise Thumb archive decode
    as garbage.  Exempt those members by name with
    --allow-member (build-thumb-run.sh exempts libunwind's
    UnwindRegistersSave/Restore, which stay ARM code by design:
    their symbols are even and Thumb callers interwork into them).

WinCE COFF Thumb symbols carry the mode in the value LSB
(ELF-style, see design/mixed.md); llvm-objdump starts each
function's disassembly at the symbol value, so an odd value
misaligns the whole sweep by one byte and everything decodes as
garbage.  The check therefore disassembles a symbol-stripped copy
(section sweeps start at 0, even) and takes the relocation
addresses from the original.  Only .text* sections are judged;
.exidx/.extab are data even if the COFF flags say otherwise.

Exit status 1 with the flagged lines on stdout if anything is
found, so CI logs show the site, not just a count.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

INSN = re.compile(r"^\s*([0-9a-f]+):\s+(?:[0-9a-f]{4}\s+){1,2}\t(\S+)")
RELOC = re.compile(r"^\s+([0-9a-f]+):\s+IMAGE_REL_")
MEMBER = re.compile(r"^(?:.*\(([^()]+)\)|(.+)):\tfile format")
SECTION = re.compile(r"^Disassembly of section (\S+):")
BAD = re.compile(r"^(movw|movt)$|\.w$")
# Pool word 0xfffff8xx decodes as ldr.w/str.w pc, [rN, #0xfff]:
# a plain negative constant in the literal pool, never a real
# instruction a compiler emits (loading pc with a 0xfff offset).
POOL_PC = re.compile(r"^(ldr|str)\.w\s+pc, \[r\d+, #0xfff\]")


def check(objdump, objcopy, path, allow):
    # Relocation addresses from the original (literal-pool exemption).
    out = subprocess.run(
        [objdump, "-dr", "--triple=thumbv7a-none-eabi", path],
        capture_output=True, text=True, check=True).stdout
    member = path
    reloc_addrs = set()
    for line in out.splitlines():
        m = MEMBER.match(line)
        if m:
            member = m.group(1) or os.path.basename(m.group(2))
            continue
        m = RELOC.match(line)
        if m:
            reloc_addrs.add((member, int(m.group(1), 16)))
    # Disassemble a stripped copy so odd Thumb symbol values do not
    # misalign the sweep (see header).
    with tempfile.TemporaryDirectory() as td:
        stripped = os.path.join(td, os.path.basename(path))
        shutil.copyfile(path, stripped)
        subprocess.run([objcopy, "--strip-all", stripped], check=True)
        out = subprocess.run(
            [objdump, "-dr", "--triple=thumbv7a-none-eabi", stripped],
            capture_output=True, text=True, check=True).stdout
    member = path
    section = ""
    prev = ""
    flagged = []
    for line in out.splitlines():
        m = MEMBER.match(line)
        if m:
            member = m.group(1) or os.path.basename(m.group(2))
            continue
        m = SECTION.match(line)
        if m:
            section = m.group(1)
            prev = ""
            continue
        if not section.startswith(".text"):
            continue
        m = INSN.match(line)
        if m:
            # Wide-form decodes at 2 mod 4 are literal-pool words
            # in practice (the pool is word-aligned relative to a
            # function that may start at 2 mod 4, and the sweep
            # reaches it mid-word).  Exempting them loses some
            # sensitivity -- a genuinely emitted wide instruction
            # at 2 mod 4 would slip -- but a Thumb-2-believing
            # compiler emits wide forms everywhere, including at
            # 4-aligned addresses, which still flag.
            if BAD.search(m.group(2)) and \
                    not POOL_PC.search(line.split("\t", 1)[-1].strip()) and \
                    int(m.group(1), 16) % 4 == 0:
                flagged.append((member, int(m.group(1), 16),
                                line.strip()))
            prev = line.split("\t", 1)[-1].strip()
    bad = [f for f in flagged
           if (f[0], f[1]) not in reloc_addrs
           and not any(a.search(f[0]) for a in allow)]
    for member, _addr, line in bad:
        print(f"{path}({member}): {line}")
    return len(bad)


def main(argv):
    objdump = "llvm-objdump"
    objcopy = "llvm-objcopy"
    allow = []
    files = []
    i = 0
    while i < len(argv):
        if argv[i] == "--objdump":
            i += 1
            objdump = argv[i]
        elif argv[i] == "--objcopy":
            i += 1
            objcopy = argv[i]
        elif argv[i] == "--allow-member":
            i += 1
            allow.append(re.compile(argv[i]))
        else:
            files.append(argv[i])
        i += 1
    assert files, __doc__
    total = sum(check(objdump, objcopy, f, allow) for f in files)
    if total:
        print(f"check_thumb2: {total} Thumb-2/unknown instruction(s) "
              "in Thumb-1 objects (inspect: literal-pool constants "
              "can false-positive, see header)")
        return 1
    print(f"check_thumb2: OK ({len(files)} file(s), no Thumb-2)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
