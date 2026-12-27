/*
 * disk/air_supply.c
 *
 * Custom format as used on Air Supply by Magic Bytes
 *
 * Written in 2026 by Keith Krellwitz
 *
 * RAW TRACK LAYOUT (IBM-style MFM):
 *  Index
 *  Data field for R = 1             Its ID field is at the END of the track
 *  5 x 0xff
 *  10 x {                           R = 2..11
 *    ID field, 22 x 0x4e, 12 x 0x00, Data field, 5 x 0xff
 *  }
 *  ID field for R = 1, 22 x 0x4e, 8 x 0x00
 *  Gap to index
 *
 *  ID field:   u16 0x4489 x 3, u8 0xfe, C, H, R, N=2, u16 CRC
 *  Data field: u16 0x4489 x 3, u8 0xfb, u8 dat[512], u16 CRC
 *
 * C = tracknr / 2, H = tracknr & 1.
 * The loader starts reading at the index and takes the first ten data fields,
 * so it gets R = 1..10.
 *
 * A track may hold fewer sectors. On the dumped disk, track 45 has R = 1..5
 * only, R = 5 fails its CRC, the rest is blank and there is no R = 1 ID. This
 * is preserved.
 *
 * TRKTYP_air_supply data layout:
 *  u8  sector_data[11][512]         Sector i has R = i + 1
 *  u16 crc[11]                      Data CRC as stored on disk (BE)
 *  u16 nr_present                   Number of sectors on the track (BE)
 */

#include <libdisk/util.h>
#include <private/disk.h>

#define NR_SECS     11
#define SEC_BYTES   512
/* The R = 1 data sync lies within this many cells of the index */
#define INDEX_ZONE  4000

struct air_supply_data {
    uint8_t sec[NR_SECS][SEC_BYTES];
    uint16_t crc[NR_SECS];
    uint16_t nr_present;
};

/* Read @bytes of MFM data. */
static int read_mfm(struct stream *s, uint8_t *dat, unsigned int bytes)
{
    uint8_t raw[2];
    unsigned int i;

    for (i = 0; i < bytes; i++) {
        if (stream_next_bytes(s, raw, 2) == -1)
            return -1;
        mfm_decode_bytes(bc_mfm, 1, raw, &dat[i]);
    }

    return 0;
}

static void *air_supply_write_raw(
    struct disk *d, unsigned int tracknr, struct stream *s)
{
    struct track_info *ti = &d->di->track[tracknr];
    struct air_supply_data *block = memalloc(sizeof(*block));
    unsigned int good = 0, present = 0, nr_good = 0, nr_present = 0;
    unsigned int bitoff = 0;
    int r = -1; /* Sector awaiting its data field */

    /* Keep reading further revolutions while any sector is missing or bad */
    while ((nr_good < NR_SECS) && (stream_next_bit(s) != -1)) {

        /* Room for mark, data and CRC, preceded by the three sync words */
        uint8_t dat[3 + 1 + SEC_BYTES + 2] = { 0xa1, 0xa1, 0xa1 };
        uint32_t start;

        if (s->word != 0x44894489)
            continue;
        start = s->index_offset_bc - 31;
        if (stream_next_bits(s, 16) == -1)
            break;
        if ((uint16_t)s->word != 0x4489)
            continue;
        if (read_mfm(s, &dat[3], 1) == -1)
            break;

        if (dat[3] == 0xfe) {

            r = -1;
            if (read_mfm(s, &dat[4], 6) == -1)
                break;
            if (crc16_ccitt(dat, 10, 0xffff) || (dat[4] != tracknr/2)
                || (dat[5] != (tracknr&1)) || (dat[7] != 2))
                continue;
            if ((dat[6] < 1) || (dat[6] > NR_SECS))
                continue;
            r = dat[6] - 1;

        } else if (dat[3] == 0xfb) {

            /* The first data field after the index belongs to R = 1 */
            if (start < INDEX_ZONE) {
                r = 0;
                bitoff = start;
            }
            if (r < 0)
                continue;

            if (read_mfm(s, &dat[4], SEC_BYTES + 2) == -1)
                break;
            if (!(good & (1u << r))) {
                memcpy(block->sec[r], &dat[4], SEC_BYTES);
                block->crc[r] = htobe16((dat[4 + SEC_BYTES] << 8)
                                        | dat[5 + SEC_BYTES]);
                present |= 1u << r;
                if (!crc16_ccitt(dat, sizeof(dat), 0xffff)) {
                    good |= 1u << r;
                    nr_good++;
                }
            }
            r = -1;

        }
    }

    /* Sectors present must run from R=1 without holes */
    while (present & (1u << nr_present))
        nr_present++;

    if ((nr_good == 0) || (present != (1u << nr_present) - 1)) {
        memfree(block);
        return NULL;
    }

    if (nr_good != NR_SECS)
        trk_warn(ti, tracknr, "%u sectors present, %u with a good CRC",
                 nr_present, nr_good);

    block->nr_present = htobe16(nr_present);
    set_all_sectors_valid(ti);
    stream_next_index(s);
    ti->data_bitoff = bitoff;
    ti->total_bits = s->track_len_bc;
    return block;
}

static void write_bytes(
    struct tbuf *tbuf, const uint8_t *p, unsigned int bytes)
{
    while (bytes--)
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, *p++);
}

static void write_fill(struct tbuf *tbuf, uint8_t x, unsigned int bytes)
{
    while (bytes--)
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, x);
}

/* Three sync words, then @len bytes of address mark and data. */
static void write_field(
    struct tbuf *tbuf, const uint8_t *dat, unsigned int len, uint16_t crc)
{
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, 0x44894489);
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 16, 0x4489);
    write_bytes(tbuf, &dat[3], len);
    tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 16, crc);
}

static void write_id(struct tbuf *tbuf, unsigned int tracknr, uint8_t r)
{
    uint8_t id[8] = { 0xa1, 0xa1, 0xa1, 0xfe, tracknr/2, tracknr&1, r, 2 };

    write_field(tbuf, id, 5, crc16_ccitt(id, sizeof(id), 0xffff));
    write_fill(tbuf, 0x4e, 22);
}

static void air_supply_read_raw(
    struct disk *d, unsigned int tracknr, struct tbuf *tbuf)
{
    struct track_info *ti = &d->di->track[tracknr];
    const struct air_supply_data *data = (struct air_supply_data *)ti->dat;
    unsigned int i, nr_present = be16toh(data->nr_present);
    uint8_t dat[3 + 1 + SEC_BYTES] = { 0xa1, 0xa1, 0xa1, 0xfb };

    for (i = 0; (i < nr_present) && (i < NR_SECS); i++) {
        if (i) {
            write_id(tbuf, tracknr, i + 1);
            write_fill(tbuf, 0x00, 12);
        }
        memcpy(&dat[4], data->sec[i], SEC_BYTES);
        write_field(tbuf, dat, 1 + SEC_BYTES, be16toh(data->crc[i]));
        write_fill(tbuf, 0xff, 5);
    }

    if (nr_present == NR_SECS) {
        write_id(tbuf, tracknr, 1);
        write_fill(tbuf, 0x00, 8);
    }
}

struct track_handler air_supply_handler = {
    .bytes_per_sector = sizeof(struct air_supply_data),
    .nr_sectors = 1,
    .write_raw = air_supply_write_raw,
    .read_raw = air_supply_read_raw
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