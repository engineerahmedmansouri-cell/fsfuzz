#!/usr/bin/env python3
"""classify.py - turn QEMU serial logs into a verdict table + report.

Verdicts:
  KERNEL_COMPLAINT    kernel printed KASAN/BUG/WARNING/oops/panic -> interesting
  MOUNTED_OPS         mounted and the full operation set ran to OPSDONE
  MOUNTED_OPS_PARTIAL mounted, operations started but did not finish (hang/timeout)
  MOUNTED_NO_OPS      mounted only; the mutated field was never exercised
  REJECTED            mount failed cleanly (correct behaviour)
  NO_BOOT             guest never reached the mount

A KERNEL_COMPLAINT entry also names the last operation reached.

Usage: python3 classify.py --logs logs/exfat-ops --out reports/exfat-ops [--fs exfat]
"""
import argparse
import os
import re
import sys

COMPLAINT = re.compile(
    r"(KASAN|KMSAN|UBSAN|BUG:|kernel BUG|general protection|"
    r"Unable to handle kernel|Oops|Kernel panic|WARNING:|refcount_t|"
    r"slab-out-of-bounds|use-after-free|out-of-bounds|invalid opcode|"
    r"stack-out-of-bounds|corrupted list|list_add corruption)", re.I)

OP = re.compile(r"===OP (\S+)")


def verdict(text):
    if "===BEGIN" not in text:
        return "NO_BOOT", "guest did not reach init", ""
    body = text.split("===BEGIN", 1)[1]
    if "===END" in body:
        body = body.split("===END", 1)[0]
    m = re.search(r"===MOUNT rc=(\d+)", body)
    rc = int(m.group(1)) if m else None
    ops = OP.findall(body)
    done = "===OPSDONE" in body
    dmesg = body.split("---dmesg---", 1)[-1]
    hit = COMPLAINT.search(dmesg)
    last_op = ops[-1] if ops else ""
    if hit:
        detail = ""
        for line in dmesg.splitlines():
            if COMPLAINT.search(line):
                detail = line.strip()[:180]
                break
        where = (" after op '%s'" % last_op) if last_op else " (before any op)"
        return "KERNEL_COMPLAINT", detail + where, last_op
    if rc is None:
        return "NO_BOOT", "no mount result line", ""
    if rc != 0:
        return "REJECTED", "mount rc=%d, clean rejection" % rc, ""
    if done:
        return "MOUNTED_OPS", "%d operations completed, no kernel complaint" % len(ops), ""
    if ops:
        return "MOUNTED_OPS_PARTIAL", "stopped after op '%s' (no complaint)" % last_op, last_op
    return "MOUNTED_NO_OPS", "mount succeeded, no operations ran", ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--logs", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--fs", default="")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    rows = []
    for fn in sorted(os.listdir(args.logs)):
        if not fn.endswith(".log"):
            continue
        with open(os.path.join(args.logs, fn), errors="replace") as f:
            text = f.read()
        v, detail, last_op = verdict(text)
        rows.append((fn[:-4], v, detail, last_op))
    order = {"KERNEL_COMPLAINT": 0, "MOUNTED_OPS_PARTIAL": 1, "MOUNTED_OPS": 2,
             "MOUNTED_NO_OPS": 3, "NO_BOOT": 4, "REJECTED": 5}
    rows.sort(key=lambda r: (order[r[1]], r[0]))
    counts = {}
    for _, v, _, _ in rows:
        counts[v] = counts.get(v, 0) + 1
    tsv = os.path.join(args.out, "results.tsv")
    with open(tsv, "w") as f:
        f.write("image\tverdict\tdetail\tlast_op\n")
        for r in rows:
            f.write("%s\t%s\t%s\t%s\n" % r)
    md = os.path.join(args.out, "report.md")
    with open(md, "w") as f:
        f.write("# %s run\n\nimages: %d\n\n" % (args.fs or "filesystem", len(rows)))
        for k in ("KERNEL_COMPLAINT", "MOUNTED_OPS_PARTIAL", "MOUNTED_OPS",
                  "MOUNTED_NO_OPS", "NO_BOOT", "REJECTED"):
            f.write("- %s: %d\n" % (k, counts.get(k, 0)))
        f.write("\n## KERNEL_COMPLAINT / PARTIAL / OPS\n\n")
        for name, v, detail, _ in rows:
            if v in ("KERNEL_COMPLAINT", "MOUNTED_OPS_PARTIAL", "MOUNTED_OPS"):
                f.write("- `%s` **%s** - %s\n" % (name, v, detail))
        f.write("\nfull table: %s\n" % tsv)
    print("images: %d  %s" % (len(rows), counts))
    print("report: %s" % md)
    return 0


if __name__ == "__main__":
    sys.exit(main())
