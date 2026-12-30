#!/usr/bin/env python3
"""Verify ELF compatibility and symbols of a module against M50_110.sym."""

import subprocess
import sys


def main():
    if len(sys.argv) != 5:
        sys.stderr.write(f"usage: {sys.argv[0]} <readelf> <module.mo> <M50_110.sym> <module name>\n")
        return 2
    readelf, mo_path, sym_path = sys.argv[1], sys.argv[2], sys.argv[3]
    info = "__module_info_" + sys.argv[4]

    with open(sym_path, "r", encoding="utf-8") as f:
        exported = {line.strip().split()[1] for line in f if len(line.strip().split()) >= 2}

    sym_out = subprocess.check_output([readelf, "-sW", mo_path], text=True)
    undef = set()
    defined_globals = set()
    for line in sym_out.splitlines():
        parts = line.split()
        # readelf -sW columns: Num Value Size Type Bind Vis Ndx Name
        if len(parts) >= 8 and parts[4] == "GLOBAL":
            if parts[6] == "UND":
                undef.add(parts[7])
            else:
                defined_globals.add(parts[7])

    missing = sorted(s for s in undef if s not in exported)
    clashes = sorted(s for s in defined_globals if s in exported)

    sec_out = subprocess.check_output([readelf, "-SW", mo_path], text=True)
    bad_sections = [line.strip() for line in sec_out.splitlines() if ".ARM.ex" in line]

    rel_out = subprocess.check_output([readelf, "-rW", mo_path], text=True)
    bad_relocs = []
    for line in rel_out.splitlines():
        parts = line.split()
        if len(parts) < 3:
            continue
        rtype = parts[2]
        sym_name = parts[4] if len(parts) >= 5 else ""
        if rtype == "R_ARM_PREL31":
            bad_relocs.append(f"R_ARM_PREL31 {sym_name}".strip())
        elif rtype in ("R_ARM_CALL", "R_ARM_JUMP24") and sym_name in undef:
            bad_relocs.append(f"{rtype} -> UND {sym_name}")
        elif "MOVW" in rtype or "MOVT" in rtype:
            # ML's tcc loader adds S into the instruction but drops the addend
            # (and MOVT the low-half carry): build with -mword-relocations
            bad_relocs.append(f"{rtype} {sym_name}".strip())

    ok = True
    if missing:
        ok = False
        for s in missing:
            print(f"  MISSING UND SYMBOL: {s}", file=sys.stderr)
    if clashes:
        ok = False
        for s in clashes[:20]:
            print(f"  SYMBOL CLASH WITH CORE: {s}", file=sys.stderr)
        if len(clashes) > 20:
            print(f"  ... and {len(clashes) - 20} more clashes", file=sys.stderr)
    if info not in defined_globals:
        ok = False
        print(f"  MISSING DEFINED GLOBAL: {info}", file=sys.stderr)
    if bad_sections:
        ok = False
        for s in bad_sections:
            print(f"  UNSUPPORTED SECTION FOR ML TCC: {s}", file=sys.stderr)
    if bad_relocs:
        ok = False
        for r in bad_relocs[:20]:
            print(f"  UNSUPPORTED RELOC FOR ML TCC: {r}", file=sys.stderr)

    print(
        f"check_mo_deps: {len(undef)} UND ({len(missing)} missing), "
        f"{len(defined_globals)} GLOBAL defs ({len(clashes)} core clashes), "
        f"{len(bad_sections)} .ARM.ex* sections, {len(bad_relocs)} bad relocs"
    )
    if not ok:
        return 1
    print(f"[PASS] all {len(undef)} external symbols satisfied and ELF verified for {sym_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
