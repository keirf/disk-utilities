/*
 * disk/crime_time.c
 *
 * Custom format as used on Crime Time by Starbyte
 *
 * Written in 2026 by Keith Krellwitz
 *
 * RAW TRACK LAYOUT:
 *  u32 0x44894489 Sync
 *  Raw cell offsets from the end of sync:
 *    0      .. 50463   "odd" block (6308 raw bytes)
 *    50464  .. 100929  "even" block, data cells start at 50466
 *
 * The loader's blitter keeps the 0xaaaa cells of both blocks and shifts the
 * even block left by one. So, relative to the word-aligned sync:
 *    decoded bit 2n   = cell[2n]
 *    decoded bit 2n+1 = cell[50464 + 2n + 2]
 * Data therefore sits in even-numbered cells and clocks in odd-numbered
 * cells, one cell out of phase with the sync.
 *
 * HOW IT IS WRITTEN:
 *  Because data cells come first, the stream is normal MFM if it is read one
 *  cell later. So we write:
 *    MFM 16 zero bits     The last cell is the first cell of the sync
 *    raw 0x89128912|bit0  The rest of the sync and the first data cell
 *    MFM 6308 bytes       All remaining data cells
 *  This stores compactly in IPF and gives the same cells on disk.
 *
 * DECODED LAYOUT:
 *  u32 header          Not checksummed
 *  u32 dat[1575]
 *  u32 checksum        XOR of dat[]
 *
 * TRKTYP_crime_time data layout:
 *  u8 sector_data[6304]   (header + dat)
 */

#include <libdisk/util.h>
#include <private/disk.h>

#define BLOCK_BYTES  6308                 /* $18a4 */
#define BLOCK_CELLS  (BLOCK_BYTES * 8)
#define DATA_BITS    (BLOCK_BYTES * 8)
#define EVEN_START   (BLOCK_CELLS + 2)
/* Last cell used: the final even-block data bit */
#define NR_CELLS     (EVEN_START + DATA_BITS - 1)

/* Cell holding decoded bit @i (MSB first) */
static unsigned int cell_of(unsigned int i)
{
    return (i & 1) ? EVEN_START + (i - 1) : i;
}

static uint32_t checksum(const uint32_t *dat, unsigned int nr)
{
    uint32_t sum = 0;
    unsigned int i;

    /* Skip the header longword. XOR is independent of byte order. */
    for (i = 1; i < nr; i++)
        sum ^= dat[i];

    return sum;
}

static void *crime_time_write_raw(
    struct disk *d, unsigned int tracknr, struct stream *s)
{
    struct track_info *ti = &d->di->track[tracknr];
    uint8_t *cell = memalloc(NR_CELLS);

    while (stream_next_bit(s) != -1) {

        uint32_t dat[BLOCK_BYTES / 4];
        uint8_t *p = (uint8_t *)dat;
        unsigned int i;
        char *block;

        if (s->word != 0x44894489)
            continue;
        /* 32 preamble cells, the last of which is the first sync cell */
        ti->data_bitoff = s->index_offset_bc - 31 - 31;

        for (i = 0; i < NR_CELLS; i++) {
            if (stream_next_bit(s) == -1)
                goto fail;
            cell[i] = s->word & 1;
        }

        memset(dat, 0, sizeof(dat));
        for (i = 0; i < DATA_BITS; i++)
            p[i/8] |= cell[cell_of(i)] << (7 - (i & 7));

        if (checksum(dat, ti->len / 4) != dat[ti->len / 4])
            continue;

        stream_next_index(s);
        block = memalloc(ti->len);
        memcpy(block, dat, ti->len);
        set_all_sectors_valid(ti);
        ti->total_bits = s->track_len_bc;
        if ((int)ti->data_bitoff < 0)
            ti->data_bitoff += ti->total_bits;
        memfree(cell);
        return block;
    }

fail:
    memfree(cell);
    return NULL;
}

static void crime_time_read_raw(
    struct disk *d, unsigned int tracknr, struct tbuf *tbuf)
{
    struct track_info *ti = &d->di->track[tracknr];
    uint32_t dat[BLOCK_BYTES / 4];
    uint8_t *p = (uint8_t *)dat;
    uint8_t *cell = memalloc(NR_CELLS); /* zeroed */
    unsigned int i, j;

    memcpy(dat, ti->dat, ti->len);
    dat[ti->len / 4] = checksum(dat, ti->len / 4);

    for (i = 0; i < DATA_BITS; i++)
        cell[cell_of(i)] = (p[i/8] >> (7 - (i & 7))) & 1;

    tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 16, 0);
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, 0x89128912u | cell[0]);

    /* Data cells are the even-numbered ones: MFM adds the clocks */
    for (i = 2; i < NR_CELLS; i += 16) {
        uint8_t x = 0;
        for (j = 0; j < 8; j++)
            x = (x << 1) | cell[i + 2*j];
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, x);
    }

    memfree(cell);
}

struct track_handler crime_time_handler = {
    .bytes_per_sector = 6304,
    .nr_sectors = 1,
    .write_raw = crime_time_write_raw,
    .read_raw = crime_time_read_raw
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