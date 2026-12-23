/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <string.h>
#include "core/crc.h"
#include "rf_cal_c62.h"

#define ROWS (2 * RF_CAL_POINTS) /* UHF 0 to 4, VHF 5 to 9 */
#define VHF_BELOW_HZ 190000000u

/* The OEM journal */
#define JOURNAL_RECORD 0xBDCu
#define JOURNAL_ROWS 0x450u
#define JOURNAL_ROW 36u

struct factoryRow {
    uint32_t hz;
    uint16_t lowFrom, lowTo, highFrom, highTo; /* % */
} __attribute__((packed));

/* Stored changes */
#define POWER_ID 5
#define POWER_MAGIC 0x00065043u /* "CP", 6 duties a row */
#define SQL_ID 7                /* and the next two */
#define SQL_BLOCKS 3
#define SQL_BLOCK_ROWS 4
#define SQL_MAGIC 0x5343 /* "CS" */
#define SQL_VERSION 2

struct powerRecord {
    uint32_t magic;
    uint32_t factory; /* Fingerprint */
    uint16_t mask;    /* Rows changed; the others hold the default */
    uint16_t duty[ROWS][RF_CAL_POWERS];
    uint16_t crc;
} __attribute__((packed));

struct sqlRecord {
    uint16_t magic;
    uint8_t version;
    uint8_t block;
    uint32_t factory;
    uint8_t rows;
    uint8_t zero;
    uint64_t mask; /* Bit row * 9 + level - 1 */
    struct noiseSquelch lim[SQL_BLOCK_ROWS][NOISE_SQL_LEVELS];
    uint16_t crc;
} __attribute__((packed));

_Static_assert(sizeof(struct powerRecord) == 0x84, "power record layout");
_Static_assert(sizeof(struct sqlRecord) == 0xEC, "squelch record layout");

/*
 * The squelch levels as they come, the same at every frequency. RSSI from
 * -135 dBm (raw 50) in 5 dB steps to level 5, in 10 dB steps from there, as
 * sql_levelToDbm() has it. The receiver's own noise reads -101 to -104 dBm:
 * up to level 6 the RSSI holds nothing back on FM, and what tells a faint
 * signal, such as a satellite's, is how much noise and how many glitches a
 * level lets through. Level 1 lets nearly all; 7 is the default.
 */
static const struct noiseSquelch baseSql[NOISE_SQL_LEVELS] = {
    {  50,  46, 64, 70, 240, 255 },
    {  60,  50, 63, 70, 120, 200 },
    {  70,  50, 62, 70,  60, 120 },
    {  80,  50, 60, 70,  30,  60 },
    {  90,  50, 56, 70,  12,  30 },
    { 110,  65, 47, 70,   4,  24 },
    { 130,  80, 35, 69,   1,  20 },
    { 150,  80, 33, 69,   1,  15 },
    { 170, 140, 33, 68,   1,  15 },
};

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static bool factoryOk;
static struct factoryRow factory[ROWS];
static struct powerRecord power;
static bool powerDamaged;
static struct noiseSquelch sql[ROWS][NOISE_SQL_LEVELS];
static uint64_t sqlMask[SQL_BLOCKS];
static bool sqlDamaged[SQL_BLOCKS];

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return rd16(p) | ((uint32_t)rd16(p + 2) << 16);
}

static bool journalRecordOk(const uint8_t *r)
{
    if (r[0] != 'Z' || rd16(r + 2) != JOURNAL_RECORD)
        return false;
    uint8_t sum = 0;
    for (size_t i = 4; i < JOURNAL_RECORD; i++)
        sum = (uint8_t)(sum + r[i]);
    return sum == r[1];
}

static bool readFactory(const uint8_t *r, struct factoryRow *out)
{
    for (size_t i = 0; i < ROWS; i++) {
        const uint8_t *p = r + JOURNAL_ROWS + i * JOURNAL_ROW;
        struct factoryRow f = { rd32(p), rd16(p + 4), rd16(p + 6),
                                rd16(p + 8), rd16(p + 10) };
        bool uhf = i < RF_CAL_POINTS;
        if (f.lowFrom < 1 || f.lowTo < f.lowFrom || f.lowTo > 100
            || f.highFrom < 1 || f.highTo < f.highFrom || f.highTo > 100
            /* At least 0.1 % a watt between 5 and 10 W */
            || f.highTo <= f.lowTo)
            return false;
        if (uhf ? (f.hz < 200000000u || f.hz > 600000000u)
                : (f.hz < 100000000u || f.hz > 180000000u))
            return false;
        if (i % RF_CAL_POINTS != 0 && f.hz <= out[i - 1].hz)
            return false;
        out[i] = f;
    }
    return true;
}

/** FNV-1a of the factory rows: whose calibration the changes are for */
static uint32_t fingerprint(void)
{
    const uint8_t *p = (const uint8_t *)factory;
    uint32_t h = 0x811c9dc5u;
    for (size_t i = 0; i < sizeof(factory); i++)
        h = (h ^ p[i]) * 0x01000193u;
    return h;
}

static void defaultDuty(size_t row, uint16_t duty[RF_CAL_POWERS])
{
    uint32_t from = factory[row].lowTo * 10u;
    uint32_t to = factory[row].highTo * 10u;
    for (uint32_t i = 0; i < RF_CAL_POWERS; i++)
        duty[i] = (uint16_t)(from + (to - from) * i / (RF_CAL_POWERS - 1));
}

/** Rising, no more than all, and 5 W no less than the factory's */
static bool dutyOk(size_t row, const uint16_t duty[RF_CAL_POWERS])
{
    if (duty[0] < factory[row].lowTo * 10u)
        return false;
    for (size_t i = 0; i < RF_CAL_POWERS; i++)
        if (duty[i] < 1 || duty[i] > 1000 || (i > 0 && duty[i] <= duty[i - 1]))
            return false;
    return true;
}

static void defaultPower(void)
{
    memset(&power, 0, sizeof(power));
    power.magic = POWER_MAGIC;
    power.factory = fingerprint();
    for (size_t i = 0; i < ROWS; i++) {
        uint16_t duty[RF_CAL_POWERS];
        defaultDuty(i, duty);
        memcpy(power.duty[i], duty, sizeof(duty));
    }
}

static bool powerRecordOk(const struct powerRecord *r)
{
    if (r->magic != POWER_MAGIC || r->factory != fingerprint()
        || r->mask >= (1u << ROWS)
        || r->crc != crc_ccitt(r, offsetof(struct powerRecord, crc)))
        return false;
    for (size_t i = 0; i < ROWS; i++) {
        uint16_t duty[RF_CAL_POWERS];
        memcpy(duty, r->duty[i], sizeof(duty));
        if (!dutyOk(i, duty))
            return false;
    }
    return true;
}

static uint8_t blockRows(uint8_t block)
{
    uint8_t left = (uint8_t)(ROWS - block * SQL_BLOCK_ROWS);
    return (left > SQL_BLOCK_ROWS) ? SQL_BLOCK_ROWS : left;
}

static bool sqlRecordOk(const struct sqlRecord *r, uint8_t block)
{
    uint8_t rows = blockRows(block);
    if (r->magic != SQL_MAGIC || r->version != SQL_VERSION
        || r->block != block || r->zero != 0 || r->rows != rows
        || r->factory != fingerprint()
        || (r->mask >> (rows * NOISE_SQL_LEVELS)) != 0
        || r->crc != crc_ccitt(r, offsetof(struct sqlRecord, crc)))
        return false;
    for (size_t i = 0; i < rows; i++)
        for (size_t l = 0; l < NOISE_SQL_LEVELS; l++)
            if (!noiseSquelch_valid(&r->lim[i][l]))
                return false;
    return true;
}

void rfCal_init(const uint8_t *journal, size_t size)
{
    pthread_mutex_lock(&mutex);
    factoryOk = false;
    powerDamaged = false;
    memset(sqlMask, 0, sizeof(sqlMask));
    memset(sqlDamaged, 0, sizeof(sqlDamaged));
    for (size_t i = 0; i < ROWS; i++)
        memcpy(sql[i], baseSql, sizeof(baseSql));

    /* The newest record is the last valid one */
    for (size_t n = size / JOURNAL_RECORD; n > 0 && !factoryOk; n--) {
        const uint8_t *r = journal + (n - 1) * JOURNAL_RECORD;
        struct factoryRow rows[ROWS];
        if (journalRecordOk(r) && readFactory(r, rows)) {
            memcpy(factory, rows, sizeof(factory));
            factoryOk = true;
        }
    }
    if (!factoryOk) {
        pthread_mutex_unlock(&mutex);
        return;
    }

    defaultPower();
    struct powerRecord p;
    int ret = rfCal_load(POWER_ID, &p, sizeof(p));
    if (ret == 0 && powerRecordOk(&p))
        power = p;
    else if (ret != -1)
        powerDamaged = true;

    for (uint8_t b = 0; b < SQL_BLOCKS; b++) {
        struct sqlRecord r;
        ret = rfCal_load(SQL_ID + b, &r, sizeof(r));
        if (ret == 0 && sqlRecordOk(&r, b)) {
            sqlMask[b] = r.mask;
            /* Those not changed are as they come in this firmware, not as
             * they were in the one that saved the record */
            for (unsigned n = 0; n < blockRows(b) * NOISE_SQL_LEVELS; n++) {
                unsigned row = n / NOISE_SQL_LEVELS;
                unsigned l = n % NOISE_SQL_LEVELS;
                if ((r.mask >> n) & 1u)
                    sql[b * SQL_BLOCK_ROWS + row][l] = r.lim[row][l];
            }
        } else if (ret != -1) {
            sqlDamaged[b] = true;
        }
    }
    pthread_mutex_unlock(&mutex);
}

/**
 * The rows calibrated around a frequency, the same one twice past the ends.
 *
 * @return how far from a to b it is, of *den.
 */
static uint32_t around(uint32_t hz, size_t *a, size_t *b, uint32_t *den)
{
    size_t first = (hz < VHF_BELOW_HZ) ? RF_CAL_POINTS : 0;
    size_t last = first + RF_CAL_POINTS - 1;
    *den = 1;
    if (hz <= factory[first].hz) {
        *a = *b = first;
        return 0;
    }
    for (size_t i = first; i < last; i++) {
        if (hz < factory[i + 1].hz) {
            *a = i;
            *b = i + 1;
            *den = factory[i + 1].hz - factory[i].hz;
            return hz - factory[i].hz;
        }
    }
    *a = *b = last;
    return 0;
}

/** Between a and b, num / den of the way, rounded to nearest */
static int32_t between(int32_t a, int32_t b, uint32_t num, uint32_t den)
{
    int64_t d = (int64_t)(b - a) * num;
    return a + (int32_t)((d + ((d < 0) ? -(int64_t)den : (int64_t)den) / 2)
                         / (int64_t)den);
}

uint16_t rfCal_duty(uint32_t hz, uint32_t mw)
{
    uint16_t duty = 0;
    if (mw < RF_CAL_MIN_MW)
        mw = RF_CAL_MIN_MW;
    if (mw > RF_CAL_MAX_MW)
        mw = RF_CAL_MAX_MW;

    pthread_mutex_lock(&mutex);
    if (factoryOk) {
        size_t a, b, i = (mw - RF_CAL_MIN_MW) / 1000u;
        uint32_t den, num = around(hz, &a, &b, &den);
        duty = (uint16_t)between(power.duty[a][i], power.duty[b][i], num, den);
    }
    pthread_mutex_unlock(&mutex);
    return duty;
}

void rfCal_squelch(uint32_t hz, uint8_t level, struct noiseSquelch *out)
{
    if (level < 1)
        level = 1;
    if (level > NOISE_SQL_LEVELS)
        level = NOISE_SQL_LEVELS;

    pthread_mutex_lock(&mutex);
    if (!factoryOk) {
        *out = baseSql[level - 1];
    } else {
        size_t a, b;
        uint32_t den, num = around(hz, &a, &b, &den);
        const struct noiseSquelch *x = &sql[a][level - 1];
        const struct noiseSquelch *y = &sql[b][level - 1];
#define MIX(f) out->f = (uint8_t)between(x->f, y->f, num, den)
        MIX(openRssi);
        MIX(closeRssi);
        MIX(openNoise);
        MIX(closeNoise);
        MIX(openGlitch);
        MIX(closeGlitch);
#undef MIX
    }
    pthread_mutex_unlock(&mutex);
}

static size_t rowOf(bool vhf, uint8_t point)
{
    return (vhf ? RF_CAL_POINTS : 0u) + point;
}

bool rfCal_getPower(bool vhf, uint8_t point, uint32_t *hz,
                    uint16_t duty[RF_CAL_POWERS])
{
    if (point >= RF_CAL_POINTS)
        return false;
    pthread_mutex_lock(&mutex);
    bool ok = factoryOk;
    if (ok) {
        size_t row = rowOf(vhf, point);
        *hz = factory[row].hz;
        memcpy(duty, power.duty[row], sizeof(power.duty[row]));
    }
    pthread_mutex_unlock(&mutex);
    return ok;
}

bool rfCal_setPower(bool vhf, uint8_t point, uint32_t hz,
                    const uint16_t duty[RF_CAL_POWERS])
{
    if (point >= RF_CAL_POINTS)
        return false;
    size_t row = rowOf(vhf, point);
    bool ok = false;

    pthread_mutex_lock(&mutex);
    if (factoryOk && factory[row].hz == hz && dutyOk(row, duty)) {
        struct powerRecord r = power, back;
        memcpy(r.duty[row], duty, sizeof(r.duty[row]));
        r.mask |= (uint16_t)(1u << row);
        r.crc = crc_ccitt(&r, offsetof(struct powerRecord, crc));
        ok = rfCal_store(POWER_ID, &r, sizeof(r)) == 0
          && rfCal_load(POWER_ID, &back, sizeof(back)) == 0
          && memcmp(&r, &back, sizeof(r)) == 0;
        if (ok) {
            power = r;
            powerDamaged = false;
        }
    }
    pthread_mutex_unlock(&mutex);
    return ok;
}

bool rfCal_getSquelch(bool vhf, uint8_t point, uint8_t level, uint32_t *hz,
                      struct noiseSquelch *lim)
{
    if (point >= RF_CAL_POINTS || level < 1 || level > NOISE_SQL_LEVELS)
        return false;
    pthread_mutex_lock(&mutex);
    bool ok = factoryOk;
    if (ok) {
        size_t row = rowOf(vhf, point);
        *hz = factory[row].hz;
        *lim = sql[row][level - 1];
    }
    pthread_mutex_unlock(&mutex);
    return ok;
}

bool rfCal_setSquelch(bool vhf, uint8_t point, uint8_t level, uint32_t hz,
                      const struct noiseSquelch *lim)
{
    if (point >= RF_CAL_POINTS || level < 1 || level > NOISE_SQL_LEVELS
        || !noiseSquelch_valid(lim))
        return false;
    size_t row = rowOf(vhf, point);
    uint8_t block = (uint8_t)(row / SQL_BLOCK_ROWS);
    size_t in = row % SQL_BLOCK_ROWS;
    bool ok = false;

    pthread_mutex_lock(&mutex);
    if (factoryOk && factory[row].hz == hz) {
        struct sqlRecord r, back;
        memset(&r, 0, sizeof(r));
        r.magic = SQL_MAGIC;
        r.version = SQL_VERSION;
        r.block = block;
        r.factory = fingerprint();
        r.rows = blockRows(block);
        r.mask = sqlMask[block]
               | (1ull << (in * NOISE_SQL_LEVELS + level - 1));
        memcpy(r.lim, sql[block * SQL_BLOCK_ROWS],
               r.rows * sizeof(r.lim[0]));
        r.lim[in][level - 1] = *lim;
        r.crc = crc_ccitt(&r, offsetof(struct sqlRecord, crc));
        ok = rfCal_store(SQL_ID + block, &r, sizeof(r)) == 0
          && rfCal_load(SQL_ID + block, &back, sizeof(back)) == 0
          && memcmp(&r, &back, sizeof(r)) == 0;
        if (ok) {
            sql[row][level - 1] = *lim;
            sqlMask[block] = r.mask;
            sqlDamaged[block] = false;
        }
    }
    pthread_mutex_unlock(&mutex);
    return ok;
}

static uint8_t bits(uint64_t v)
{
    uint8_t n = 0;
    for (; v != 0; v &= v - 1)
        n++;
    return n;
}

static enum rfCalStatus statusOf(bool damaged, unsigned changed, unsigned all)
{
    if (!factoryOk)
        return RF_CAL_NO_FACTORY;
    if (damaged)
        return RF_CAL_DAMAGED;
    return (changed == 0)   ? RF_CAL_DEFAULT
         : (changed == all) ? RF_CAL_ALL
                            : RF_CAL_PARTIAL;
}

enum rfCalStatus rfCal_powerStatus(void)
{
    pthread_mutex_lock(&mutex);
    enum rfCalStatus s = statusOf(powerDamaged, bits(power.mask), ROWS);
    pthread_mutex_unlock(&mutex);
    return s;
}

uint8_t rfCal_squelchRows(void)
{
    pthread_mutex_lock(&mutex);
    uint8_t n = 0;
    for (size_t b = 0; b < SQL_BLOCKS; b++)
        n = (uint8_t)(n + bits(sqlMask[b]));
    pthread_mutex_unlock(&mutex);
    return n;
}

enum rfCalStatus rfCal_squelchStatus(void)
{
    uint8_t rows = rfCal_squelchRows();
    pthread_mutex_lock(&mutex);
    bool damaged = false;
    for (size_t b = 0; b < SQL_BLOCKS; b++)
        damaged = damaged || sqlDamaged[b];
    enum rfCalStatus s = statusOf(damaged, rows, ROWS * NOISE_SQL_LEVELS);
    pthread_mutex_unlock(&mutex);
    return s;
}

uint16_t rfCal_powerMask(void)
{
    pthread_mutex_lock(&mutex);
    uint16_t m = factoryOk ? power.mask : 0;
    pthread_mutex_unlock(&mutex);
    return m;
}

uint16_t rfCal_squelchMask(void)
{
    uint16_t m = 0;
    pthread_mutex_lock(&mutex);
    for (size_t row = 0; row < ROWS; row++) {
        uint64_t in = sqlMask[row / SQL_BLOCK_ROWS]
                   >> ((row % SQL_BLOCK_ROWS) * NOISE_SQL_LEVELS);
        if ((in & 0x1ff) != 0)
            m |= (uint16_t)(1u << row);
    }
    pthread_mutex_unlock(&mutex);
    return m;
}
