/*
 * disk/teen_agent.c
 *
 * Custom format as used on Teen Agent by Metropolis.
 *
 * Written in 2026 by Keith Krellwitz
 *
 * RAW TRACK LAYOUT:
 *  u32 0x14891489 Sync
 *  u32 0x2aaaaaaa
 *  u32 dat[ti->len/4]
 *  u32 checksum 1 (d3) - sum of each u32 of even/odd decoded 
 *                        data eor'd with 0xFEDCBA98
 *  u32 checksum 2 (d4) - eor'd raw u32 & 0x55555555
 * 
 * 
 * TRKTYP_teen_agent data layout:
 *  u8 sector_data[6784]
 * 
 */

#include <libdisk/util.h>
#include <private/disk.h>

const static uint32_t KEY = 0xFEDCBA98;

static void *teen_agent_write_raw(
    struct disk *d, unsigned int tracknr, struct stream *s)
{
    struct track_info *ti = &d->di->track[tracknr];

    while (stream_next_bit(s) != -1) {

        uint32_t raw[2], dat[ti->len/4], csum1, d3, csum2, d4;
        unsigned int i;
        char *block;

        if (s->word != 0x14891489)
            continue;
        ti->data_bitoff = s->index_offset_bc - 31;

        if (stream_next_bits(s, 32) == -1)
            goto fail;

        if (s->word != 0x2aaaaaaa)
            continue;

        d3 = 0xffffffff;
        for (i = d4 = 0; i < ti->len/4; i++) {
            if (stream_next_bytes(s, raw, 8) == -1)
                goto fail;
            mfm_decode_bytes(bc_mfm_even_odd, 4, raw, &dat[i]);
            d3 += be32toh(dat[i]) ^ KEY;
            d4 ^= be32toh(raw[0]) & 0x55555555;
            d4 ^= be32toh(raw[1]) & 0x55555555;
        }

        d4 &= 0x55555555;

        if (stream_next_bytes(s, raw, 8) == -1)
            goto fail;
        mfm_decode_bytes(bc_mfm_even_odd, 4, raw, &csum1);

        if (be32toh(csum1) != d3)
            continue;

        if (stream_next_bytes(s, raw, 8) == -1)
            goto fail;
        mfm_decode_bytes(bc_mfm_even_odd, 4, raw, &csum2);

        if (be32toh(csum2) != d4)
            continue;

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

static void teen_agent_read_raw(
    struct disk *d, unsigned int tracknr, struct tbuf *tbuf)
{
    struct track_info *ti = &d->di->track[tracknr];
    uint32_t *dat = (uint32_t *)ti->dat, raw[2], d3, d4;
    unsigned int i;

    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, 0x14891489);
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, 0x2aaaaaaa);

    d3 = 0xffffffff;
    for (i = d4 = 0; i < ti->len/4; i++) {
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm_even_odd, 32, be32toh(dat[i]));
        mfm_encode_bytes(bc_mfm_even_odd, 4, &dat[i], raw, be32toh(raw[1]));
        d4 ^= be32toh(raw[0]) & 0x55555555;
        d4 ^= be32toh(raw[1]) & 0x55555555;
        d3 += be32toh(dat[i]) ^ KEY;
    }
    d4 &= 0x55555555;

    tbuf_bits(tbuf, SPEED_AVG, bc_mfm_even_odd, 32, d3);
    tbuf_bits(tbuf, SPEED_AVG, bc_mfm_even_odd, 32, d4);
}

struct track_handler teen_agent_handler = {
    .bytes_per_sector = 6784,
    .nr_sectors = 1,
    .write_raw = teen_agent_write_raw,
    .read_raw = teen_agent_read_raw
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
