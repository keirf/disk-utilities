/*
 * disk/wizmo.c
 *
 * Custom formats for Wizmo.
 *
 * Written in 2025 by Keith Krellwitz
 *
 * RAW TRACK LAYOUT, TRKTYP_wizmo_a / TRKTYP_wizmo_b:
 *  u16 Sync :: 0x4489 (a), 0x4509 (b)
 *  u32 Signature :: 0x89aa89aa (a), 0x890a890a (b)
 *  u16 dat[5500/2]   (each word even/odd)
 *  u16 Checksum      (even/odd, 16-bit sum of data words)
 *
 * RAW TRACK LAYOUT, TRKTYP_wizmo_boot (boot loader at $1702, no checksum):
 *  u16 Sync :: 0x4489
 *  u32 Signature :: 0x89aa89aa
 *  u32 dat[5500/2]   (each word as odd/even raw words, AmigaDOS style)
 *
 * TRKTYP_wizmo_boot data layout:
 *  u8 data[5500]
 *
 * RAW TRACK LAYOUT, TRKTYP_wizmo_boot_dual (Amiga/Atari ST boot track):
 *  see the comment above the wizmo_boot_dual handler below.
 *
 * RAW TRACK LAYOUT, TRKTYP_wizmo_c (sizes in raw MFM bytes):
 *  u16 Sync :: 0x4509
 *      8  Checksum (u32, MFM, 32-bit sum of all data words)
 *     84  Fill (42 x 0xF7)
 *  10 sectors (the loader reads only the checksum and the data):
 *      6  3 x 0x4489, then 0xFE, cyl, head, sector (1-10), 2, CRC16
 *     68  Fill (34 x 0xF7)
 *      6  3 x 0x4489, then 0xFB
 *   1024  512 data bytes, MFM, then CRC16-CCITT (as IBM, sync included)
 *     68  Fill (34 x 0xF7); 444 after the last sector
 *
 * TRKTYP_wizmo_c data layout:
 *  u8 sector_data[10][512]
 */

#include <libdisk/util.h>
#include <private/disk.h>

struct wizmo_info {
    uint16_t sync;
    uint32_t sig;
};

static void *wizmo_write_raw(
    struct disk *d, unsigned int tracknr, struct stream *s)
{
    struct track_info *ti = &d->di->track[tracknr];
    const struct wizmo_info *info = handlers[ti->type]->extra_data;

    while (stream_next_bit(s) != -1) {

        uint16_t raw[2], csum, sum;
        uint16_t dat[ti->bytes_per_sector/2];

        unsigned int i;
        char *block;

        /* sync */
        if ((uint16_t)s->word != info->sync)
            continue;
        ti->data_bitoff = s->index_offset_bc - 15;

        if (stream_next_bits(s, 32) == -1)
            goto fail;
        if (s->word != info->sig)
            continue;

        /* data */
        for (i = sum = 0; i < ti->bytes_per_sector/2; i++) {
            if (stream_next_bytes(s, raw, 4) == -1)
                goto fail;
            mfm_decode_bytes(bc_mfm_even_odd, 2, raw, &dat[i]);
            sum += be16toh(dat[i]);
        }

        /* Read data checksum. */
        if (stream_next_bytes(s, raw, 4) == -1)
            goto fail;
        mfm_decode_bytes(bc_mfm_even_odd, 2, raw, &csum);
        if (be16toh(csum) != sum)
            continue;

        stream_next_index(s);
        ti->total_bits = 102000;
        block = memalloc(ti->len);
        memcpy(block, dat, ti->len);
        set_all_sectors_valid(ti);
        return block;
    }

fail:
    return NULL;
}

static void wizmo_read_raw(
    struct disk *d, unsigned int tracknr, struct tbuf *tbuf)
{
    struct track_info *ti = &d->di->track[tracknr];
    uint16_t sum, *dat = (uint16_t *)ti->dat;
    const struct wizmo_info *info = handlers[ti->type]->extra_data;
    unsigned int i;

    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 16, info->sync);
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, info->sig);

    for (i = sum = 0; i < ti->bytes_per_sector/2; i++) {
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm_even_odd, 16, be16toh(dat[i]));
        sum += be16toh(dat[i]);
    }

    tbuf_bits(tbuf, SPEED_AVG, bc_mfm_even_odd, 16, sum);
}

struct track_handler wizmo_a_handler = {
    .bytes_per_sector = 5500,
    .nr_sectors = 1,
    .write_raw = wizmo_write_raw,
    .read_raw = wizmo_read_raw,
    .extra_data = & (struct wizmo_info) {
        .sync = 0x4489,
        .sig = 0x89aa89aa
        }
};

struct track_handler wizmo_b_handler = {
    .bytes_per_sector = 5500,
    .nr_sectors = 1,
    .write_raw = wizmo_write_raw,
    .read_raw = wizmo_read_raw,
    .extra_data = & (struct wizmo_info) {
        .sync = 0x4509,
        .sig = 0x890a890a
        }
};

/*
 * wizmo_boot: the track read by the boot loader. The loader waits for sync
 * 0x4489, checks the next longword for 0x89aa89aa, then decodes 2750
 * longwords to words. It never reads a checksum, so none is checked or
 * written here.
 */
#define WIZMO_BOOT_SYNC 0x4489
#define WIZMO_BOOT_SIG  0x89aa89aa

static void *wizmo_boot_write_raw(
    struct disk *d, unsigned int tracknr, struct stream *s)
{
    struct track_info *ti = &d->di->track[tracknr];

    while (stream_next_bit(s) != -1) {

        uint16_t raw[2];
        uint16_t dat[ti->bytes_per_sector/2];
        unsigned int i;
        char *block;

        if ((uint16_t)s->word != WIZMO_BOOT_SYNC)
            continue;
        ti->data_bitoff = s->index_offset_bc - 15;

        if (stream_next_bits(s, 32) == -1)
            goto fail;
        if (s->word != WIZMO_BOOT_SIG)
            continue;

        for (i = 0; i < ti->bytes_per_sector/2; i++) {
            if (stream_next_bytes(s, raw, 4) == -1)
                goto fail;
            mfm_decode_bytes(bc_mfm_even_odd, 2, raw, &dat[i]);
        }

        block = memalloc(ti->len);
        memcpy(block, dat, ti->len);
        set_all_sectors_valid(ti);
        return block;
    }

fail:
    return NULL;
}

static void wizmo_boot_read_raw(
    struct disk *d, unsigned int tracknr, struct tbuf *tbuf)
{
    struct track_info *ti = &d->di->track[tracknr];
    uint16_t *dat = (uint16_t *)ti->dat;
    unsigned int i;

    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 16, WIZMO_BOOT_SYNC);
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, WIZMO_BOOT_SIG);

    for (i = 0; i < ti->bytes_per_sector/2; i++)
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm_even_odd, 16, be16toh(dat[i]));
}

struct track_handler wizmo_boot_handler = {
    .bytes_per_sector = 5500,
    .nr_sectors = 1,
    .write_raw = wizmo_boot_write_raw,
    .read_raw = wizmo_boot_read_raw
};

/*
 * Raw MFM byte counts, from the loader's buffer offsets. The loader only
 * reads the checksum and the 512 data bytes, but the track also holds an
 * IBM-style structure (F7 fill, 3x 0x4489, IDAM/DAM, CRC16-CCITT) that is
 * reproduced here so a rebuilt track matches the original.
 */
#define WIZMO_C_HDR_GAP (0xbc - 8)      /* skipped before sector 1 data */
#define WIZMO_C_SEC_GAP (0x4a8 - 1024)  /* skipped between sector data */

#define WIZMO_C_FILL      0xf7
#define WIZMO_C_FILL_HEAD 42    /* after checksum, before first IDAM sync */
#define WIZMO_C_FILL_GAP  34    /* IDAM->DAM and DAM->next IDAM */
#define WIZMO_C_FILL_TAIL 222   /* after the last sector's CRC */

static void *wizmo_c_write_raw(
    struct disk *d, unsigned int tracknr, struct stream *s)
{
    struct track_info *ti = &d->di->track[tracknr];

    while (stream_next_bit(s) != -1) {

        uint8_t raw[8], skip[WIZMO_C_HDR_GAP];
        uint16_t dat[ti->len/2];
        uint32_t csum, sum;
        unsigned int i, words = ti->bytes_per_sector/2;
        char *block;

        if ((uint16_t)s->word != 0x4509)
            continue;
        ti->data_bitoff = s->index_offset_bc - 15;

        /* checksum */
        if (stream_next_bytes(s, raw, 8) == -1)
            goto fail;
        mfm_decode_bytes(bc_mfm, 4, raw, &csum);

        if (stream_next_bytes(s, skip, WIZMO_C_HDR_GAP) == -1)
            goto fail;

        /* data */
        for (i = sum = 0; i < ti->len/2; i++) {
            if (i && !(i % words)
                && (stream_next_bytes(s, skip, WIZMO_C_SEC_GAP) == -1))
                goto fail;
            if (stream_next_bytes(s, raw, 4) == -1)
                goto fail;
            mfm_decode_bytes(bc_mfm, 2, raw, &dat[i]);
            sum += be16toh(dat[i]);
        }

        if (be32toh(csum) != sum)
            continue;

        block = memalloc(ti->len);
        memcpy(block, dat, ti->len);
        set_all_sectors_valid(ti);
        return block;
    }

fail:
    return NULL;
}

static void wizmo_c_fill(struct tbuf *tbuf, unsigned int nr_bytes)
{
    unsigned int i;
    for (i = 0; i < nr_bytes; i++)
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, WIZMO_C_FILL);
}

static void wizmo_c_sync(struct tbuf *tbuf)
{
    tbuf_start_crc(tbuf);
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, 0x44894489);
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 16, 0x4489);
}

static void wizmo_c_read_raw(
    struct disk *d, unsigned int tracknr, struct tbuf *tbuf)
{
    struct track_info *ti = &d->di->track[tracknr];
    uint8_t *dat = ti->dat;
    uint16_t *wdat = (uint16_t *)ti->dat;
    uint32_t sum;
    unsigned int i, sec;

    for (i = sum = 0; i < ti->len/2; i++)
        sum += be16toh(wdat[i]);

    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 16, 0x4509);
    tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 32, sum);
    wizmo_c_fill(tbuf, WIZMO_C_FILL_HEAD);

    for (sec = 0; sec < ti->nr_sectors; sec++) {
        /* ID field: FE, cyl, head, sector (1-based), size code 2 */
        wizmo_c_sync(tbuf);
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, 0xfe);
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, tracknr/2);
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, tracknr&1);
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, sec+1);
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, 2);
        tbuf_emit_crc16_ccitt(tbuf, SPEED_AVG);
        wizmo_c_fill(tbuf, WIZMO_C_FILL_GAP);

        /* Data field: FB, 512 bytes */
        wizmo_c_sync(tbuf);
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, 0xfb);
        tbuf_bytes(tbuf, SPEED_AVG, bc_mfm, ti->bytes_per_sector,
                   dat + sec * ti->bytes_per_sector);
        tbuf_emit_crc16_ccitt(tbuf, SPEED_AVG);
        wizmo_c_fill(tbuf, (sec == ti->nr_sectors - 1)
                     ? WIZMO_C_FILL_TAIL : WIZMO_C_FILL_GAP);
    }
}

struct track_handler wizmo_c_handler = {
    .bytes_per_sector = 512,
    .nr_sectors = 10,
    .write_raw = wizmo_c_write_raw,
    .read_raw = wizmo_c_read_raw
};

/*
 * wizmo_boot_dual: Amiga/Atari ST dual-format boot track (track 0).
 *
 * The track is written as 11 AmigaDOS sectors in the order 1,2,..,10,0
 * (sectors-to-gap 11,10,..,2,1), each: 2x0x4489 sync, 14 raw longs of header
 * (info, label, header csum, data csum), 512 data bytes, 2 gap bytes. The
 * Amiga bootblock (a valid "DOS\0" bootblock) is sectors 0 and 1.
 *
 * Two Atari ST sectors are hidden inside the AmigaDOS data areas, in the same
 * way as xtroll_dualformat, but with 256-byte ST sectors:
 *   AmigaDOS sector  9: ST IDAM (C0 H0 R1 N1) at raw byte 278, DAM at 366
 *   AmigaDOS sector 10: ST IDAM (C0 H0 R2 N1) at raw byte 278, DAM at 366
 * (raw byte offsets from the first 0x4489 of the AmigaDOS sector). The IDAM
 * and DAM each start with 3x A1 sync (0x4489) with the usual missing clock
 * bit, which an AmigaDOS even/odd encode gives as 0x44a9. The ST sectors are
 * R1 (the ST boot code) and R2 (all zero); together they form the 512-byte ST
 * boot sector.
 *
 * What follows the last AmigaDOS sector (sector 0, including its gap, where
 * the original write ended) is left over from an earlier write of the track:
 * a partial 12th AmigaDOS sector with an 0x4509 sync and non-AmigaDOS data.
 * It is stored verbatim as raw bits. The rest of the track is zero fill,
 * which libdisk regenerates.
 *
 * TRKTYP_wizmo_boot_dual data layout:
 *  u8  amiga[11][512]  AmigaDOS data, indexed by sector number
 *  u8  tail[328]       Raw bits following the data of AmigaDOS sector 0
 */

#define WBD_NR_SECS    11
#define WBD_SEC        512
#define WBD_TAIL_BYTES 328
/* Raw bytes in one AmigaDOS sector after the sync: hdr+lbl+csums+data+gap */
#define WBD_RAW_BODY   (2*(4+16+4+4+WBD_SEC+2))
#define WBD_GAP_BYTES  4  /* raw bytes of the trailing gap */
#define WBD_IDAM_OFF   278 /* raw bytes from sector sync to ST IDAM sync */
#define WBD_DAM_OFF    366 /* raw bytes from sector sync to ST DAM sync */
#define WBD_ST_SEC     256 /* ST sector size (N=1) */
#define WBD_TOTAL_BITS 101100 /* track length, as measured */

struct wizmo_dual {
    uint8_t amiga[WBD_NR_SECS][WBD_SEC];
    uint8_t tail[WBD_TAIL_BYTES];
};

#if 0
#define INFO(f, a...) fprintf(stderr, f, ##a)
#else
#define INFO(f, a...) ((void)0)
#endif

static int wbd_zero(const uint8_t *p, unsigned int n)
{
    while (n--)
        if (*p++)
            return 0;
    return 1;
}

/* Sector number and sectors-to-gap for the k'th sector on the track. */
static unsigned int wbd_sec(unsigned int k) { return (k + 1) % WBD_NR_SECS; }
static unsigned int wbd_togo(unsigned int k) { return WBD_NR_SECS - k; }

/* Which AmigaDOS sectors carry an ST sector, and its R value. */
static int wbd_st_r(unsigned int sec)
{
    return (sec == 9) ? 1 : (sec == 10) ? 2 : 0;
}

static uint32_t wbd_bootblock_checksum(const uint8_t *dat)
{
    uint32_t csum = 0, x;
    unsigned int i;
    for (i = 0; i < 1024/4; i++) {
        x = be32toh(((const uint32_t *)dat)[i]);
        if ((csum + x) < csum)
            csum++;
        csum += x;
    }
    return ~csum;
}

/*
 * Encode one AmigaDOS sector (sync + body) into raw[4 + WBD_RAW_BODY]. This
 * is the single place that defines the raw layout: the encoder uses it, and
 * the decoder uses it to prove that what it decoded re-encodes identically.
 */
static void wbd_encode_sector(
    const struct wizmo_dual *dd, unsigned int tracknr, unsigned int k,
    uint8_t *raw)
{
    unsigned int sec = wbd_sec(k);
    uint8_t hdr[20], gap[2] = { 0, 0 }, *p = raw + 4;
    uint32_t csum;

    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 0xff;
    hdr[1] = tracknr;
    hdr[2] = sec;
    hdr[3] = wbd_togo(k);

    /* Sync. */
    raw[0] = raw[2] = 0x44;
    raw[1] = raw[3] = 0x89;

    /* Each field is clock-encoded relative to the preceding data bit. */
#define ENC(_enc, _n, _src)                                      \
    mfm_encode_bytes(_enc, _n, _src, p, p[-1] & 1);              \
    p += 2*(_n)
    ENC(bc_mfm_even_odd, 4, hdr);
    ENC(bc_mfm_even_odd, 16, hdr+4);
    csum = htobe32(amigados_checksum(hdr, 20));
    ENC(bc_mfm_even_odd, 4, &csum);
    csum = htobe32(amigados_checksum((void *)dd->amiga[sec], WBD_SEC));
    ENC(bc_mfm_even_odd, 4, &csum);
    ENC(bc_mfm_even_odd, WBD_SEC, (void *)dd->amiga[sec]);
    ENC(bc_mfm, 2, gap);
#undef ENC

    /* Hidden ST sectors: A1 syncs with the missing clock bit. */
    if (wbd_st_r(sec)) {
        unsigned int i;
        for (i = 0; i < 3; i++) {
            BUG_ON(raw[WBD_IDAM_OFF + 2*i + 1] != 0xa9);
            raw[WBD_IDAM_OFF + 2*i + 1] = 0x89;
            BUG_ON(raw[WBD_DAM_OFF + 2*i + 1] != 0xa9);
            raw[WBD_DAM_OFF + 2*i + 1] = 0x89;
        }
    }
}

/* Validate the ST IDAM+DAM hidden in a raw sector body (after the sync). */
static int wbd_check_st(
    const uint8_t *body, unsigned int tracknr, unsigned int r)
{
    uint8_t dat[3+1+WBD_ST_SEC+2];
    const uint8_t *raw;
    unsigned int i;

    /* body starts 4 raw bytes after the AmigaDOS sync. */
    raw = body + (WBD_IDAM_OFF - 4);
    for (i = 0; i < 3; i++)
        if ((raw[2*i] != 0x44) || (raw[2*i+1] != 0x89))
            return -1;
    mfm_decode_bytes(bc_mfm, 3+1+4+2, (void *)raw, dat);
    if ((dat[0] != 0xa1) || (dat[3] != IBM_MARK_IDAM) ||
        (dat[4] != (tracknr >> 1)) || (dat[5] != (tracknr & 1)) ||
        (dat[6] != r) || (dat[7] != 1) ||
        crc16_ccitt(dat, 3+1+4+2, 0xffff))
        return -1;

    raw = body + (WBD_DAM_OFF - 4);
    for (i = 0; i < 3; i++)
        if ((raw[2*i] != 0x44) || (raw[2*i+1] != 0x89))
            return -1;
    mfm_decode_bytes(bc_mfm, sizeof(dat), (void *)raw, dat);
    if ((dat[0] != 0xa1) || (dat[3] != IBM_MARK_DAM) ||
        crc16_ccitt(dat, sizeof(dat), 0xffff))
        return -1;
    return 0;
}

/*
 * Decode and verify one AmigaDOS sector from raw[4 + WBD_RAW_BODY] (the first
 * 4 bytes being the sync; the last WBD_GAP_BYTES are not examined if @len says
 * so). On success the data is stored in dd and the sector is proven to
 * re-encode to exactly the same raw bits.
 */
static int wbd_decode_sector(
    struct wizmo_dual *dd, unsigned int tracknr, unsigned int k,
    const uint8_t *raw, unsigned int len)
{
    unsigned int sec = wbd_sec(k);
    const uint8_t *body = raw + 4;
    uint8_t dat[WBD_SEC], lbl[16], gap[2], check[4 + WBD_RAW_BODY];
    uint32_t info, hcsum, dcsum;
    uint8_t hdr[20];

    mfm_decode_bytes(bc_mfm_even_odd, 4, (void *)&body[0], &info);
    mfm_decode_bytes(bc_mfm_even_odd, 16, (void *)&body[8], lbl);
    mfm_decode_bytes(bc_mfm_even_odd, 4, (void *)&body[40], &hcsum);
    mfm_decode_bytes(bc_mfm_even_odd, 4, (void *)&body[48], &dcsum);
    mfm_decode_bytes(bc_mfm_even_odd, WBD_SEC, (void *)&body[56], dat);
    mfm_decode_bytes(bc_mfm, 2, (void *)&body[56+2*WBD_SEC], gap);
    memcpy(hdr, &info, 4);
    memcpy(hdr+4, lbl, 16);
    info = be32toh(info);
    hcsum = be32toh(hcsum);
    dcsum = be32toh(dcsum);

    if ((info != ((0xffu<<24) | (tracknr<<16) | (sec<<8) | wbd_togo(k))) ||
        !wbd_zero(lbl, 16) ||
        (amigados_checksum(hdr, 20) != hcsum) ||
        (amigados_checksum(dat, WBD_SEC) != dcsum)) {
        INFO("k=%u bad header or checksum\n", k);
        return -1;
    }

    if (wbd_st_r(sec) && wbd_check_st(body, tracknr, wbd_st_r(sec))) {
        INFO("k=%u bad ST sector\n", k);
        return -1;
    }

    memcpy(dd->amiga[sec], dat, WBD_SEC);
    wbd_encode_sector(dd, tracknr, k, check);
    if (memcmp(check, raw, len)) {
        INFO("k=%u does not re-encode\n", k);
        return -1;
    }
    return 0;
}

static void *wizmo_boot_dual_write_raw(
    struct disk *d, unsigned int tracknr, struct stream *s)
{
    struct track_info *ti = &d->di->track[tracknr];
    struct wizmo_dual *dd;
    uint32_t idx_off;
    unsigned int k;

    dd = memalloc(sizeof(*dd));

retry:
    while ((stream_next_bit(s) != -1) && (s->word != 0x44894489))
        continue;
    if (s->word != 0x44894489)
        goto fail_eof;
    idx_off = s->index_offset_bc - 31;

    for (k = 0; k < WBD_NR_SECS; k++) {
        uint8_t raw[4 + WBD_RAW_BODY];
        /* The gap after the last sector is part of the stored tail. */
        unsigned int body = WBD_RAW_BODY
            - ((k == WBD_NR_SECS - 1) ? WBD_GAP_BYTES : 0);
        uint32_t info;

        if (s->word != 0x44894489)
            goto fail;
        memset(raw, 0, sizeof(raw));
        raw[0] = raw[2] = 0x44;
        raw[1] = raw[3] = 0x89;

        /* Read and check the header first: a stale sector header (such as
         * the partial 12th sector) must not make us skip over the real
         * first sector. */
        if (stream_next_bytes(s, raw + 4, 8) == -1)
            goto fail_eof;
        mfm_decode_bytes(bc_mfm_even_odd, 4, &raw[4], &info);
        if (be32toh(info) != ((0xffu<<24) | (tracknr<<16) |
                              (wbd_sec(k)<<8) | wbd_togo(k))) {
            INFO("Fail %u hdr %08x\n", k, be32toh(info));
            goto fail;
        }
        if (stream_next_bytes(s, raw + 12, body - 8) == -1)
            goto fail_eof;

        if (wbd_decode_sector(dd, tracknr, k, raw, 4 + body))
            goto fail;

        if ((k < WBD_NR_SECS - 1) && (stream_next_bits(s, 32) == -1))
            goto fail_eof;
    }

    /* The Amiga bootblock (sectors 0 and 1) must be a valid DOS bootblock. */
    if (memcmp("DOS", dd->amiga[0], 4) || wbd_bootblock_checksum(dd->amiga[0])) {
        INFO("Fail bootblock\n");
        goto fail;
    }

    /* Left-over partial 12th sector, kept verbatim. */
    if (stream_next_bytes(s, dd->tail, WBD_TAIL_BYTES) == -1)
        goto fail_eof;

    set_all_sectors_valid(ti);
    ti->data_bitoff = idx_off;
    /* The track is longer than libdisk's default (measured). */
    ti->total_bits = WBD_TOTAL_BITS;
    ti->len = sizeof(*dd);
    return dd;

fail:
    /* The partial 12th sector (and any other stale header) can precede the
     * real first sector in index order, so keep scanning forward. */
    if (stream_next_bit(s) != -1) {
        INFO("Retry...\n");
        goto retry;
    }
fail_eof:
    memfree(dd);
    return NULL;
}

static void wizmo_boot_dual_read_raw(
    struct disk *d, unsigned int tracknr, struct tbuf *tbuf)
{
    struct track_info *ti = &d->di->track[tracknr];
    struct wizmo_dual *dd = (struct wizmo_dual *)ti->dat;
    unsigned int k;

    for (k = 0; k < WBD_NR_SECS; k++) {
        uint8_t raw[4 + WBD_RAW_BODY];
        unsigned int len = sizeof(raw)
            - ((k == WBD_NR_SECS - 1) ? WBD_GAP_BYTES : 0);

        wbd_encode_sector(dd, tracknr, k, raw);
        tbuf_bytes(tbuf, SPEED_AVG, bc_raw, len, raw);
    }

    tbuf_bytes(tbuf, SPEED_AVG, bc_raw, WBD_TAIL_BYTES, dd->tail);
}

/* ST sectors R1 and R2 (256 bytes each) as one 512-byte ST boot sector. */
static void wizmo_boot_dual_read_sectors(
    struct disk *d, unsigned int tracknr, struct track_sectors *sectors)
{
    struct track_info *ti = &d->di->track[tracknr];
    struct wizmo_dual *dd = (struct wizmo_dual *)ti->dat;
    unsigned int r;

    sectors->nr_bytes = 9*512;
    sectors->data = memalloc(sectors->nr_bytes);

    for (r = 1; r <= 2; r++) {
        uint8_t raw[4 + WBD_RAW_BODY], dat[3+1+WBD_ST_SEC+2];
        /* The ST payload is part of the raw AmigaDOS sector. */
        wbd_encode_sector(dd, tracknr, 8 + r - 1, raw);
        mfm_decode_bytes(bc_mfm, sizeof(dat), raw + WBD_DAM_OFF, dat);
        memcpy(sectors->data + (r-1)*WBD_ST_SEC, dat + 4, WBD_ST_SEC);
    }
}

/* The Amiga view of the track (11 AmigaDOS sectors), for ADF output. */
void *wizmo_boot_dual_to_ados(struct disk *d, unsigned int tracknr)
{
    struct track_info *ti = &d->di->track[tracknr];
    struct wizmo_dual *dd = (struct wizmo_dual *)ti->dat;
    char *p = memalloc(WBD_NR_SECS*WBD_SEC);

    memcpy(p, dd->amiga, WBD_NR_SECS*WBD_SEC);
    return p;
}

struct track_handler wizmo_boot_dual_handler = {
    .write_raw = wizmo_boot_dual_write_raw,
    .read_raw = wizmo_boot_dual_read_raw,
    .read_sectors = wizmo_boot_dual_read_sectors
};

/*
 * Local variables:
 * mode: C
 * c-file-style: "Linux"
 * c-basic-offset: 4
 * tab-width: 4
 * indent-tabs-mode: nil
 * End:
 */