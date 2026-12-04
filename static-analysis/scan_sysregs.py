#!/usr/bin/env python3
"""Linear-scan ARM64 PE images for MSR/MRS to IMPLEMENTATION DEFINED system registers.

IMP-DEF space (Arm ARM D18.3): op0=3, CRn=11 or CRn=15 (any op1/CRm/op2).
MSR/MRS (register) encoding: bits[31:22]=0b1101010100, L=bit21 (1=MRS read),
bit20=1, o0=bit19 (op0=2+o0), op1=[18:16], CRn=[15:12], CRm=[11:8], op2=[7:5], Rt=[4:0].

Linear sweep over executable sections: data embedded in code can yield false
positives. Functions are resolved via .pdata (ARM64 RUNTIME_FUNCTION).

Usage: scan_sysregs.py IMAGE [--all] [--json out.json]
  --all   report every op0=3 sysreg access, not just IMP-DEF.
"""
import argparse
import collections
import json
import struct
import sys
from bisect import bisect_right

IMAGE_SCN_MEM_EXECUTE = 0x20000000

# Architecturally-encoded registers whose *contents* are IMPLEMENTATION DEFINED.
# Apple's TSO bit lives in ACTLR_EL1, so these must be watched too.
WATCH = {
    "s3_0_c1_c0_1": "ACTLR_EL1",
    "s3_4_c1_c0_1": "ACTLR_EL2",
    "s3_6_c1_c0_1": "ACTLR_EL3",
    "s3_5_c1_c0_1": "ACTLR_EL12",
}


def parse_pe(buf):
    if buf[:2] != b"MZ":
        raise ValueError("not MZ")
    pe = struct.unpack_from("<I", buf, 0x3C)[0]
    if buf[pe:pe + 4] != b"PE\0\0":
        raise ValueError("not PE")
    machine, nsec, timestamp = struct.unpack_from("<HHI", buf, pe + 4)
    opt_size = struct.unpack_from("<H", buf, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from("<H", buf, opt)[0]
    if magic != 0x20B:
        raise ValueError("not PE32+")
    image_base = struct.unpack_from("<Q", buf, opt + 24)[0]
    size_of_image = struct.unpack_from("<I", buf, opt + 56)[0]
    ndd = struct.unpack_from("<I", buf, opt + 108)[0]
    dd = [struct.unpack_from("<II", buf, opt + 112 + 8 * i) for i in range(ndd)]
    secs = []
    so = opt + opt_size
    for i in range(nsec):
        name, vsize, va, rawsize, rawptr = struct.unpack_from("<8sIIII", buf, so + 40 * i)
        chars = struct.unpack_from("<I", buf, so + 40 * i + 36)[0]
        secs.append(dict(name=name.rstrip(b"\0").decode(errors="replace"), vsize=vsize, va=va,
                         rawsize=rawsize, rawptr=rawptr, chars=chars))
    return dict(machine=machine, timestamp=timestamp, image_base=image_base,
                size_of_image=size_of_image, dd=dd, secs=secs)


def rva_to_off(pe, rva):
    for s in pe["secs"]:
        if s["va"] <= rva < s["va"] + max(s["vsize"], s["rawsize"]):
            return s["rawptr"] + (rva - s["va"])
    return None


def load_pdata(buf, pe):
    # Exception directory = index 3
    if len(pe["dd"]) <= 3:
        return []
    rva, size = pe["dd"][3]
    off = rva_to_off(pe, rva)
    if not off or not size:
        return []
    starts = []
    for i in range(size // 8):
        begin, unwind = struct.unpack_from("<II", buf, off + 8 * i)
        starts.append(begin)
    starts.sort()
    return starts


def regname(op0, op1, crn, crm, op2):
    return f"s{op0}_{op1}_c{crn}_c{crm}_{op2}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--json")
    a = ap.parse_args()

    buf = open(a.image, "rb").read()
    pe = parse_pe(buf)
    if pe["machine"] != 0xAA64:
        print(f"warning: machine=0x{pe['machine']:x} (not ARM64)", file=sys.stderr)
    funcs = load_pdata(buf, pe)
    base = pe["image_base"]

    hits = []
    for s in pe["secs"]:
        if not (s["chars"] & IMAGE_SCN_MEM_EXECUTE):
            continue
        data = buf[s["rawptr"]:s["rawptr"] + min(s["rawsize"], s["vsize"] or s["rawsize"])]
        for i in range(0, len(data) - 3, 4):
            ins = struct.unpack_from("<I", data, i)[0]
            if (ins & 0xFFD00000) != 0xD5100000:
                continue
            L = (ins >> 21) & 1
            op0 = 2 + ((ins >> 19) & 1)
            op1 = (ins >> 16) & 7
            crn = (ins >> 12) & 0xF
            crm = (ins >> 8) & 0xF
            op2 = (ins >> 5) & 7
            rt = ins & 0x1F
            impdef = op0 == 3 and crn in (11, 15)
            watched = regname(op0, op1, crn, crm, op2) in WATCH
            impdef = impdef or watched
            if not impdef and not (a.all and op0 == 3):
                continue
            rva = s["va"] + i
            fi = bisect_right(funcs, rva) - 1
            fstart = funcs[fi] if fi >= 0 else None
            hits.append(dict(rva=rva, va=base + rva, sec=s["name"], dir="R" if L else "W",
                             reg=regname(op0, op1, crn, crm, op2), rt=rt, impdef=impdef,
                             func_rva=fstart))

    print(f"# {a.image}")
    print(f"# machine=0x{pe['machine']:x} timestamp=0x{pe['timestamp']:08x} "
          f"SizeOfImage=0x{pe['size_of_image']:x} base=0x{base:x} pdata_funcs={len(funcs)}")
    summary = collections.defaultdict(lambda: {"R": 0, "W": 0, "funcs": set()})
    for h in hits:
        e = summary[h["reg"]]
        e[h["dir"]] += 1
        e["funcs"].add(h["func_rva"])
    print(f"# {len(hits)} hits, {len(summary)} distinct registers")
    print(f"{'register':<22}{'W':>6}{'R':>6}{'funcs':>7}  impdef")
    for reg, e in sorted(summary.items(), key=lambda x: (-x[1]["W"], x[0])):
        imp = reg.split("_")[2] in ("c11", "c15")
        tag = WATCH.get(reg, "*" if imp else "")
        print(f"{reg:<22}{e['W']:>6}{e['R']:>6}{len(e['funcs']):>7}  {tag}")
    print("\n# writes (MSR) to IMP-DEF registers")
    for h in hits:
        if h["impdef"] and h["dir"] == "W":
            fs = f"func@0x{base + h['func_rva']:x}" if h["func_rva"] is not None else "func@?"
            nm = WATCH.get(h["reg"], h["reg"])
            print(f"  0x{h['va']:x}  {h['sec']:<8} msr {nm}, x{h['rt']}   {fs}")
    if a.json:
        json.dump(dict(image=a.image, pe={k: v for k, v in pe.items() if k != "secs"}, hits=hits),
                  open(a.json, "w"), indent=1, default=lambda o: list(o) if isinstance(o, set) else o)


if __name__ == "__main__":
    main()
