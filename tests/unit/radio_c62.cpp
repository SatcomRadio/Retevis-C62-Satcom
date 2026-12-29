/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The C62's radio driver on a BK4819 that only keeps its registers: the
 * transmit deviation (REG_40) of each mode, and where it transmits.
 */

#include <catch2/catch_test_macros.hpp>
#include <string.h>
#include "drivers/baseband/BK4819.h"

static uint16_t regs[128];
static uint8_t cmd;
static bool haveCmd;

static int transfer(const struct spiDevice *, const void *tx, void *rx,
                    const size_t size)
{
    uint8_t reg = cmd & 0x7f;
    if (!haveCmd) {
        cmd = *(const uint8_t *)tx;
        haveCmd = true;
    } else if (tx != NULL && size == 2) {
        const uint8_t *b = (const uint8_t *)tx;
        regs[reg] = (uint16_t)((b[0] << 8) | b[1]);
    } else if (rx != NULL && size == 2) {
        ((uint8_t *)rx)[0] = (uint8_t)(regs[reg] >> 8);
        ((uint8_t *)rx)[1] = (uint8_t)regs[reg];
    }
    return 0;
}

static int pinMode(const struct gpioDev *, const uint8_t, const uint16_t)
{
    return 0;
}

static void pin(const struct gpioDev *, const uint8_t)
{
    haveCmd = false;
}

static const struct gpioApi api = { pinMode, pin, pin, NULL };
static const struct gpioDev c62_bk4819_gpio = { &api, NULL };
static const struct spiDevice spi = { transfer, NULL, NULL };
static const struct BK4819 c62_bk4819 = { &spi, { &c62_bk4819_gpio, 0 } };

#include "../../platform/drivers/baseband/radio_C62.cpp"

static const hwInfo_t hw = [] {
    hwInfo_t h;
    memset(&h, 0, sizeof(h));
    h.uhf_band = 1;
    h.uhf_minFreq = 200;
    h.uhf_maxFreq = 600;
    h.vhf_band = 1;
    h.vhf_minFreq = 100;
    h.vhf_maxFreq = 180;
    return h;
}();

extern "C" {
void delayUs(unsigned int)
{
}
void delayMs(unsigned int)
{
}
const hwInfo_t *platform_getHwInfo()
{
    return &hw;
}
void rtx_setTxRefuse(uint8_t)
{
}
/* A radio without a factory calibration: 5 W only */
void rfCal_init(const uint8_t *, size_t)
{
}
enum rfCalStatus rfCal_powerStatus(void)
{
    return RF_CAL_NO_FACTORY;
}
uint16_t rfCal_duty(uint32_t, uint32_t)
{
    return 0;
}
void rfCal_squelch(uint32_t, uint8_t, struct noiseSquelch *out)
{
    memset(out, 0, sizeof(*out));
}
#ifdef CONFIG_APRS
bool aprs_txAllowed(uint32_t)
{
    return true;
}
#endif
}

#define DEVIATION (regs[BK4819_REG_40] & 0x1fff)

TEST_CASE("C62 transmit deviation: YSF's own, the others' as measured",
          "[c62][radio]")
{
    static const enum opmode modes[] = {
        OPMODE_M17,   OPMODE_DMR, OPMODE_NXDN, OPMODE_P25, OPMODE_YSF,
#ifdef CONFIG_APRS
        OPMODE_APRS,
#endif
        OPMODE_DSTAR,
    };
    rtxStatus_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.rxFrequency = cfg.txFrequency = 439125000;
    cfg.txPower = 5000;
    bk4819_init(&c62_bk4819);
    /* The bits next to the field are not to change */
    regs[BK4819_REG_40] |= 0x2000;
    const uint16_t fm = regs[BK4819_REG_40];
    radio_init(&cfg);

    /* Each after each, also straight from YSF still transmitting */
    for (enum opmode from : modes)
        for (enum opmode to : modes) {
            INFO("mode " << int(from) << " to " << int(to));
            radio_setOpmode(from);
            radio_enableTx();
            REQUIRE(radioStatus == TX);
            radio_setOpmode(to);
            radio_enableTx();
            REQUIRE(radioStatus == TX);
            REQUIRE(DEVIATION == ((to == OPMODE_YSF) ? 0x15f7 : 0x1582));
            REQUIRE((regs[BK4819_REG_40] & 0xe000) == (fm & 0xe000));
            radio_disableRtx();
            radio_enableRx();
            REQUIRE(DEVIATION != 0x15f7);
            radio_setOpmode(OPMODE_FM);
            REQUIRE(regs[BK4819_REG_40] == fm);
            radio_enableTx();
            REQUIRE(radioStatus == TX);
            REQUIRE(regs[BK4819_REG_40] == fm);
            radio_disableRtx();
        }
}

TEST_CASE("C62 never transmits in the airband", "[c62][radio][airband]")
{
    static const struct {
        uint32_t rx, tx;
        bool allowed;
    } pairs[] = {
        { 107999999, 107999999, true },  { 108000000, 108000000, false },
        { 112000000, 112000000, false }, { 121500000, 121500000, false },
        { 136999999, 136999999, false }, { 137000000, 137000000, true },
        { 145000000, 121500000, false }, { 121500000, 145000000, false },
        { 145000000, 145000000, true },
    };
    rtxStatus_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.txPower = 5000;
    bk4819_init(&c62_bk4819);
    radio_init(&cfg);

    for (enum opmode mode : { OPMODE_FM, OPMODE_M17, OPMODE_DMR })
        for (const auto &p : pairs) {
            INFO("mode " << int(mode) << " rx " << p.rx << " tx " << p.tx);
            cfg.rxFrequency = p.rx;
            cfg.txFrequency = p.tx;
            radio_setOpmode(mode);
            radio_enableRx();
            radio_enableTx();
            REQUIRE((radioStatus == TX) == p.allowed);
            radio_disableRtx();
        }
}
