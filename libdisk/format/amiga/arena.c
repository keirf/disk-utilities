/*
 * disk/arena.c
 *
 * Custom format as used on Arena by Defcom
 *
 * Written in 2026 by Keith Krellwitz
 *
 * RAW TRACK LAYOUT:
 *  u32 0x448a448a Sync
 *  u16 filler            Skipped by the loader
 *  u16 odd[3000]         Raw words holding decoded bits 15,13,..,1
 *  u16 even[3000]        Raw words holding decoded bits 14,12,..,0
 *
 * The loader's blitter computes (odd & 0xaaaa) | ((even >> 1) & 0x5555),
 * so data is in even-numbered cells and clocks are in odd-numbered cells
 * of each word-aligned raw word (one cell out of phase with usual MFM).
 *
 * HOW IT IS WRITTEN:
 *  Because data cells come first, the stream is normal MFM if it is read one
 *  cell later. So we write:
 *    MFM 16 zero bits     The last cell is the first cell of the sync
 *    raw 0x89148914|bit0  The rest of the sync and the first data cell
 *    MFM 6001 bytes       All remaining data cells, plus one zero to pad
 *  This stores compactly in IPF and gives the same cells on disk.
 *
 * TRKTYP_arena data layout:
 *  u8 sector_data[6000]
 *
 * The loader does not checksum the track. Instead we warn if the clock
 * cells do not follow the MFM rule, which suggests a bad read.
 */

#include <libdisk/util.h>
#include <private/disk.h>

#define DATA_BYTES   6000
#define DATA_BITS    (DATA_BYTES * 8)
#define FILLER_CELLS 16
#define BLOCK_CELLS  DATA_BITS            /* $1770 raw bytes */
#define NR_CELLS     (FILLER_CELLS + 2 * BLOCK_CELLS)

/* Cell (from end of sync) holding decoded bit @i (MSB first) */
static unsigned int cell_of(unsigned int i)
{
    return FILLER_CELLS + ((i & 1) ? BLOCK_CELLS + (i - 1) : i);
}

static void *arena_write_raw(
    struct disk *d, unsigned int tracknr, struct stream *s)
{
    struct track_info *ti = &d->di->track[tracknr];
    uint8_t *cell = memalloc(NR_CELLS);

    while (stream_next_bit(s) != -1) {

        unsigned int i, bad;
        uint8_t *block;

        if (s->word != 0x448a448a)
            continue;
        /* 32 preamble cells, the last of which is the first sync cell */
        ti->data_bitoff = s->index_offset_bc - 31 - 31;

        for (i = 0; i < NR_CELLS; i++) {
            if (stream_next_bit(s) == -1)
                goto fail;
            cell[i] = s->word & 1;
        }

        for (i = FILLER_CELLS + 1, bad = 0; i < NR_CELLS - 1; i += 2)
            bad += cell[i] != !(cell[i-1] | cell[i+1]);
        if (bad)
            trk_warn(ti, tracknr, "%u bad clock cells, data may be corrupt",
                     bad);

        stream_next_index(s);
        block = memalloc(ti->len);
        for (i = 0; i < DATA_BITS; i++)
            block[i/8] |= cell[cell_of(i)] << (7 - (i & 7));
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

static void arena_read_raw(
    struct disk *d, unsigned int tracknr, struct tbuf *tbuf)
{
    struct track_info *ti = &d->di->track[tracknr];
    uint8_t *dat = (uint8_t *)ti->dat;
    uint8_t *cell = memalloc(NR_CELLS + 1); /* zeroed */
    unsigned int i, j;

    for (i = 0; i < DATA_BITS; i++)
        cell[cell_of(i)] = (dat[i/8] >> (7 - (i & 7))) & 1;

    tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 16, 0);
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, 0x89148914u | cell[0]);

    /* Data cells are the even-numbered ones: MFM adds the clocks */
    for (i = 2; i <= NR_CELLS; i += 16) {
        uint8_t x = 0;
        for (j = 0; j < 8; j++)
            x = (x << 1) | cell[i + 2*j];
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, x);
    }

    memfree(cell);
}

struct track_handler arena_handler = {
    .bytes_per_sector = DATA_BYTES,
    .nr_sectors = 1,
    .write_raw = arena_write_raw,
    .read_raw = arena_read_raw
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