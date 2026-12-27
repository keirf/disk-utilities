/*
 * disk/typhoon.c
 *
 * Custom format as used on Typhoon by Kigsoft
 *
 * Written in 2026 by Keith Krellwitz
 *
 * RAW TRACK LAYOUT:
 *  u32 0x44894489 Sync
 *  u32 0x55555555
 *  u32 0x55555555
 *  u32 dat[ti->len/4]
 *
 * TRKTYP_typhoon data layout:
 *  u8 sector_data[4800]
 *
 * The tracks do not contain a checksum.  I have calculated checksums based
 * on the tracks from the version I have and use these to verify.  If
 * different warn.
 *
 *
 */

#include <libdisk/util.h>
#include <private/disk.h>

static const uint32_t checksum_array[];

static void *typhoon_write_raw(
    struct disk *d, unsigned int tracknr, struct stream *s)
{
    struct track_info *ti = &d->di->track[tracknr];

    while (stream_next_bit(s) != -1)
    {

        uint32_t raw[2], dat[ti->len / 4], sum;
        unsigned int i;
        char *block;

        if (s->word != 0x44894489)
            continue;
        ti->data_bitoff = s->index_offset_bc - 31;

        if (stream_next_bits(s, 32) == -1)
            goto fail;
        if (s->word != 0x55555555)
            continue;

        if (stream_next_bits(s, 32) == -1)
            goto fail;
        if (s->word != 0x55555555)
            continue;

        for (i = sum = 0; i < ti->len / 4; i++)
        {
            if (stream_next_bytes(s, raw, 8) == -1)
                goto fail;
            mfm_decode_bytes(bc_mfm_even_odd, 4, raw, &dat[i]);
            sum += be32toh(dat[i]);
        }

        if (sum != checksum_array[tracknr - 102])
            trk_warn(ti, tracknr, "The checksum did not match, but may be a different version!");

        stream_next_index(s);
        block = memalloc(ti->len);
        memcpy(block, dat, ti->len);
        set_all_sectors_valid(ti);
        ti->total_bits = s->track_len_bc;
        return block;
    }

fail:
    return NULL;
}

static void typhoon_read_raw(
    struct disk *d, unsigned int tracknr, struct tbuf *tbuf)
{
    struct track_info *ti = &d->di->track[tracknr];
    uint32_t *dat = (uint32_t *)ti->dat;
    unsigned int i;

    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, 0x44894489);
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, 0x55555555);
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, 0x55555555);

    for (i = 0; i < ti->len / 4; i++)
    {
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm_even_odd, 32, be32toh(dat[i]));
    }
}

struct track_handler typhoon_handler = {
    .bytes_per_sector = 4800,
    .nr_sectors = 1,
    .write_raw = typhoon_write_raw,
    .read_raw = typhoon_read_raw};

static const uint32_t checksum_array[] = {
    0x28c1d51e, 0xb09b6101, 0x2f8cdb01, 0x2f8cdb01, 0x3057f3ac, 0xa75e46a2,
    0x33f53c59, 0x0d41d568, 0x41ba6090, 0xafcf2558, 0x946ca49c, 0xa71742ad,
    0x52659cf6, 0x862a76c6, 0xcd651a16, 0x00000000, 0x107587ad, 0x68d4df73,
    0xe1a4b60d, 0xd4d9617a, 0x22153808, 0x97c4ade3, 0x00000000, 0x875847e2,
    0x2329d08c, 0xb58b8051, 0x9e8e7f9a, 0xfaefeeb5, 0xaf257910, 0x74ef605f,
    0xf1569fcf, 0x9667ca89, 0xf6e2b4e4, 0x23836e37, 0xd29d8d68, 0xfffffb50,
    0x2c02c65d, 0x844df2c7, 0xcc457743, 0x5b7c8a49, 0x50081104, 0x173f5297,
    0xd7e03ee0, 0x4c62682c, 0x6b034908, 0xac2e330a, 0xc145b655, 0xb51439b6,
    0xfa2643e8, 0x9dfbb5a9, 0x5913e44f, 0xcf95c43a, 0x4c1fab01, 0xcb6656c5,
    0x67acd57b, 0xa749d7c2};

/*
 * Local variables:
 * mode: C
 * c-file-style: "Linux"
 * c-basic-offset: 4
 * tab-width: 4
 * indent-tabs-mode: nil
 * End:
 */
