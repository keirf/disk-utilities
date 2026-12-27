/*
 * disk/adam_brierley_protection.c
 *
 * Adam Brierley variable-density protection, as used on 
 * Black Hornet
 * Cohort
 * Insector Hecti In The Inter Change
 * 
 * (CAPS density type "Adam Brierley Amiga")
 *
 * Written in 2026 by Keith Krellwitz
 *
 * TRACK 0.0 (TRKTYP_adam_brierley_boot):
 *  u32 0x89148914 Sync
 *  MFM 324 bytes          Extra block, no known checksum
 *  11 x {
 *    MFM 2 zero bytes     (not before the first sector)
 *    u32 0x44894489 Sync
 *    MFM 540 bytes        AmigaDOS sector, checksums verified
 *  }
 *  The stored data is the MFM data bits, so sector order is preserved.
 *
 * TRACK 0.1 (TRKTYP_adam_brierley_protection)
 * RAW TRACK LAYOUT (102800 cells, as in the official IPF):
 *  MFM 32 zero bytes
 *  u32 0x44894489 Sync
 *  MFM 32 zero bytes
 *  6 x {
 *    u32 0x89148914 Sync
 *    MFM 1040 zero bytes
 *  }
 *  Gap
 *
 * Region densities are 110%, 105%, 100%, 95%, 90% and 85% of the nominal
 * cell time, so each region reads quicker than the one before.
 *
 * No data is stored. The decoder checks the first five regions, as the
 * loader times five. The sixth is too fast for libdisk's PLL to follow.
 */

#include <libdisk/util.h>
#include <private/disk.h>

#define NR_REGIONS    6
#define NR_CHECKED    5
#define REGION_BYTES  1040
#define REGION_CELLS  (REGION_BYTES * 16)
#define TRACK_CELLS   102800

/* Nominal step between regions is 5%. Require at least 2.5%. */
#define MIN_STEP      25

#define EXTRA_BYTES   324
#define NR_SECTORS    11
#define SECTOR_BYTES  540
#define BOOT_BYTES    (EXTRA_BYTES + NR_SECTORS * SECTOR_BYTES)
#define BOOT_CELLS    105192

/* Read @bytes of MFM data from the stream. */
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

/* AmigaDOS checksum over MFM data bytes: EOR of big-endian 16-bit words */
static int csum_ok(const uint8_t *p, unsigned int bytes, const uint8_t *csum)
{
    uint16_t sum = 0;
    unsigned int i;

    for (i = 0; i < bytes; i += 2)
        sum ^= (p[i] << 8) | p[i+1];

    return !csum[0] && !csum[1] && (((csum[2] << 8) | csum[3]) == sum);
}

static void *adam_brierley_boot_write_raw(
    struct disk *d, unsigned int tracknr, struct stream *s)
{
    struct track_info *ti = &d->di->track[tracknr];

    while (stream_next_bit(s) != -1) {

        uint8_t dat[BOOT_BYTES], *sec;
        unsigned int i, pos;
        uint32_t start;
        char *block;

        if (s->word != 0x89148914)
            continue;
        start = s->index_offset_bc - 31;

        if (read_mfm(s, dat, EXTRA_BYTES) == -1)
            return NULL;

        for (i = 0; i < NR_SECTORS; i++) {
            sec = &dat[EXTRA_BYTES + i * SECTOR_BYTES];

            for (pos = 0; pos < 2000; pos++) {
                if (stream_next_bit(s) == -1)
                    return NULL;
                if (s->word == 0x44894489)
                    break;
            }
            if (s->word != 0x44894489)
                break;

            if (read_mfm(s, sec, SECTOR_BYTES) == -1)
                return NULL;

            /* Header: info+label. Data: 512 bytes. */
            if (!csum_ok(sec, 20, &sec[20]) ||
                !csum_ok(&sec[28], 512, &sec[24]))
                break;
        }

        if (i != NR_SECTORS)
            continue;

        stream_next_index(s);
        block = memalloc(ti->len);
        memcpy(block, dat, ti->len);
        set_all_sectors_valid(ti);
        ti->data_bitoff = start;
        ti->total_bits = BOOT_CELLS;
        return block;
    }

    return NULL;
}

static void adam_brierley_boot_read_raw(
    struct disk *d, unsigned int tracknr, struct tbuf *tbuf)
{
    struct track_info *ti = &d->di->track[tracknr];
    uint8_t *dat = (uint8_t *)ti->dat;
    unsigned int i, j;

    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, 0x89148914);
    for (j = 0; j < EXTRA_BYTES; j++)
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, *dat++);

    for (i = 0; i < NR_SECTORS; i++) {
        if (i)
            tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 16, 0);
        tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, 0x44894489);
        for (j = 0; j < SECTOR_BYTES; j++)
            tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, *dat++);
    }
}

struct track_handler adam_brierley_boot_handler = {
    .bytes_per_sector = BOOT_BYTES,
    .nr_sectors = 1,
    .write_raw = adam_brierley_boot_write_raw,
    .read_raw = adam_brierley_boot_read_raw
};

static void *adam_brierley_protection_write_raw(
    struct disk *d, unsigned int tracknr, struct stream *s)
{
    struct track_info *ti = &d->di->track[tracknr];

    while (stream_next_bit(s) != -1) {

        uint32_t speed, prev = 0;
        unsigned int i, pos;

        if (s->word != 0x44894489)
            continue;

        for (i = 0; i < NR_CHECKED; i++) {
            /* The next region sync must follow shortly */
            for (pos = 0; pos < 2000; pos++) {
                if (stream_next_bit(s) == -1)
                    return NULL;
                if (s->word == 0x89148914)
                    break;
            }
            if (s->word != 0x89148914)
                break;

            s->latency = 0;
            if (stream_next_bits(s, REGION_CELLS) == -1)
                return NULL;
            /* Time per cell relative to 2000ns, in 0.1% units */
            speed = s->latency / (REGION_CELLS * 2);
            if (i && (speed + MIN_STEP > prev))
                break;
            prev = speed;
        }

        if (i != NR_CHECKED)
            continue;

        ti->data_bitoff = 0;
        ti->total_bits = TRACK_CELLS;
        return memalloc(0);
    }

    return NULL;
}

static void adam_brierley_protection_read_raw(
    struct disk *d, unsigned int tracknr, struct tbuf *tbuf)
{
    static const uint16_t speed[NR_REGIONS] = {
        1100, 1050, 1000, 950, 900, 850 };
    unsigned int i, j;

    for (j = 0; j < 32; j++)
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, 0);
    tbuf_bits(tbuf, SPEED_AVG, bc_raw, 32, 0x44894489);
    for (j = 0; j < 32; j++)
        tbuf_bits(tbuf, SPEED_AVG, bc_mfm, 8, 0);

    for (i = 0; i < NR_REGIONS; i++) {
        tbuf_bits(tbuf, speed[i], bc_raw, 32, 0x89148914);
        for (j = 0; j < REGION_BYTES; j++)
            tbuf_bits(tbuf, speed[i], bc_mfm, 8, 0);
    }
}

struct track_handler adam_brierley_protection_handler = {
    .write_raw = adam_brierley_protection_write_raw,
    .read_raw = adam_brierley_protection_read_raw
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
