#!/usr/bin/env python3
"""
Combines object files of a libretro core into a single relocatable ELF object,
localizes all internal symbols (preventing cross-core symbol collisions),
and prefixes the 25 standard retro_* ABI symbols with `<prefix>_`.
"""
import subprocess
import sys
import os
import tempfile

def main():
    if len(sys.argv) < 6:
        print("Usage: localize_core.py <ld> <objcopy> <prefix> <symbols_file> <output.o> <input1.o> ...", file=sys.stderr)
        sys.exit(2)

    ld_bin = sys.argv[1]
    objcopy_bin = sys.argv[2]
    prefix = sys.argv[3]
    sym_file = sys.argv[4]
    out_obj = sys.argv[5]
    in_objs = sys.argv[6:]

    with open(sym_file, "r", encoding="utf-8") as f:
        symbols = [line.strip() for line in f if line.strip()]

    os.makedirs(os.path.dirname(os.path.abspath(out_obj)), exist_ok=True)

    with tempfile.TemporaryDirectory() as tmpdir:
        combined = os.path.join(tmpdir, "combined.o")
        localized = os.path.join(tmpdir, "localized.o")
        redef_file = os.path.join(tmpdir, "redefine.txt")
        keep_file = os.path.join(tmpdir, "keep.txt")

        with open(keep_file, "w", encoding="utf-8") as f:
            for s in symbols:
                f.write(f"{s}\n")

        with open(redef_file, "w", encoding="utf-8") as f:
            for s in symbols:
                f.write(f"{s} {prefix}_{s}\n")

        # Step 1: Partial link all core objects into one relocatable .o
        subprocess.run([ld_bin, "-r", "-o", combined] + in_objs, check=True)

        # Preserve ALL weak C++ COMDAT symbols (W/V/u) so ELF COMDAT group deduplication
        # works cleanly across C++ cores and the host binary; only strong internal symbols
        # are localized.
        nm_bin = objcopy_bin.replace("objcopy", "nm")
        nm_out = subprocess.check_output([nm_bin, "--defined-only", combined], text=True)
        with open(keep_file, "a", encoding="utf-8") as kf:
            for line in nm_out.splitlines():
                parts = line.split()
                if len(parts) >= 3 and parts[1] in ("W", "V", "u"):
                    kf.write(f"{parts[2]}\n")

        # Step 2: Hide every defined global symbol EXCEPT the 25 retro_* entry points
        # and weak C++ stdlib COMDAT symbols.
        subprocess.run([
            objcopy_bin,
            f"--keep-global-symbols={keep_file}",
            combined,
            localized,
        ], check=True)

        # Step 3: Prefix retro_* -> <prefix>_retro_*
        subprocess.run([
            objcopy_bin,
            f"--redefine-syms={redef_file}",
            localized,
            out_obj,
        ], check=True)

if __name__ == "__main__":
    main()
