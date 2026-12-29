/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <interfaces/platform.h>
#include <interfaces/delays.h>
#include <interfaces/nvmem.h>
#include <hwconfig.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/logging/log.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include "core/chlist.h"
#include <interfaces/audio.h>
#include "drivers/audio/csk6_codec.h"
#include "drivers/SPI/spi_zephyr.h"
#include "controller.h"
#include "dsp.h"
#ifdef C62_PCLINK_CMD
#include "pclink_c62.h"
#endif

static const hwInfo_t hwInfo = {
    .name = "c62",
    .hw_version = 0,
    .uhf_band = 1,
    .vhf_band = 1,
    /* Received and, but for the airband, transmitted on */
    .uhf_maxFreq = 600,
    .uhf_minFreq = 200,
    .vhf_maxFreq = 180,
    .vhf_minFreq = 100,
};

// ADC
#define ADC_RAW_CHARGING_HIGH  2150
#define ADC_RAW_CHARGING_LOW   2000
#define VBAT_SAMPLE_PERIOD_MS  20
#define PWR_OFF_DEBOUNCE_COUNT 10
static int32_t adc_vref = 0;
static bool is_battery_charging = false;
static uint16_t cached_vbat_mv = 0;
static bool vbat_valid = false;
static int64_t last_vbat_read_ms = 0;
static uint8_t pwr_off_count = 0;

/* crash_c62.c */
extern void c62_wdtDisable(void);
extern void c62_crashInit(void);

static uint16_t read_vbat_raw(void);

/**
 * Re-apply the ADC pin configuration, which the DSP firmware overwrites when
 * it starts.
 */
static void battery_restore_pins(void)
{
    struct adc_csk6_cfg {
        uint8_t pin;
        const struct pinctrl_dev_config *pcfg;
    };
    const struct adc_csk6_cfg *config = adc_dev->config;
    pinctrl_apply_state(config->pcfg, PINCTRL_STATE_DEFAULT);
}

static int battery_init(void)
{
    if (!device_is_ready(adc_dev)) {
        printk("ADC device not ready\n");
        return -1;
    }

    battery_restore_pins();

    // Configure ADC channel
    struct adc_channel_cfg channel_cfg = {
        .gain = ADC_GAIN_1,
        .reference = ADC_REF_INTERNAL,
        .channel_id = 2, // ADC2 channel (pin B08)
    };

    int ret = adc_channel_setup(adc_dev, &channel_cfg);
    if (ret < 0) {
        printk("Failed to setup ADC channel: %d\n", ret);
        return -2;
    }

    channel_cfg.channel_id = 1; // ADC1 channel (Charge detection)

    ret = adc_channel_setup(adc_dev, &channel_cfg);
    if (ret < 0) {
        printk("Failed to setup ADC channel: %d\n", ret);
        return -2;
    }

    // Read ADC reference voltage if supported
    adc_vref = adc_ref_internal(adc_dev);

    return 0;
}

#ifdef CONFIG_TETRA_LOG
/* tetra_log_c62.c */
extern void c62_tetraLogInit(void);
#endif

/**
 * Use the channel list image flashed at channel_list_partition, read in
 * place through the memory-mapped flash.
 */
static void channelListInit(void)
{
    const void *image =
        (const void *)(DT_REG_ADDR(DT_NODELABEL(flash0))
                       + FIXED_PARTITION_OFFSET(channel_list_partition));
    int ret = chlist_open(image, FIXED_PARTITION_SIZE(channel_list_partition));

    if (ret == 0)
        printk("Channel list: %u channels, %u TETRA names\n",
               (unsigned)chlist_channelCount(), (unsigned)chlist_idCount());
    else if (ret == -1)
        printk("Channel list: none flashed\n");
    else if (ret == CHLIST_ERR_SUPER62)
        printk("Channel list: rejected incompatible Super62 image\n");
    else
        printk("Channel list: not used, damaged or other version (%d)\n", ret);
}

/* What starting the DSP gave, for the self test (selftest_c62.c) */
int c62_dspResult = -1;

void platform_init_csk6()
{
    /*
     * Disable AON watchdog immediately on boot (BEFORE the power-knob wait
     * loop) so charging with the power knob off never reset-loops.
     */
    c62_wdtDisable();
    c62_crashInit();

#ifdef CONFIG_TETRA_LOG
    c62_tetraLogInit();
#endif

    channelListInit();

    /* Settings and VFO storage, read by state_init() */
    nvm_init();

    // Configure the PTT key as input with pull-up
    gpio_pin_configure_dt(&button_ptt, GPIO_INPUT);
#ifdef C62_PCLINK_CMD
    /* The PTT pad also takes the PC link's commands */
    pclink_padInit();
#endif

    // Configure light pins as outputs and set initial state
    gpio_pin_configure_dt(&led_white, GPIO_OUTPUT_INACTIVE);
    gpio_pin_configure_dt(&led_green, GPIO_OUTPUT_INACTIVE);
    gpio_pin_configure_dt(&led_keyboard, GPIO_OUTPUT_INACTIVE);

    /* Init ADC for Battery reading */
    battery_init();

    /* C62 can boot with power button off when charging.
     * That's why we put a wait here until the power button is switched on.
     * Use an unthrottled raw read so boot-on is instant.
     */
    do {
        sleepFor(0, 10);
    } while (read_vbat_raw() <= 3000);
    pwr_off_count = 0;

    // Enable keyboard backlight
    gpio_pin_set_dt(&led_keyboard, 1);

    /* Initialise BK4819 SPI bus and transceiver */
    spiZephyr_init(c62_bk4819.spi);
    bk4819_init(&c62_bk4819);

    /*
     * Start the DSP only now, after the BK4819 microphone input has settled.
     * The battery reading also tells the power knob state, so restore its
     * pins once the DSP is up.
     */
    int ret = lsf_dsp_init();
    if (ret == 0)
        ret = lsf_controller_init();

    c62_dspResult = ret;
    battery_restore_pins();

    /* Initialise audio, which runs on the DSP */
    if (ret == 0)
        audio_init();
    else
        printk("DSP start failed, no audio: %d\n", ret);
}

void platform_terminate()
{
    c62_wdtDisable();

    /*
     * C62 does not have a proper power on/off mechanism and the MCU is
     * always powered. Thus, for turn off, perform a system reset.
     */
    NVIC_SystemReset();
    while (1)
        ;
}

/**
 * Unthrottled ADC read for battery voltage (ADC2, B08) and charger detect
 * (ADC1). Returns cached_vbat_mv on transient ADC read failure.
 */
static uint16_t read_vbat_raw(void)
{
#define ADC_NUM_CHANNELS 2
    static int16_t adc_raw_buffer[ADC_NUM_CHANNELS];
    static struct adc_sequence sequence = {
        /* individual channels will be added below */
        /* BIT(2) Channel 2 (BAT_DET), BIT(1) Channel 1 (Charge detection) */
        .channels = BIT(2) | BIT(1),
        .buffer = adc_raw_buffer,
        /* buffer size in bytes, not number of samples */
        .buffer_size = sizeof(adc_raw_buffer),
        .resolution = 11, // 11-bit resolution
    };

    // Reset ADC channels to read
    sequence.channels = BIT(1) | BIT(2);

    // Read ADC value
    int ret = adc_read(adc_dev, &sequence);
    if (ret < 0) {
        printk("Failed to read ADC: %d\n", ret);
        return cached_vbat_mv;
    }

    if (!is_battery_charging && adc_raw_buffer[0] > ADC_RAW_CHARGING_HIGH) {
        is_battery_charging = true;
        printk("\n** Charging started **\n");
    } else if (is_battery_charging
               && adc_raw_buffer[0] < ADC_RAW_CHARGING_LOW) {
        is_battery_charging = false;
        printk("\n** Charging stopped **\n");
    }

    int32_t bat_det_value =
        adc_raw_buffer[1]
        - 2048; // Adjust for 11-bit ADC with bipolar range (-2048 to 2047)
    adc_raw_to_millivolts(adc_vref, ADC_GAIN_1, 11 /* adc resolution */,
                          &bat_det_value);
    if (bat_det_value < 0)
        bat_det_value = 0;

    // Adapt for voltage divider 200K and 100K
    uint32_t battery_voltage_mv = (uint32_t)bat_det_value * 3u;

    cached_vbat_mv = (uint16_t)battery_voltage_mv;
    vbat_valid = true;
    last_vbat_read_ms = k_uptime_get();
    return cached_vbat_mv;
}

/**
 * Read battery voltage using ADC2 on pin B08, rate-limited to once per 20 ms.
 * @return: Battery voltage in millivolts (mV)
 */
uint16_t platform_getVbat()
{
    int64_t now = k_uptime_get();
    if (vbat_valid && (now - last_vbat_read_ms) < VBAT_SAMPLE_PERIOD_MS)
        return cached_vbat_mv;

    return read_vbat_raw();
}

bool platform_isCharging()
{
    return is_battery_charging;
}

uint8_t platform_getMicLevel()
{
    /* Peak of the microphone, while it is captured: transmitting, or
     * monitored for VOX */
    return csk6codec_getMicLevel();
}

uint8_t platform_getVolumeLevel()
{
    return 0;
}

int8_t platform_getChSelector()
{
    return 0;
}

bool platform_getPttStatus()
{
#ifdef C62_REMOTE
    /* The PTT pad carries the remote control's UART RX */
    return false;
#endif
#ifdef C62_PCLINK_CMD
    /* The computer's PTT, while its audio keeps coming */
    if (pclink_remotePtt())
        return true;
    /* The button, as the pad watcher reads it (2 ms): pressed only when
     * the pad is held low, not when the computer's data goes past */
    return pclink_pttDown();
#endif
    return gpio_pin_get_dt(&button_ptt);
}

bool platform_pwrButtonStatus()
{
    /* Return true if battery voltage is above 3V.
     * Debounce power-off over PWR_OFF_DEBOUNCE_COUNT consecutive readings
     * <= 3000 mV so a single transient ADC glitch cannot shut the radio down.
     */
    if (platform_getVbat() > 3000) {
        pwr_off_count = 0;
        return true;
    }
    if (pwr_off_count < PWR_OFF_DEBOUNCE_COUNT)
        pwr_off_count++;
    return pwr_off_count < PWR_OFF_DEBOUNCE_COUNT;
}

void platform_ledOn(led_t led)
{
    switch (led) {
        case WHITE:
            gpio_pin_set_dt(&led_white, 1);
            break;
        case GREEN:
            gpio_pin_set_dt(&led_green, 1);
            break;
        case RED:
            // Controlled by PA activation
            break;
        default:
            break;
    }
}

void platform_ledOff(led_t led)
{
    switch (led) {
        case WHITE:
            gpio_pin_set_dt(&led_white, 0);
            break;
        case GREEN:
            gpio_pin_set_dt(&led_green, 0);
            break;
        case RED:
            // Controlled by PA dactivation
            break;
        default:
            break;
    }
}

void platform_beepStart(uint16_t freq)
{
    /* Mix beep directly in the CSK6 codec worker without disturbing RX audio */
    csk6codec_beepStart(freq);
}

void platform_beepStop()
{
    csk6codec_beepStop();
}

const hwInfo_t *platform_getHwInfo()
{
    return &hwInfo;
}
