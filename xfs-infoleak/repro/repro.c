// https://syzkaller.appspot.com/bug?id=1d4f8b9c8d371d1e86c811f88da046ce374d115f
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <endian.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/xattr.h>
#include <linux/loop.h>
#include <linux/fs.h>

#define XFS_IMG_SIZE (32 * 1024 * 1024)

/* XFS v5 on-disk structures */
struct xfs_dsb {
    uint32_t sb_magicnum;        /* 0: 0x58465342 ('XFSB') */
    uint32_t sb_blocksize;       /* 4: 4096 */
    uint64_t sb_dblocks;         /* 8: 8192 */
    uint64_t sb_rblocks;         /* 16: 0 */
    uint64_t sb_rextents;        /* 24: 0 */
    uint8_t  sb_uuid[16];        /* 32: uuid */
    uint64_t sb_logstart;        /* 48: 4096 */
    uint64_t sb_rootino;         /* 56: 64 */
    uint64_t sb_rbmino;          /* 64: 65 */
    uint64_t sb_rsumino;         /* 72: 66 */
    uint32_t sb_rextsize;        /* 80: 1 */
    uint32_t sb_agblocks;        /* 84: 8192 */
    uint32_t sb_agcount;         /* 88: 1 */
    uint32_t sb_rbmblocks;       /* 92: 0 */
    uint32_t sb_logblocks;       /* 96: 4096 */
    uint16_t sb_versionnum;      /* 100: 0xB4A5 */
    uint16_t sb_sectsize;        /* 102: 512 */
    uint16_t sb_inodesize;       /* 104: 512 */
    uint16_t sb_inopblock;       /* 106: 8 */
    char     sb_fname[12];       /* 108: zeroes */
    uint8_t  sb_blocklog;        /* 120: 12 */
    uint8_t  sb_sectlog;         /* 121: 9 */
    uint8_t  sb_inodelog;        /* 122: 9 */
    uint8_t  sb_inopblog;        /* 123: 3 */
    uint8_t  sb_agblklog;        /* 124: 13 */
    uint8_t  sb_rextslog;        /* 125: 0 */
    uint8_t  sb_inprogress;      /* 126: 0 */
    uint8_t  sb_imax_pct;        /* 127: 25 */
    uint64_t sb_icount;          /* 128: 64 */
    uint64_t sb_ifree;           /* 136: 61 */
    uint64_t sb_fdblocks;        /* 144: 4080 */
    uint64_t sb_frextents;       /* 152: 0 */
    uint64_t sb_uquotino;        /* 160: ~0ULL */
    uint64_t sb_gquotino;        /* 168: ~0ULL */
    uint16_t sb_qflags;          /* 176: 0 */
    uint8_t  sb_flags;           /* 178: 0 */
    uint8_t  sb_shared_vn;       /* 179: 0 */
    uint32_t sb_inoalignmt;      /* 180: 8 */
    uint32_t sb_unit;            /* 184: 0 */
    uint32_t sb_width;           /* 188: 0 */
    uint8_t  sb_dirblklog;       /* 192: 0 */
    uint8_t  sb_logsectlog;      /* 193: 0 */
    uint16_t sb_logsectsize;     /* 194: 0 */
    uint32_t sb_logsunit;        /* 196: 0 */
    uint32_t sb_features2;       /* 200: 0x018A */
    uint32_t sb_bad_features2;   /* 204: 0x018A */
    uint32_t sb_features_compat; /* 208: 0 */
    uint32_t sb_features_ro_compat; /* 212: 0 */
    uint32_t sb_features_incompat;  /* 216: 0 */
    uint32_t sb_features_log_incompat; /* 220: 0 */
    uint32_t sb_crc;             /* 224: crc */
    uint32_t sb_spino_align;     /* 228: 0 */
    uint64_t sb_pquotino;        /* 232: ~0ULL */
    uint64_t sb_lsn;             /* 240: 0 */
    uint8_t  sb_meta_uuid[16];   /* 248: uuid */
} __attribute__((packed));

struct xfs_agf {
    uint32_t agf_magicnum;       /* 0: 0x58414746 ('XAGF') */
    uint32_t agf_versionnum;     /* 4: 1 */
    uint32_t agf_seqno;          /* 8: 0 */
    uint32_t agf_length;         /* 12: 8192 */
    uint32_t agf_bno_root;       /* 16: 1 */
    uint32_t agf_cnt_root;       /* 20: 2 */
    uint32_t agf_rmap_root;      /* 24: 0 */
    uint32_t agf_bno_level;      /* 28: 1 */
    uint32_t agf_cnt_level;      /* 32: 1 */
    uint32_t agf_rmap_level;     /* 36: 0 */
    uint32_t agf_flfirst;        /* 40: 1 */
    uint32_t agf_fllast;         /* 44: 0 */
    uint32_t agf_flcount;        /* 48: 0 */
    uint32_t agf_freeblks;       /* 52: 4080 */
    uint32_t agf_longest;        /* 56: 4080 */
    uint32_t agf_btreeblks;      /* 60: 0 */
    uint8_t  agf_uuid[16];       /* 64: uuid */
    uint32_t agf_rmap_blocks;    /* 80: 0 */
    uint32_t agf_refcount_blocks;/* 84: 0 */
    uint32_t agf_refcount_root;  /* 88: 0 */
    uint32_t agf_refcount_level; /* 92: 0 */
    uint64_t agf_spare64[14];    /* 96: 14 * 8 = 112 bytes -> offset 208 */
    uint64_t agf_lsn;            /* 208: 0 */
    uint32_t agf_crc;            /* 216: crc */
    uint32_t agf_spare2;         /* 220: 0 */
} __attribute__((packed));

struct xfs_agi {
    uint32_t agi_magicnum;       /* 0: 0x58414749 ('XAGI') */
    uint32_t agi_versionnum;     /* 4: 1 */
    uint32_t agi_seqno;          /* 8: 0 */
    uint32_t agi_length;         /* 12: 8192 */
    uint32_t agi_count;          /* 16: 64 */
    uint32_t agi_root;           /* 20: 3 */
    uint32_t agi_level;          /* 24: 1 */
    uint32_t agi_freecount;      /* 28: 61 */
    uint32_t agi_newino;         /* 32: 64 */
    uint32_t agi_dirino;         /* 36: ~0U */
    uint32_t agi_unlinked[64];   /* 40: 64 * 4 = 256 bytes -> offset 296 */
    uint8_t  agi_uuid[16];       /* 296: uuid */
    uint32_t agi_crc;            /* 312: crc */
    uint32_t agi_pad32;          /* 316: 0 */
    uint64_t agi_lsn;            /* 320: 0 */
    uint32_t agi_free_root;      /* 328: 0 */
    uint32_t agi_free_level;     /* 332: 0 */
    uint32_t agi_iblocks;        /* 336: 0 */
    uint32_t agi_fblocks;        /* 340: 0 */
} __attribute__((packed));

struct xfs_agfl {
    uint32_t agfl_magicnum;      /* 0: 0x5841464c ('XAFL') */
    uint32_t agfl_seqno;         /* 4: 0 */
    uint8_t  agfl_uuid[16];      /* 8: uuid */
    uint64_t agfl_lsn;           /* 24: 0 */
    uint32_t agfl_crc;           /* 32: crc */
} __attribute__((packed));

struct xfs_btree_sblock {
    uint32_t bb_magic;
    uint16_t bb_level;
    uint16_t bb_numrecs;
    uint32_t bb_leftsib;
    uint32_t bb_rightsib;
    uint64_t bb_blkno;
    uint64_t bb_lsn;
    uint8_t  bb_uuid[16];
    uint32_t bb_owner;
    uint32_t bb_crc;
} __attribute__((packed));

struct xfs_dinode {
    uint16_t di_magic;           /* 0: 0x494e ('IN') */
    uint16_t di_mode;            /* 2 */
    uint8_t  di_version;         /* 4: 3 */
    uint8_t  di_format;          /* 5 */
    uint16_t di_metatype;        /* 6 */
    uint32_t di_uid;             /* 8 */
    uint32_t di_gid;             /* 12 */
    uint32_t di_nlink;           /* 16 */
    uint16_t di_projid_lo;       /* 20 */
    uint16_t di_projid_hi;       /* 22 */
    uint64_t di_v3_pad;          /* 24 */
    uint64_t di_atime;           /* 32 */
    uint64_t di_mtime;           /* 40 */
    uint64_t di_ctime;           /* 48 */
    uint64_t di_size;            /* 56 */
    uint64_t di_nblocks;         /* 64 */
    uint32_t di_extsize;         /* 72 */
    uint32_t di_nextents;        /* 76 */
    uint16_t di_anextents;       /* 80 */
    uint8_t  di_forkoff;         /* 82 */
    int8_t   di_aformat;         /* 83 */
    uint32_t di_dmevmask;        /* 84 */
    uint16_t di_dmstate;         /* 88 */
    uint16_t di_flags;           /* 90 */
    uint32_t di_gen;             /* 92 */
    uint32_t di_next_unlinked;   /* 96 */
    uint32_t di_crc;             /* 100 */
    uint64_t di_changecount;     /* 104 */
    uint64_t di_lsn;             /* 112 */
    uint64_t di_flags2;          /* 120 */
    uint32_t di_cowextsize;      /* 128 */
    uint8_t  di_pad2[12];        /* 132 */
    uint64_t di_crtime;          /* 144 */
    uint64_t di_ino;             /* 152 */
    uint8_t  di_uuid[16];        /* 160 */
} __attribute__((packed));

struct xlog_rec_header {
    uint32_t h_magicno;
    uint32_t h_cycle;
    uint32_t h_version;
    uint32_t h_len;
    uint64_t h_lsn;
    uint64_t h_tail_lsn;
    uint32_t h_crc;
    uint32_t h_prev_block;
    uint32_t h_num_logops;
    uint32_t h_cycle_data[64];
    uint32_t h_fmt;
    uint8_t  h_fs_uuid[16];
    uint32_t h_size;
    uint32_t h_pad0;
    uint8_t  h_reserved[184];
} __attribute__((packed));

struct xlog_op_header {
    uint32_t oh_tid;
    uint32_t oh_len;
    uint8_t  oh_clientid;
    uint8_t  oh_flags;
    uint16_t oh_res2;
} __attribute__((packed));

static const uint8_t fs_uuid[16] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16
};

/* CRC32C (Castagnoli) */
static uint32_t crc32c_tab[256];

static void crc32c_init(void) {
    for (int i = 0; i < 256; i++) {
        uint32_t crc = i;
        for (int j = 0; j < 8; j++) {
            if (crc & 1)
                crc = (crc >> 1) ^ 0x82F63B78;
            else
                crc >>= 1;
        }
        crc32c_tab[i] = crc;
    }
}

static uint32_t xfs_crc32c(uint32_t crc, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    while (len--) {
        crc = (crc >> 8) ^ crc32c_tab[(crc & 0xFF) ^ *p++];
    }
    return crc;
}

static void xfs_calc_cksum(char *buf, size_t len, size_t crc_off) {
    *(uint32_t *)(buf + crc_off) = 0;
    uint32_t crc = xfs_crc32c(~0U, buf, len);
    *(uint32_t *)(buf + crc_off) = ~htole32(crc);
}

static void format_xfs_image(char *img) {
    printf("[*] Formatting XFS v5 AG 0 metadata (rootino = 64, rbmino = 65, rsumino = 66)...\n");

    /* 1. Sector 0: Superblock */
    struct xfs_dsb *sb = (struct xfs_dsb *)img;
    memset(sb, 0, 512);
    sb->sb_magicnum = htobe32(0x58465342); /* 'XFSB' */
    sb->sb_blocksize = htobe32(4096);
    sb->sb_dblocks = htobe64(8192);
    sb->sb_rblocks = 0;
    sb->sb_rextents = 0;
    memcpy(sb->sb_uuid, fs_uuid, 16);
    sb->sb_logstart = htobe64(4096);
    sb->sb_rootino = htobe64(64); /* Cluster-aligned root inode (block 8) */
    sb->sb_rbmino = htobe64(65);  /* Realtime bitmap metadata inode */
    sb->sb_rsumino = htobe64(66); /* Realtime summary metadata inode */
    sb->sb_rextsize = htobe32(1);
    sb->sb_agblocks = htobe32(8192);
    sb->sb_agcount = htobe32(1);
    sb->sb_rbmblocks = 0;
    sb->sb_logblocks = htobe32(4096);
    sb->sb_versionnum = htobe16(0xB4A5);
    sb->sb_sectsize = htobe16(512);
    sb->sb_inodesize = htobe16(512);
    sb->sb_inopblock = htobe16(8);
    sb->sb_blocklog = 12;
    sb->sb_sectlog = 9;
    sb->sb_inodelog = 9;
    sb->sb_inopblog = 3;
    sb->sb_agblklog = 13;
    sb->sb_rextslog = 0;
    sb->sb_inprogress = 0;
    sb->sb_imax_pct = 25;
    sb->sb_icount = htobe64(64);
    sb->sb_ifree = htobe64(61); /* 64 total - 3 allocated: 64, 65, 66 */
    sb->sb_fdblocks = htobe64(4080); /* 4096 - 16 = 4080 free blocks */
    sb->sb_frextents = 0;
    sb->sb_uquotino = htobe64(~0ULL);
    sb->sb_gquotino = htobe64(~0ULL);
    sb->sb_qflags = 0;
    sb->sb_flags = 0;
    sb->sb_shared_vn = 0;
    sb->sb_inoalignmt = htobe32(8);
    sb->sb_unit = 0;
    sb->sb_width = 0;
    sb->sb_dirblklog = 0;
    sb->sb_logsectlog = 0;
    sb->sb_logsectsize = 0;
    sb->sb_logsunit = 0;
    sb->sb_features2 = htobe32(0x018A);
    sb->sb_bad_features2 = htobe32(0x018A);
    sb->sb_features_compat = 0;
    sb->sb_features_ro_compat = 0;
    sb->sb_features_incompat = 0;
    sb->sb_features_log_incompat = 0;
    sb->sb_spino_align = 0;
    sb->sb_pquotino = htobe64(~0ULL);
    sb->sb_lsn = 0;
    memcpy(sb->sb_meta_uuid, fs_uuid, 16);
    xfs_calc_cksum(img + 0x000, 512, 224);

    /* 2. Sector 1: AGF */
    struct xfs_agf *agf = (struct xfs_agf *)(img + 0x200);
    memset(agf, 0, 512);
    agf->agf_magicnum = htobe32(0x58414746); /* 'XAGF' */
    agf->agf_versionnum = htobe32(1);
    agf->agf_seqno = 0;
    agf->agf_length = htobe32(8192);
    agf->agf_bno_root = htobe32(1);
    agf->agf_cnt_root = htobe32(2);
    agf->agf_rmap_root = 0;
    agf->agf_bno_level = htobe32(1);
    agf->agf_cnt_level = htobe32(1);
    agf->agf_rmap_level = 0;
    agf->agf_flfirst = htobe32(1);
    agf->agf_fllast = 0;
    agf->agf_flcount = 0;
    agf->agf_freeblks = htobe32(4080);
    agf->agf_longest = htobe32(4080);
    agf->agf_btreeblks = 0;
    memcpy(agf->agf_uuid, fs_uuid, 16);
    agf->agf_lsn = 0;
    xfs_calc_cksum(img + 0x200, 512, 216);

    /* 3. Sector 2: AGI */
    struct xfs_agi *agi = (struct xfs_agi *)(img + 0x400);
    memset(agi, 0, 512);
    agi->agi_magicnum = htobe32(0x58414749); /* 'XAGI' */
    agi->agi_versionnum = htobe32(1);
    agi->agi_seqno = 0;
    agi->agi_length = htobe32(8192);
    agi->agi_count = htobe32(64);
    agi->agi_root = htobe32(3);
    agi->agi_level = htobe32(1);
    agi->agi_freecount = htobe32(61);
    agi->agi_newino = htobe32(64);
    agi->agi_dirino = htobe32(~0U);
    for (int i = 0; i < 64; i++)
        agi->agi_unlinked[i] = htobe32(~0U);
    memcpy(agi->agi_uuid, fs_uuid, 16);
    agi->agi_lsn = 0;
    xfs_calc_cksum(img + 0x400, 512, 312);

    /* 4. Sector 3: AGFL */
    struct xfs_agfl *agfl = (struct xfs_agfl *)(img + 0x600);
    memset(agfl, 0, 512);
    agfl->agfl_magicnum = htobe32(0x5841464c); /* 'XAFL' */
    agfl->agfl_seqno = 0;
    memcpy(agfl->agfl_uuid, fs_uuid, 16);
    agfl->agfl_lsn = 0;
    for (int i = 9; i < 128; i++)
        ((uint32_t *)(img + 0x600))[i] = htobe32(~0U);
    xfs_calc_cksum(img + 0x600, 512, 32);

    /* 5. Blocks 1..3: Btree Roots */
    /* Block 1 (0x1000): BNOBT - Free space starts at block 16 (4080 blocks) */
    struct xfs_btree_sblock *bno = (struct xfs_btree_sblock *)(img + 0x1000);
    memset(bno, 0, 4096);
    bno->bb_magic = htobe32(0x41423342); /* 'AB3B' */
    bno->bb_level = 0;
    bno->bb_numrecs = htobe16(1);
    bno->bb_leftsib = htobe32(~0U);
    bno->bb_rightsib = htobe32(~0U);
    bno->bb_blkno = htobe64(1 * 8);
    bno->bb_lsn = 0;
    memcpy(bno->bb_uuid, fs_uuid, 16);
    bno->bb_owner = 0;
    uint32_t *bno_rec = (uint32_t *)(img + 0x1000 + 56);
    bno_rec[0] = htobe32(16);
    bno_rec[1] = htobe32(4080);
    xfs_calc_cksum(img + 0x1000, 4096, 52);

    /* Block 2 (0x2000): CNTBT */
    struct xfs_btree_sblock *cnt = (struct xfs_btree_sblock *)(img + 0x2000);
    memset(cnt, 0, 4096);
    cnt->bb_magic = htobe32(0x41423343); /* 'AB3C' */
    cnt->bb_level = 0;
    cnt->bb_numrecs = htobe16(1);
    cnt->bb_leftsib = htobe32(~0U);
    cnt->bb_rightsib = htobe32(~0U);
    cnt->bb_blkno = htobe64(2 * 8);
    cnt->bb_lsn = 0;
    memcpy(cnt->bb_uuid, fs_uuid, 16);
    cnt->bb_owner = 0;
    uint32_t *cnt_rec = (uint32_t *)(img + 0x2000 + 56);
    cnt_rec[0] = htobe32(16);
    cnt_rec[1] = htobe32(4080);
    xfs_calc_cksum(img + 0x2000, 4096, 52);

    /* Block 3 (0x3000): INOBT - Inodes 64..127 */
    struct xfs_btree_sblock *ino = (struct xfs_btree_sblock *)(img + 0x3000);
    memset(ino, 0, 4096);
    ino->bb_magic = htobe32(0x49414233); /* 'IAB3' */
    ino->bb_level = 0;
    ino->bb_numrecs = htobe16(1);
    ino->bb_leftsib = htobe32(~0U);
    ino->bb_rightsib = htobe32(~0U);
    ino->bb_blkno = htobe64(3 * 8);
    ino->bb_lsn = 0;
    memcpy(ino->bb_uuid, fs_uuid, 16);
    ino->bb_owner = 0;
    uint32_t *ino_rec = (uint32_t *)(img + 0x3000 + 56);
    ino_rec[0] = htobe32(64);
    ino_rec[1] = htobe32(61);
    *(uint64_t *)(img + 0x3000 + 56 + 8) = htobe64(~7ULL); /* inodes 64, 65, 66 allocated */
    xfs_calc_cksum(img + 0x3000, 4096, 52);

    /* 6. Blocks 8..15 (0x8000..0xFFFF): 64 v3 Inodes (512 bytes each) */
    /* Root Inode (ino 64 at 0x8000) */
    struct xfs_dinode *root = (struct xfs_dinode *)(img + 0x8000);
    memset(root, 0, 512);
    root->di_magic = htobe16(0x494e); /* 'IN' */
    root->di_mode = htobe16(S_IFDIR | 0755);
    root->di_version = 3;
    root->di_format = 1; /* LOCAL */
    root->di_nlink = htobe32(2);
    root->di_size = htobe64(6);
    root->di_aformat = 2; /* EXTENTS */
    root->di_next_unlinked = htobe32(~0U);
    root->di_ino = htobe64(64);
    memcpy(root->di_uuid, fs_uuid, 16);
    uint8_t *sf = (uint8_t *)root + 176;
    sf[0] = 0; /* count = 0 */
    sf[1] = 0; /* i8count = 0 */
    *(uint32_t *)(sf + 2) = htobe32(64); /* parent = 64 */
    xfs_calc_cksum((char *)root, 512, 100);

    /* Inodes 65 and 66: RT bitmap and summary (regular files) */
    for (int i = 1; i <= 2; i++) {
        struct xfs_dinode *dip = (struct xfs_dinode *)(img + 0x8000 + i * 512);
        memset(dip, 0, 512);
        dip->di_magic = htobe16(0x494e);
        dip->di_mode = htobe16(S_IFREG | 0600);
        dip->di_version = 3;
        dip->di_format = 2; /* EXTENTS */
        dip->di_nlink = htobe32(1);
        dip->di_aformat = 2; /* EXTENTS */
        dip->di_next_unlinked = htobe32(~0U);
        dip->di_ino = htobe64(64 + i);
        memcpy(dip->di_uuid, fs_uuid, 16);
        xfs_calc_cksum((char *)dip, 512, 100);
    }

    /* Inodes 67..127 (inos 67..127, unallocated) */
    for (int i = 3; i < 64; i++) {
        struct xfs_dinode *dip = (struct xfs_dinode *)(img + 0x8000 + i * 512);
        memset(dip, 0, 512);
        dip->di_magic = htobe16(0x494e);
        dip->di_version = 3;
        dip->di_format = 0;
        dip->di_aformat = 2;
        dip->di_next_unlinked = htobe32(~0U);
        dip->di_ino = htobe64(64 + i);
        memcpy(dip->di_uuid, fs_uuid, 16);
        xfs_calc_cksum((char *)dip, 512, 100);
    }

    /* 7. Log Clean Unmount Record at Block 4096 (offset 0x1000000 = 16 MB) */
    struct xlog_rec_header *lh = (struct xlog_rec_header *)(img + 0x1000000);
    memset(lh, 0, 512);
    lh->h_magicno = htobe32(0xFEEDbabe);
    lh->h_cycle = htobe32(1);
    lh->h_version = htobe32(2);
    lh->h_len = htobe32(512);
    lh->h_lsn = htobe64(1ULL << 32);
    lh->h_tail_lsn = htobe64(1ULL << 32);
    lh->h_crc = 0;
    lh->h_prev_block = htobe32(~0U);
    lh->h_num_logops = htobe32(1);
    lh->h_cycle_data[0] = htobe32(1);
    lh->h_fmt = htobe32(1);
    memcpy(lh->h_fs_uuid, fs_uuid, 16);
    lh->h_size = htobe32(32768);

    struct xlog_op_header *oh = (struct xlog_op_header *)(img + 0x1000200);
    memset(oh, 0, 512);
    oh->oh_tid = htobe32(1);
    oh->oh_len = htobe32(4);
    oh->oh_clientid = 1;
    oh->oh_flags = 0x20; /* XLOG_UNMOUNT_TRANS */
    oh->oh_res2 = 0;
    *(uint16_t *)(img + 0x1000200 + sizeof(struct xlog_op_header)) = 0x556e; /* host-endian magic */

    /* Compute CRC for log record: header (328 bytes = XLOG_REC_SIZE) + data (512 bytes) */
    *(uint32_t *)(img + 0x1000000 + 32) = 0;
    uint32_t log_crc = xfs_crc32c(~0U, img + 0x1000000, 328);
    log_crc = xfs_crc32c(log_crc, img + 0x1000200, 512);
    *(uint32_t *)(img + 0x1000000 + 32) = ~htole32(log_crc);

    printf("[+] XFS v5 metadata formatted successfully.\n");
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("[*] Starting reproducer for KMSAN kernel-infoleak in filemap_read...\n");

    crc32c_init();

    /* Step 1: Create shmem backing image */
    int img_fd = memfd_create("xfs_img", 0);
    if (img_fd < 0) {
        printf("[-] Failed to memfd_create: %s\n", strerror(errno));
        exit(1);
    }
    printf("[+] memfd_create successful.\n");

    int res = ftruncate(img_fd, XFS_IMG_SIZE);
    if (res < 0) {
        printf("[-] Failed to ftruncate image: %s\n", strerror(errno));
        close(img_fd);
        exit(1);
    }
    printf("[+] ftruncate image to 32MB successful.\n");

    char *img = mmap(NULL, XFS_IMG_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, img_fd, 0);
    if (img == MAP_FAILED) {
        printf("[-] Failed to mmap image: %s\n", strerror(errno));
        close(img_fd);
        exit(1);
    }
    printf("[+] mmap image successful.\n");

    format_xfs_image(img);

    res = msync(img, XFS_IMG_SIZE, MS_SYNC);
    if (res < 0) {
        printf("[-] Failed to msync image: %s\n", strerror(errno));
        munmap(img, XFS_IMG_SIZE);
        close(img_fd);
        exit(1);
    }
    munmap(img, XFS_IMG_SIZE);
    printf("[+] Image synced to memfd.\n");

    /* Step 2: Attach loop device */
    int loop_ctl_fd = open("/dev/loop-control", O_RDWR);
    if (loop_ctl_fd < 0) {
        printf("[-] Failed to open /dev/loop-control: %s\n", strerror(errno));
        close(img_fd);
        exit(1);
    }
    printf("[+] open /dev/loop-control successful.\n");

    int loop_num = ioctl(loop_ctl_fd, LOOP_CTL_GET_FREE);
    if (loop_num < 0) {
        printf("[-] Failed to ioctl LOOP_CTL_GET_FREE: %s\n", strerror(errno));
        close(loop_ctl_fd);
        close(img_fd);
        exit(1);
    }
    printf("[+] LOOP_CTL_GET_FREE allocated loop%d.\n", loop_num);

    char loop_path[64];
    snprintf(loop_path, sizeof(loop_path), "/dev/loop%d", loop_num);
    int loop_fd = open(loop_path, O_RDWR);
    if (loop_fd < 0) {
        printf("[-] Failed to open %s: %s\n", loop_path, strerror(errno));
        close(loop_ctl_fd);
        close(img_fd);
        exit(1);
    }
    printf("[+] open %s successful.\n", loop_path);

    res = ioctl(loop_fd, LOOP_SET_FD, img_fd);
    if (res < 0) {
        printf("[-] Failed to ioctl LOOP_SET_FD on %s: %s\n", loop_path, strerror(errno));
        close(loop_fd);
        close(loop_ctl_fd);
        close(img_fd);
        exit(1);
    }
    printf("[+] LOOP_SET_FD successful on %s.\n", loop_path);

    /* Close loop_fd before mount() to prevent -EBUSY from bd_writers > 0 */
    close(loop_fd);
    loop_fd = -1;
    close(loop_ctl_fd);
    printf("[+] Closed loop_fd prior to mount.\n");

    /* Step 3: Mount XFS with retry for transient busy conditions */
    mkdir("/tmp/mnt_xfs", 0777);
    int mounted = 0;
    for (int retry = 0; retry < 50; retry++) {
        res = mount(loop_path, "/tmp/mnt_xfs", "xfs", 0, NULL);
        if (res == 0) {
            mounted = 1;
            printf("[+] mount %s on /tmp/mnt_xfs successful.\n", loop_path);
            break;
        }
        if (errno == EBUSY) {
            usleep(50000);
            continue;
        }
        printf("[-] Failed to mount %s on /tmp/mnt_xfs: %s\n", loop_path, strerror(errno));
        break;
    }

    if (!mounted) {
        printf("[-] mount failed permanently.\n");
        loop_fd = open(loop_path, O_RDWR);
        if (loop_fd >= 0) {
            ioctl(loop_fd, LOOP_CLR_FD, 0);
            close(loop_fd);
        }
        close(img_fd);
        exit(1);
    }

    /* Step 4: Convert attribute fork to btree and log uninitialized bb_crc */
    int target_fd = open("/tmp/mnt_xfs/target", O_CREAT | O_RDWR, 0644);
    if (target_fd < 0) {
        printf("[-] Failed to open /tmp/mnt_xfs/target: %s\n", strerror(errno));
        umount("/tmp/mnt_xfs");
        loop_fd = open(loop_path, O_RDWR);
        if (loop_fd >= 0) {
            ioctl(loop_fd, LOOP_CLR_FD, 0);
            close(loop_fd);
        }
        close(img_fd);
        exit(1);
    }

    int spacer_fd = open("/tmp/mnt_xfs/spacer", O_CREAT | O_RDWR, 0644);
    if (spacer_fd < 0) {
        printf("[-] Failed to open /tmp/mnt_xfs/spacer: %s\n", strerror(errno));
        close(target_fd);
        umount("/tmp/mnt_xfs");
        loop_fd = open(loop_path, O_RDWR);
        if (loop_fd >= 0) {
            ioctl(loop_fd, LOOP_CLR_FD, 0);
            close(loop_fd);
        }
        close(img_fd);
        exit(1);
    }

    char val_buf[3500];
    memset(val_buf, 'A', sizeof(val_buf));

    printf("[*] Adding extended attributes to force btree fork conversion...\n");
    for (int i = 0; i < 48; i++) {
        char attr_name[64];
        snprintf(attr_name, sizeof(attr_name), "user.a%02d", i);

        res = setxattr("/tmp/mnt_xfs/target", attr_name, val_buf, sizeof(val_buf), 0);
        if (res < 0) {
            printf("[-] Failed setxattr %s: %s\n", attr_name, strerror(errno));
            break;
        }

        res = fallocate(spacer_fd, 0, (off_t)i * 4096, 4096);
        if (res < 0) {
            printf("[-] Failed fallocate spacer at %d: %s\n", i, strerror(errno));
            break;
        }
    }
    printf("[+] Extended attributes and non-contiguous extents created.\n");

    fsync(target_fd);
    fsync(spacer_fd);
    close(target_fd);
    close(spacer_fd);
    sync();

    /* Read loop device while mounted */
    printf("[*] Reading from %s while mounted...\n", loop_path);
    loop_fd = open(loop_path, O_RDONLY);
    if (loop_fd >= 0) {
        char user_buf[4096];
        for (off_t off = 0; off < XFS_IMG_SIZE; off += 4096) {
            pread(loop_fd, user_buf, sizeof(user_buf), off);
        }
        close(loop_fd);
        loop_fd = -1;
    }

    /* Step 5: Unmount to flush CIL and write log records to loop backing pages */
    int unmounted = 0;
    for (int retry = 0; retry < 20; retry++) {
        res = umount("/tmp/mnt_xfs");
        if (res == 0) {
            unmounted = 1;
            break;
        }
        usleep(50000);
    }

    if (!unmounted) {
        printf("[-] Failed to umount /tmp/mnt_xfs: %s\n", strerror(errno));
        loop_fd = open(loop_path, O_RDWR);
        if (loop_fd >= 0) {
            ioctl(loop_fd, LOOP_CLR_FD, 0);
            close(loop_fd);
        }
        close(img_fd);
        exit(1);
    }
    printf("[+] umount /tmp/mnt_xfs successful; log flushed to loop device.\n");

    /* Step 6: Re-open loop device and trigger KMSAN infoleak by reading into userspace */
    loop_fd = open(loop_path, O_RDWR);
    if (loop_fd < 0) {
        printf("[-] Failed to re-open %s: %s\n", loop_path, strerror(errno));
        close(img_fd);
        exit(1);
    }
    printf("[+] Re-opened %s.\n", loop_path);

    res = ioctl(loop_fd, BLKFLSBUF, 0);
    if (res < 0) {
        printf("[-] Failed to ioctl BLKFLSBUF: %s\n", strerror(errno));
    } else {
        printf("[+] ioctl BLKFLSBUF successful.\n");
    }

    printf("[*] Reading from %s to trigger KMSAN kernel-infoleak in filemap_read...\n", loop_path);
    char user_buf[4096];
    for (off_t off = 0; off < XFS_IMG_SIZE; off += 4096) {
        ssize_t n = pread(loop_fd, user_buf, sizeof(user_buf), off);
        if (n < 0) {
            printf("[-] Failed pread from %s at offset %ld: %s\n", loop_path, (long)off, strerror(errno));
            break;
        }
    }
    printf("[+] Finished forward read from %s.\n", loop_path);

    for (off_t off = XFS_IMG_SIZE - 4096; off >= 0; off -= 4096) {
        ssize_t n = pread(loop_fd, user_buf, sizeof(user_buf), off);
        if (n < 0)
            break;
    }
    printf("[+] Finished reverse read from %s.\n", loop_path);

    /* Also read directly from backing img_fd */
    printf("[*] Reading from img_fd...\n");
    for (off_t off = 0; off < XFS_IMG_SIZE; off += 4096) {
        ssize_t n = pread(img_fd, user_buf, sizeof(user_buf), off);
        if (n < 0)
            break;
    }
    printf("[+] Finished reading from img_fd.\n");

    /* Clean up */
    res = ioctl(loop_fd, LOOP_CLR_FD, 0);
    if (res < 0) {
        printf("[-] Failed to ioctl LOOP_CLR_FD: %s\n", strerror(errno));
    } else {
        printf("[+] LOOP_CLR_FD detached successfully.\n");
    }
    close(loop_fd);
    close(img_fd);

    printf("[+] Reproducer completed successfully.\n");
    return 0;
}
