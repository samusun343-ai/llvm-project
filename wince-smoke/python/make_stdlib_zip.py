#!/usr/bin/env python3
"""Build the WinCE CPython stdlib zip (design/python.md).

Usage: make_stdlib_zip.py <Lib-dir> <out.zip> [--compression stored|deflate]

The zip holds the pruned standard library (see EXCLUDED below) as
plain .py sources plus the small data files that sit next to them,
with paths relative to Lib/ so the zip itself can go on sys.path
(zipimport).  Output is deterministic: sorted names, fixed
timestamps, fixed external attributes.

Compression defaults to "stored": the embedded interpreter has no
zlib module yet (zlib is a separate OSS build), and zipimport
cannot read deflated entries without it ("can't decompress data;
zlib not available").  A stored zip of the pruned library is about
10 MB, which a Storage Card holds easily, and stored entries also
avoid decompression work on the device CPU.  Once a zlib module is
linked in, --compression deflate brings the same content to about
2.6 MB with no other change.

Run this with any host Python 3; it only packs files, it does not
compile them (no .pyc: sources keep tracebacks/inspect useful, and
the device compiles on import).
"""

import argparse
import os
import sys
import zipfile

# Top-level Lib entries left out, with the reason each cannot or
# need not run on this target.  Everything else ships.
EXCLUDED = {
    "test",  # CPython's own test suite (~29 MB of the 46 MB Lib)
    "idlelib",  # needs tkinter
    "tkinter",  # needs Tcl/Tk, not present
    "turtledemo",  # needs tkinter
    "ensurepip",  # bundled pip/setuptools wheels; no site-packages
    #             install model on device yet
    "venv",  # creates environments by copying an interpreter binary
    "__phello__",  # demo package (already frozen in the sample)
    "site-packages",  # user modules live in a loose directory on
    #                   the card instead, not inside this zip
    "__pycache__",
}

# Modules the python_run sample imports from the zip; fail loudly
# here rather than on the device if the Lib tree is not what we
# think it is.
REQUIRED = [
    "json/__init__.py",
    "collections/__init__.py",
    "pathlib/__init__.py",
    "re/__init__.py",
    "datetime.py",
    "urllib/parse.py",
    "encodings/cp932.py",
    "encodings/__init__.py",
]


def collect(lib_dir):
    entries = []
    for root, dirs, files in os.walk(lib_dir):
        rel_root = os.path.relpath(root, lib_dir)
        top = rel_root.split(os.sep)[0] if rel_root != "." else ""
        if top in EXCLUDED:
            dirs[:] = []
            continue
        dirs[:] = sorted(d for d in dirs if d not in EXCLUDED)
        for name in sorted(files):
            if name.endswith((".pyc", ".pyo")):
                continue
            full = os.path.join(root, name)
            arc = os.path.relpath(full, lib_dir).replace(os.sep, "/")
            entries.append((arc, full))
    entries.sort()
    return entries


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("lib_dir", help="CPython Lib/ directory")
    parser.add_argument("out_zip", help="output zip path")
    parser.add_argument(
        "--compression",
        choices=["stored", "deflate"],
        default="stored",
        help="stored (default; readable without a zlib module) or deflate",
    )
    args = parser.parse_args(argv)

    if not os.path.isdir(args.lib_dir):
        parser.error("Lib directory not found: %s" % args.lib_dir)
    for rel in REQUIRED:
        if not os.path.isfile(os.path.join(args.lib_dir, rel)):
            print("missing required stdlib file: %s" % rel, file=sys.stderr)
            return 1

    entries = collect(args.lib_dir)
    compression = (
        zipfile.ZIP_STORED
        if args.compression == "stored"
        else zipfile.ZIP_DEFLATED
    )
    total = 0
    with zipfile.ZipFile(args.out_zip, "w", compression) as zf:
        for arc, full in entries:
            with open(full, "rb") as fh:
                data = fh.read()
            info = zipfile.ZipInfo(arc, date_time=(1980, 1, 1, 0, 0, 0))
            info.compress_type = compression
            info.external_attr = 0o644 << 16
            zf.writestr(info, data)
            total += len(data)
    print(
        "%s: %d files, %d bytes raw, %d bytes zip (%s)"
        % (args.out_zip, len(entries), total, os.path.getsize(args.out_zip),
           args.compression)
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
