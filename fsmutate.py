#!/usr/bin/env python3
"""fsmutate.py - deterministic single-field mutation of filesystem images.

Every generated image differs from the base image in exactly ONE field.
Values are derived from the field name + --seed (no RNG state), so the same
seed always produces byte-identical output.

Usage:
  python3 fsmutate.py --fs exfat --base base/exfat.img --out images/exfat
  python3 fsmutate.py --fs ntfs3 --base base/ntfs3.img --out images/ntfs3 --max-per-field 3
  python3 fsmutate.py --fs exfat --list
"""
import argparse
import os
import struct
import sys

WIDTH_FULL = {1: 0xFF, 2: 0xFFFF, 3: 0xFFFFFF, 4: 0xFFFFFFFF, 8: 0xFFFFFFFFFFFFFFFF}


def edge_values(width, seed, maxn):
    full = WIDTH_FULL[width]
    vals = [0, 1, full >> 1, full, full - 1]
    k = seed % len(vals)
    vals = vals[k:] + vals[:k]
    return vals[:maxn]


# ---------------------------------------------------------------- field tables
EXFAT_BOOT = [
    ("jump_boot", 0, 3),
    ("fs_name", 3, 8),
    ("partition_offset", 64, 8),
    ("volume_length", 72, 8),
    ("fat_offset", 80, 4),
    ("fat_length", 84, 4),
    ("cluster_heap_offset", 88, 4),
    ("cluster_count", 92, 4),
    ("root_dir_cluster", 96, 4),
    ("volume_serial", 100, 4),
    ("fs_revision", 104, 2),
    ("volume_flags", 106, 2),
    ("bytes_per_sector_shift", 108, 1),
    ("sectors_per_cluster_shift", 109, 1),
    ("num_fats", 110, 1),
    ("percent_in_use", 112, 1),
    ("boot_signature", 510, 2),
]

NTFS_BOOT = [
    ("bytes_per_sector", 0x0B, 2),
    ("sectors_per_cluster", 0x0D, 1),
    ("reserved_sectors", 0x0E, 2),
    ("media", 0x13, 1),
    ("total_sectors_32", 0x1C, 4),
    ("mft_lcn", 0x20, 8),
    ("mftmirr_lcn", 0x28, 8),
    ("clusters_per_mft_record", 0x30, 1),
    ("clusters_per_index_record", 0x31, 3),
    ("total_sectors_64", 0x40, 8),
]

HFS_BOOT = [
    ("vh_signature", 1024, 2),
    ("vh_version", 1026, 2),
    ("vh_attributes", 1028, 4),
    ("vh_file_count", 1056, 4),
    ("vh_folder_count", 1060, 4),
    ("vh_block_size", 1064, 4),
    ("vh_total_blocks", 1068, 4),
    ("vh_free_blocks", 1072, 4),
    ("vh_next_alloc", 1076, 4),
    ("vh_next_catalog_id", 1088, 4),
    ("vh_write_count", 1092, 4),
]

UDF_FIELDS = [
    ("anchor_tag_location", 256 * 2048 + 12, 4),
    ("anchor_main_vds_len", 256 * 2048 + 16, 4),
    ("anchor_main_vds_loc", 256 * 2048 + 20, 4),
]


# ------------------------------------------------------------ structural parse
def exfat_structural(data):
    """Root directory dirents: file / stream-extension entries."""
    out = []
    try:
        bps = 1 << data[108]
        spc = 1 << data[109]
        heap = struct.unpack_from("<I", data, 88)[0]
        root = struct.unpack_from("<I", data, 96)[0]
        base = (heap + (root - 2) * spc) * bps
    except Exception:
        return out
    count = min(spc * bps // 32, 512)
    for i in range(count):
        p = base + i * 32
        if p + 32 > len(data):
            break
        t = data[p]
        if t == 0x00:
            break
        if t == 0x85:
            out.append(("dirent%d_num_ext" % i, p + 1, 1))
            out.append(("dirent%d_attr" % i, p + 4, 2))
        elif t == 0xC0:
            out.append(("dirent%d_stream_flags" % i, p + 1, 1))
            out.append(("dirent%d_name_len" % i, p + 3, 1))
            out.append(("dirent%d_valid_size" % i, p + 8, 8))
            out.append(("dirent%d_first_cluster" % i, p + 20, 4))
            out.append(("dirent%d_data_len" % i, p + 24, 8))
    # FAT entries for the first clusters: a corrupted FAT is what makes the
    # directory walk itself go wrong.
    try:
        fat_off = struct.unpack_from("<I", data, 80)[0] * bps
        for k in range(1, 8):
            p = fat_off + k * 4
            if p + 4 <= len(data):
                out.append(("fat_entry%d" % k, p, 4))
    except Exception:
        pass
    return out


def ntfs_structural(data):
    """First 8 MFT records and every attribute header in them."""
    out = []
    try:
        bps = struct.unpack_from("<H", data, 0x0B)[0]
        spc = data[0x0D]
        mft_lcn = struct.unpack_from("<Q", data, 0x20)[0]
        cpr = data[0x30]
    except Exception:
        return out
    if bps == 0 or spc == 0:
        return out
    if cpr > 127:
        rec_size = 1 << (256 - cpr) if cpr else 1024
    elif cpr:
        rec_size = cpr * bps * spc
    else:
        rec_size = 1024
    if rec_size <= 0 or rec_size > 65536:
        return out
    base = mft_lcn * bps * spc
    for r in range(8):
        p = base + r * rec_size
        if p + 48 > len(data) or data[p:p + 4] != b"FILE":
            continue
        attrs_off = struct.unpack_from("<H", data, p + 20)[0]
        out.append(("mft%d_usa_ofs" % r, p + 4, 2))
        out.append(("mft%d_usa_count" % r, p + 6, 2))
        out.append(("mft%d_attrs_offset" % r, p + 20, 2))
        out.append(("mft%d_bytes_in_use" % r, p + 24, 4))
        out.append(("mft%d_bytes_allocated" % r, p + 28, 4))
        a = p + attrs_off
        n = 0
        while n < 32 and a + 24 <= min(p + rec_size, len(data)):
            atype = struct.unpack_from("<I", data, a)[0]
            if atype == 0xFFFFFFFF or atype == 0:
                break
            alen = struct.unpack_from("<I", data, a + 4)[0]
            nr = data[a + 8]
            out.append(("mft%d_attr%d_len" % (r, n), a + 4, 4))
            out.append(("mft%d_attr%d_name_len" % (r, n), a + 9, 1))
            out.append(("mft%d_attr%d_name_off" % (r, n), a + 10, 2))
            if nr:
                out.append(("mft%d_attr%d_lowest_vcn" % (r, n), a + 16, 8))
                out.append(("mft%d_attr%d_highest_vcn" % (r, n), a + 24, 8))
                out.append(("mft%d_attr%d_run_off" % (r, n), a + 32, 2))
                out.append(("mft%d_attr%d_data_size" % (r, n), a + 48, 8))
            else:
                out.append(("mft%d_attr%d_value_len" % (r, n), a + 16, 4))
                out.append(("mft%d_attr%d_value_off" % (r, n), a + 20, 2))
            if nr:
                roff = struct.unpack_from("<H", data, a + 32)[0]
                if 0 < roff < alen:
                    out.append(("mft%d_attr%d_runlist0" % (r, n), a + roff, 1))
                    if a + roff + 1 < len(data):
                        out.append(("mft%d_attr%d_runlist1" % (r, n), a + roff + 1, 1))
            if atype == 0x90:  # ATTR_INDEX_ROOT
                vlen = struct.unpack_from("<I", data, a + 16)[0]
                voff = struct.unpack_from("<H", data, a + 20)[0]
                ih = a + voff + 16   # INDEX_ROOT header -> INDEX_HDR
                if a + voff + 32 < len(data) and vlen > 16:
                    out.append(("mft%d_idxroot_de_off" % r, ih + 0, 4))
                    out.append(("mft%d_idxroot_used" % r, ih + 4, 4))
                    out.append(("mft%d_idxroot_total" % r, ih + 8, 4))
                    out.append(("mft%d_idxroot_first_size" % r, ih + 16, 2))
            if alen < 24:
                break
            a += alen
            n += 1
    return out


def hfs_structural(data):
    """Catalog B-tree header node discovered through the volume header fork."""
    out = []
    try:
        bs = struct.unpack_from(">I", data, 1064)[0]
        fork = 1024 + 272
        out.append(("catalog_fork_logical_size", fork + 0, 8))
        out.append(("catalog_fork_clump_size", fork + 8, 4))
        out.append(("catalog_fork_total_blocks", fork + 12, 4))
        start = struct.unpack_from(">I", data, fork + 16)[0]
        blocks = struct.unpack_from(">I", data, fork + 20)[0]
        out.append(("catalog_fork_extent0_start", fork + 16, 4))
        out.append(("catalog_fork_extent0_count", fork + 20, 4))
        if bs and start and blocks:
            node = start * bs
            if node + 512 <= len(data):
                root_node = struct.unpack_from(">I", data, node + 14 + 2)[0]
                node_sz = struct.unpack_from(">H", data, node + 14 + 18)[0]
                if 0 < node_sz <= 32768 and root_node < 100000:
                    rn = start * bs + root_node * node_sz
                    if rn + 64 <= len(data):
                        out.append(("btree_root_num_recs", rn + 10, 2))
                        out.append(("btree_root_rec0_off", rn + node_sz - 2, 2))
                        out.append(("btree_root_rec0_keylen", rn + 14, 2))
                hdr = node + 14
                out.append(("btree_root_node", hdr + 2, 4))
                out.append(("btree_leaf_records", hdr + 6, 4))
                out.append(("btree_node_size", hdr + 18, 2))
                out.append(("btree_max_key_len", hdr + 20, 2))
                out.append(("btree_total_nodes", hdr + 22, 4))
    except Exception:
        return out
    return out


def udf_structural(data):
    out = list(UDF_FIELDS)
    # File entries (tag 261) anywhere in the first 4 MB: informationLength,
    # lengthAllocDescs and icbTag.fileType are the fields the parser trusts.
    limit = min(len(data) - 512, 4 << 20)
    for p in range(0, limit, 512):
        if struct.unpack_from("<H", data, p)[0] != 261:
            continue
        out.append(("fe%d_info_len" % p, p + 56, 8))
        out.append(("fe%d_len_ea" % p, p + 168, 4))
        out.append(("fe%d_len_alloc" % p, p + 172, 4))
        out.append(("fe%d_icb_filetype" % p, p + 16 + 11, 1))
        out.append(("fe%d_icb_flags" % p, p + 16 + 18, 2))
        if len(out) > 400:
            break
    try:
        loc = struct.unpack_from("<I", data, 256 * 2048 + 20)[0]
        ln = struct.unpack_from("<I", data, 256 * 2048 + 16)[0]
    except Exception:
        return out
    for i in range(min(ln, 32)):
        p = loc * 2048 + i * 2048
        if p + 512 > len(data):
            break
        tag_id = struct.unpack_from("<H", data, p)[0]
        out.append(("vds%d_tag_location" % i, p + 12, 4))
        out.append(("vds%d_tag_crc_len" % i, p + 18, 2))
        if tag_id == 5:      # partition descriptor
            out.append(("vds%d_part_start" % i, p + 188, 4))
            out.append(("vds%d_part_length" % i, p + 192, 4))
        elif tag_id == 6:    # logical volume descriptor
            out.append(("vds%d_logical_block_size" % i, p + 212, 4))
        elif tag_id == 8:    # terminating descriptor
            break
    return out


STRUCTURAL = {
    "exfat": exfat_structural,
    "ntfs3": ntfs_structural,
    "hfsplus": hfs_structural,
    "udf": udf_structural,
}
BOOT = {
    "exfat": EXFAT_BOOT,
    "ntfs3": NTFS_BOOT,
    "hfsplus": HFS_BOOT,
    "udf": UDF_FIELDS,
}



def build_pairs(fs, names, seed):
    """Targeted two-field mutations. Returns [(label, [(field, value), ...])]."""
    pairs = []
    if fs == "exfat":
        idx = {}
        for n in names:
            for suf in ("_first_cluster", "_data_len", "_valid_size", "_name_len",
                        "_num_ext"):
                if n.endswith(suf):
                    idx.setdefault(suf[1:], {})[n[:-len(suf)]] = n
        for k, n in idx.get("first_cluster", {}).items():
            if k in idx.get("data_len", {}):
                pairs.append(("pair__%s_first_cluster+data_len" % k,
                              [(n, 0xFFFFFFFF), (idx["data_len"][k], 0xFFFFFFFFFFFFFFFF)]))
            if k in idx.get("valid_size", {}):
                pairs.append(("pair__%s_valid_size+data_len" % k,
                              [(idx["valid_size"][k], 0), (idx["data_len"][k], 0xFFFFFFFFFFFFFFFF)]))
            for fk, fv in idx.get("fat_entry", {}).items():
                pass
        # num_ext (file entry) with the next entry's name_len
        dirents = sorted({n.split("_")[0] for n in names if n.startswith("dirent")},
                         key=lambda s: int(s.replace("dirent", "")))
        for d in dirents:
            if d + "_num_ext" not in names:
                continue
            nxt = [x for x in dirents if int(x.replace("dirent", "")) > int(d.replace("dirent", ""))
                   and x + "_name_len" in names]
            if nxt:
                pairs.append(("pair__%s_num_ext+%s_name_len" % (d, nxt[0]),
                              [(d + "_num_ext", 0xFF), (nxt[0] + "_name_len", 0xFF)]))
        # FAT entry with a stream's first cluster
        fats = [n for n in names if n.startswith("fat_entry")]
        fcs = [n for n in names if n.endswith("_first_cluster")]
        if fats and fcs:
            pairs.append(("pair__%s+%s" % (fats[0], fcs[0]),
                          [(fats[0], 0xFFFFFFFF), (fcs[0], 0xFFFFFFFF)]))
    return pairs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--fs", required=True, choices=sorted(BOOT))
    ap.add_argument("--base", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--max-per-field", type=int, default=4)
    ap.add_argument("--max-images", type=int, default=2000)
    ap.add_argument("--only", default=None, help="only fields containing this substring")
    ap.add_argument("--no-structural", action="store_true")
    ap.add_argument("--pairs", action="store_true", help="emit targeted two-field mutations instead")
    ap.add_argument("--list", action="store_true")
    args = ap.parse_args()

    with open(args.base, "rb") as f:
        base = f.read()

    fields = list(BOOT[args.fs])
    if not args.no_structural:
        fields += STRUCTURAL[args.fs](base)
    seen = set()
    uniq = []
    for name, off, width in fields:
        if name in seen or off + width > len(base):
            continue
        seen.add(name)
        uniq.append((name, off, width))

    if args.only:
        uniq = [f for f in uniq if args.only in f[0]]

    if args.list:
        for name, off, width in uniq:
            print("%-40s off=0x%x width=%d" % (name, off, width))
        return 0

    os.makedirs(args.out, exist_ok=True)
    manifest = os.path.join(args.out, "manifest.tsv")
    if args.pairs:
        pairs = build_pairs(args.fs, {n for n, _, _ in uniq}, args.seed)
        made = 0
        with open(manifest, "w") as mf:
            mf.write("image\tfs\tfield\toffset\twidth\torig\tnew\n")
            for label, changes in pairs:
                buf = bytearray(base)
                parts = []
                for name, val in changes:
                    f = next((x for x in uniq if x[0] == name), None)
                    if not f:
                        break
                    _, off, width = f
                    if val >= (1 << (8 * width)):
                        val = (1 << (8 * width)) - 1
                    buf[off:off + width] = val.to_bytes(width, "little")
                    parts.append("%s=0x%x" % (name, val))
                    mf.write("%s.img\t%s\t%s\t0x%x\t%d\t-\t0x%x\n"
                             % (label, args.fs, name, off, width, val))
                else:
                    with open(os.path.join(args.out, label + ".img"), "wb") as f:
                        f.write(buf)
                    made += 1
        print("wrote %d paired images + %s" % (made, manifest))
        return 0
    made = 0
    with open(manifest, "w") as mf:
        mf.write("image\tfs\tfield\toffset\twidth\torig\tnew\n")
        for name, off, width in uniq:
            orig = int.from_bytes(base[off:off + width], "little")
            for val in edge_values(width, args.seed, args.max_per_field):
                if val == orig:
                    continue
                if made >= args.max_images:
                    break
                buf = bytearray(base)
                buf[off:off + width] = val.to_bytes(width, "little")
                fname = "%s__%s__0x%x.img" % (args.fs, name, val)
                with open(os.path.join(args.out, fname), "wb") as f:
                    f.write(buf)
                mf.write("%s\t%s\t%s\t0x%x\t%d\t0x%x\t0x%x\n"
                         % (fname, args.fs, name, off, width, orig, val))
                made += 1
            if made >= args.max_images:
                break
    print("wrote %d images + %s" % (made, manifest))
    return 0


if __name__ == "__main__":
    sys.exit(main())
