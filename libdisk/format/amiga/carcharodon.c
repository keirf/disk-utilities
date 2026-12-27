/*
 * disk/carcharodon.c
 *
 * Custom format as used on Carcharodon (White Sharks) by Demonware
 *
 * Written in 2026 by Keith Krellwitz
 *
 * RAW TRACK LAYOUT, tracks 1.0-75.1 and 79.1 (as in the official IPF):
 *  MFM 2 zero bytes
 *  u16 sync                 0x8915, 0x8945, or 0x4489 on track 79.1
 *  6274 units of 16 cells: MFM bytes, except where a second file starts,
 *  which has its own sync (0x8915 or 0x8945) in one unit
 *
 * Each block on tracks 1.0-75.1 is:
 *  u16 count                First block of a file only: further tracks - 1
 *  u16 cylinder
 *  u16 length               Unpacked bytes - 1
 *  u16 checksum             EOR of unpacked bytes (high byte 0)
 *  u32 data[]               Huffman-coded stream
 * Header words are MFM even/odd words, data is MFM even/odd longs. The first
 * block on each track is unpacked to check the input.
 *
 * Track 79.1 (high scores): u32 dat[148] then u32 checksum, each long MFM
 * even/odd. checksum = 0x19283746 + sum of dat[]. The checksum is checked.
 *
 * TRKTYP_carcharodon data layout (BE):
 *  u16 sync, u16 nr_syncs
 *  4 x { u16 unit, u16 sync }   Further syncs
 *  u8  dat[6274]
 *
 * TRACK 0.1 (TRKTYP_carcharodon_table): the loader's track/sync table
 *  MFM 2 zero bytes
 *  u16 0x494d               Sync
 *  u8  table[128]           MFM even/odd bytes; EOR of its 32 longs is 0
 *
 * AmigaDOS tracks use the standard handlers.
 */

#include <libdisk/util.h>
#include <private/disk.h>

#define TRACK_BYTES  6274
/* Official track length in cells */
#define TRACK_BITS   105176
#define MAX_SYNCS    4
/* Cells buffered: enough for three revolutions */
#define MAX_CELLS    (3 * 110000)
#define MIN_LENGTH   64
#define HS_LONGS     148
#define HS_SEED      0x19283746u
#define TABLE_BYTES  128

struct carcharodon_data {
    uint16_t sync;
    uint16_t nr_syncs;
    struct { uint16_t unit, sync; } extra[MAX_SYNCS];
    uint8_t dat[TRACK_BYTES];
};

/* Huffman tree from the loader. Node: two entries (bit 0, bit 1). An entry
 * with bit 15 set is a leaf, otherwise the byte offset of the next node. */
static const uint16_t tree[] = {
    0x8000, 0x0004, 0x000c, 0x0008, 0x0014, 0x0010, 0x001c, 0x0018,
    0x0024, 0x0020, 0x0028, 0x80ff, 0x0030, 0x002c, 0x0038, 0x0034,
    0x0040, 0x003c, 0x0048, 0x0044, 0x0050, 0x004c, 0x0058, 0x0054,
    0x0060, 0x005c, 0x0068, 0x0064, 0x0070, 0x006c, 0x0078, 0x0074,
    0x0080, 0x007c, 0x0088, 0x0084, 0x008c, 0x8001, 0x0094, 0x0090,
    0x009c, 0x0098, 0x00a4, 0x00a0, 0x00a8, 0x8080, 0x00b0, 0x00ac,
    0x00b8, 0x00b4, 0x00c0, 0x00bc, 0x00c8, 0x00c4, 0x00cc, 0x8003,
    0x00d4, 0x00d0, 0x00d8, 0x8002, 0x00e0, 0x00dc, 0x00e8, 0x00e4,
    0x00ec, 0x80fc, 0x80fe, 0x00f0, 0x80c0, 0x00f4, 0x00fc, 0x00f8,
    0x0104, 0x0100, 0x010c, 0x0108, 0x0110, 0x80fd, 0x0114, 0x8007,
    0x8004, 0x800f, 0x0118, 0x807f, 0x0120, 0x011c, 0x0128, 0x0124,
    0x80e0, 0x80f0, 0x0130, 0x012c, 0x0134, 0x8008, 0x013c, 0x0138,
    0x0140, 0x8040, 0x0144, 0x80f8, 0x014c, 0x0148, 0x0150, 0x8010,
    0x0154, 0x801f, 0x015c, 0x0158, 0x0160, 0x8020, 0x8006, 0x0164,
    0x0168, 0x803f, 0x016c, 0x8005, 0x0174, 0x0170, 0x0178, 0x80fb,
    0x0180, 0x017c, 0x0188, 0x0184, 0x0190, 0x018c, 0x8030, 0x0194,
    0x0198, 0x800c, 0x01a0, 0x019c, 0x01a8, 0x01a4, 0x8060, 0x01ac,
    0x01b4, 0x01b0, 0x01bc, 0x01b8, 0x01c4, 0x01c0, 0x8018, 0x01c8,
    0x01d0, 0x01cc, 0x01d8, 0x01d4, 0x01dc, 0x800e, 0x01e4, 0x01e0,
    0x01ec, 0x01e8, 0x01f4, 0x01f0, 0x01fc, 0x01f8, 0x0200, 0x80fa,
    0x0208, 0x0204, 0x020c, 0x80f7, 0x0214, 0x0210, 0x0218, 0x80f9,
    0x021c, 0x801c, 0x0220, 0x8070, 0x0224, 0x80ef, 0x022c, 0x0228,
    0x0230, 0x80bf, 0x80df, 0x0234, 0x023c, 0x0238, 0x0244, 0x0240,
    0x0248, 0x8038, 0x0250, 0x024c, 0x0258, 0x0254, 0x801e, 0x800a,
    0x0260, 0x025c, 0x0264, 0x8009, 0x0268, 0x800b, 0x0270, 0x026c,
    0x0278, 0x0274, 0x0280, 0x027c, 0x0284, 0x80f3, 0x028c, 0x0288,
    0x0290, 0x8078, 0x80e7, 0x800d, 0x0294, 0x803c, 0x029c, 0x0298,
    0x02a4, 0x02a0, 0x02a8, 0x80e3, 0x02ac, 0x8011, 0x02b0, 0x80f1,
    0x80cf, 0x02b4, 0x8013, 0x02b8, 0x02c0, 0x02bc, 0x02c4, 0x8017,
    0x8012, 0x8014, 0x02cc, 0x02c8, 0x02d4, 0x02d0, 0x809f, 0x80a0,
    0x02d8, 0x80f4, 0x02dc, 0x8019, 0x02e0, 0x807c, 0x80f6, 0x803e,
    0x80e1, 0x80d0, 0x8081, 0x02e4, 0x8028, 0x02e8, 0x02f0, 0x02ec,
    0x807e, 0x02f4, 0x801b, 0x02f8, 0x0300, 0x02fc, 0x0308, 0x0304,
    0x030c, 0x80f5, 0x8032, 0x0310, 0x801d, 0x80c7, 0x0318, 0x0314,
    0x80f2, 0x031c, 0x0320, 0x80e8, 0x0324, 0x80ee, 0x0328, 0x8016,
    0x80c3, 0x032c, 0x0330, 0x808f, 0x80c1, 0x802f, 0x0334, 0x8083,
    0x8015, 0x8050, 0x8087, 0x0338, 0x801a, 0x80ec, 0x8022, 0x033c,
    0x8021, 0x0340, 0x0344, 0x8033, 0x034c, 0x0348, 0x8024, 0x8090,
    0x80e4, 0x0350, 0x8088, 0x0354, 0x0358, 0x80cc, 0x80e2, 0x80c8,
    0x80d8, 0x8041, 0x035c, 0x8031, 0x8082, 0x80b0, 0x8034, 0x80e6,
    0x8026, 0x0360, 0x0368, 0x0364, 0x036c, 0x8042, 0x8023, 0x8027,
    0x0374, 0x0370, 0x80ed, 0x8044, 0x8048, 0x80b8, 0x80eb, 0x0378,
    0x037c, 0x805f, 0x80dc, 0x0380, 0x802c, 0x0384, 0x0388, 0x8043,
    0x8037, 0x8061, 0x8084, 0x8039, 0x0390, 0x038c, 0x0394, 0x803d,
    0x8098, 0x80c4, 0x0398, 0x803b, 0x80de, 0x8067, 0x80ea, 0x808c,
    0x03a0, 0x039c, 0x80ce, 0x80bc, 0x8025, 0x80c6, 0x8058, 0x80be,
    0x80d7, 0x03a4, 0x03a8, 0x80e5, 0x80ac, 0x80e9, 0x8036, 0x804f,
    0x80dd, 0x80db, 0x03ac, 0x802e, 0x03b0, 0x80c2, 0x806f, 0x802a,
    0x802b, 0x03b4, 0x8066, 0x03b8, 0x8077, 0x8068, 0x807d, 0x8086,
    0x8029, 0x03bc, 0x8035, 0x8073, 0x8047, 0x03c0, 0x807b, 0x03c4,
    0x03c8, 0x8063, 0x80d6, 0x03cc, 0x80d4, 0x03d0, 0x03d4, 0x803a,
    0x804e, 0x80d9, 0x802d, 0x03d8, 0x03dc, 0x80d3, 0x80af, 0x8046,
    0x03e0, 0x809c, 0x03e4, 0x804a, 0x8064, 0x804c, 0x80cb, 0x03e8,
    0x80da, 0x808e, 0x8079, 0x8071, 0x809e, 0x03ec, 0x03f0, 0x80d1,
    0x80bb, 0x80cd, 0x806c, 0x80a8, 0x03f4, 0x8045, 0x8055, 0x80aa,
    0x80d2, 0x805c, 0x80ca, 0x80d5, 0x03f8, 0x80b7, 0x8054, 0x806e,
    0x8074, 0x8051, 0x804b, 0x8062, 0x80c5, 0x805a, 0x80c9, 0x80b4,
    0x80b9, 0x8057, 0x8053, 0x805e, 0x8075, 0x8099, 0x8049, 0x80bd,
    0x80ba, 0x80a7, 0x8052, 0x80b3, 0x8076, 0x807a, 0x8094, 0x8097,
    0x8072, 0x8089, 0x8056, 0x80b1, 0x806a, 0x80b6, 0x806b, 0x808b,
    0x80a4, 0x80a2, 0x80a3, 0x8096, 0x80a1, 0x80b2, 0x80ae, 0x8065,
    0x8059, 0x809b, 0x80ab, 0x805b, 0x804d, 0x8085, 0x806d, 0x80a6,
    0x8093, 0x8092, 0x8091, 0x805d, 0x809d, 0x808a, 0x809a, 0x808d,
    0x8069, 0x80a5, 0x80a9, 0x8095, 0x80b5, 0x80ad, 0x00af };

/* Read @n cells starting at @p as an integer. */
static uint32_t get_cells(const uint8_t *c, unsigned int p, unsigned int n)
{
    uint32_t x = 0;
    while (n--)
        x = (x << 1) | c[p++];
    return x;
}

/* One MFM even/odd value of @bits data bits (16 or 32) at cell @p. */
static uint32_t get_even_odd(const uint8_t *c, unsigned int p,
                             unsigned int bits)
{
    uint32_t mask = (bits == 32) ? 0x55555555u : 0x5555u;
    uint32_t odd = get_cells(c, p, bits), even = get_cells(c, p+bits, bits);
    return ((odd & mask) << 1) | (even & mask);
}

/* Unpack the stream at cell @p as the loader does; check the EOR. */
static int stream_ok(const uint8_t *cell, unsigned int p, unsigned int n,
                     unsigned int length, uint8_t sum)
{
    unsigned int i = 0, node = 0, done = 0, bit;
    uint32_t x = 0;
    uint8_t eor = 0;
    uint16_t v;

    for (bit = 0; done < length; bit++) {
        if (!(bit & 31)) {
            if (p + i*64 + 64 > n)
                return 0;
            x = get_even_odd(cell, p + i++*64, 32);
        }
        v = tree[node/2 + (x >> 31)];
        x <<= 1;
        if (v & 0x8000) {
            eor ^= (uint8_t)v;
            node = 0;
            done++;
        } else {
            node = v;
        }
    }

    return eor == sum;
}

/* Does a valid first block (tracks 2-151) or score table (159) start at @p? */
static int block_ok(const uint8_t *cell, unsigned int p, unsigned int n,
                    unsigned int tracknr, uint16_t sync)
{
    uint16_t field[4];
    unsigned int i, nr;

    if (tracknr == 159) {
        uint32_t sum = HS_SEED;
        if ((sync != 0x4489) || (p + (HS_LONGS+1)*64 > n))
            return 0;
        for (i = 0; i < HS_LONGS; i++)
            sum += get_even_odd(cell, p + i*64, 32);
        return sum == get_even_odd(cell, p + i*64, 32);
    }

    if (((sync & 0xff) != 0x15) && ((sync & 0xff) != 0x45))
        return 0;

    for (i = 0; i < 4; i++)
        field[i] = get_even_odd(cell, p + i*32, 16);

    for (nr = 3; nr <= 4; nr++) {
        /* cylinder, length, checksum; optionally preceded by count */
        if ((field[nr-3] != tracknr/2) || (field[nr-1] > 0xff)
            || ((nr == 4) && (field[0] >= 160))
            || (field[nr-2] + 1 < MIN_LENGTH))
            continue;
        if (stream_ok(cell, p + nr*32, n, field[nr-2] + 1, field[nr-1]))
            return 1;
    }

    return 0;
}

static void *carcharodon_write_raw(
    struct disk *d, unsigned int tracknr, struct stream *s)
{
    struct track_info *ti = &d->di->track[tracknr];
    uint8_t *cell = memalloc(MAX_CELLS);
    struct carcharodon_data *out;
    unsigned int n = 0, p, i, j, nr_syncs = 0;
    uint16_t sync, word;

    while ((n < MAX_CELLS) && (stream_next_bit(s) != -1))
        cell[n++] = s->word & 1;

    /* p is the first cell after a candidate sync */
    for (p = 16; p + TRACK_BYTES*16 <= n; p++) {
        sync = get_cells(cell, p - 16, 16);
        if (block_ok(cell, p, n, tracknr, sync))
            break;
    }

    if (p + TRACK_BYTES*16 > n) {
        memfree(cell);
        return NULL;
    }

    out = memalloc(sizeof(*out));
    out->sync = htobe16(sync);

    for (i = 0; i < TRACK_BYTES; i++) {
        word = get_cells(cell, p + i*16, 16);
        /* These words break the MFM rule, so they cannot be data */
        if ((tracknr != 159) && ((word == 0x8915) || (word == 0x8945))
            && (nr_syncs < MAX_SYNCS)) {
            out->extra[nr_syncs].unit = htobe16(i);
            out->extra[nr_syncs].sync = htobe16(word);
            nr_syncs++;
            continue;
        }
        for (j = 0; j < 8; j++)
            out->dat[i] = (out->dat[i] << 1) | cell[p + i*16 + 2*j + 1];
    }

    out->nr_syncs = htobe16(nr_syncs);
    memfree(cell);

    stream_reset(s);
    stream_next_index(s);
    ti->total_bits = TRACK_BITS;
    /* The 2 zero bytes and the sync come before cell p */
    ti->data_bitoff = (p - 48) % s->track_len_bc;
    ti->len = sizeof(*out);
    set_all_sectors_valid(ti);
    return out;
}

static void carcharodon_read_raw(
    struct disk *d, unsigned int tracknr, struct tbuf *tbuf)
{
    struct track_info *ti = &d->di->track[tracknr];
    const struct carcharodon_data *dat = (struct carcharodon_data *)ti->dat;
    unsigned int i, k = 0;

    /* One block per track, however many syncs it holds */
    tbuf_disable_auto_sector_split(tbuf);

    tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 16, 0);
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 16, be16toh(dat->sync));

    for (i = 0; i < TRACK_BYTES; i++) {
        if ((k < be16toh(dat->nr_syncs)) && (k < MAX_SYNCS)
            && (i == be16toh(dat->extra[k].unit)))
            tbuf_bits(tbuf, SPEED_AVG, bc_raw, 16,
                      be16toh(dat->extra[k++].sync));
        else
            tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, dat->dat[i]);
    }
}

struct track_handler carcharodon_handler = {
    .bytes_per_sector = sizeof(struct carcharodon_data),
    .nr_sectors = 1,
    .write_raw = carcharodon_write_raw,
    .read_raw = carcharodon_read_raw
};

static void *carcharodon_table_write_raw(
    struct disk *d, unsigned int tracknr, struct stream *s)
{
    struct track_info *ti = &d->di->track[tracknr];

    if (tracknr != 1)
        return NULL;

    while (stream_next_bit(s) != -1) {

        uint8_t dat[TABLE_BYTES], raw[2], eor[4] = { 0 };
        unsigned int i;
        uint32_t start;
        char *block;

        if ((uint16_t)s->word != 0x494d)
            continue;
        start = s->index_offset_bc - 15;

        for (i = 0; i < TABLE_BYTES; i++) {
            if (stream_next_bytes(s, raw, 2) == -1)
                return NULL;
            dat[i] = ((raw[0] & 0x55) << 1) | (raw[1] & 0x55);
            eor[i & 3] ^= dat[i];
        }

        if (eor[0] | eor[1] | eor[2] | eor[3])
            continue;

        stream_next_index(s);
        ti->data_bitoff = (start + s->track_len_bc - 32) % s->track_len_bc;
        ti->total_bits = TRACK_BITS;
        block = memalloc(ti->len);
        memcpy(block, dat, ti->len);
        set_all_sectors_valid(ti);
        return block;
    }

    return NULL;
}

static void carcharodon_table_read_raw(
    struct disk *d, unsigned int tracknr, struct tbuf *tbuf)
{
    struct track_info *ti = &d->di->track[tracknr];
    const uint8_t *dat = ti->dat;
    unsigned int i;

    tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 16, 0);
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 16, 0x494d);
    for (i = 0; i < TABLE_BYTES; i++)
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm_even_odd, 8, dat[i]);
}

struct track_handler carcharodon_table_handler = {
    .bytes_per_sector = TABLE_BYTES,
    .nr_sectors = 1,
    .write_raw = carcharodon_table_write_raw,
    .read_raw = carcharodon_table_read_raw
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