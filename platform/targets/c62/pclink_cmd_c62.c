/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * PC link commands: what the computer sends to the radio over the
 * programming cable (see pclink_c62.h for the commands).
 *
 * The cable's host TX line arrives on GPIOA_15, which is also the PTT
 * button's input. The pad is left as UART2 RXD, so commands come in, until
 * the line is held low: a PTT press. The UART takes that for a character of
 * zeros with a break; the computer never sends a zero. The break flag alone
 * is not enough: the console driver reads the line status while it prints,
 * which clears the flag, and a press went unseen. The zero stays in the
 * FIFO. A press missed all the same is found by looking at the pad as a
 * GPIO every SAMPLE_TICKS, for a moment, while the line is quiet.
 *
 * The pad then goes back to its GPIO function, and PTT reads as always,
 * until the line has been high again for RELEASE_TICKS: then UART again
 * (after UNCONFIRMED_TICKS if the button never read as pressed: a glitch).
 * platform_getPttStatus() asks pclink_pttPadIsGpio() first: in UART mode
 * the button is not pressed.
 *
 * A 2 ms kernel timer watches the pad, in interrupt context, so the switch
 * doesn't wait for a busy CPU: the PTT is felt within a few ms. The lines
 * are read by the log sender, which has time for them.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/drivers/gpio.h>
#include <IOMuxManager.h>
#include <hwconfig.h>
#include "core/state.h"
#include "core/ui.h"
#include "rtx/rtx.h"
#include "interfaces/keyboard.h"
#include "pclink_c62.h"
#ifdef CONFIG_APRS
#include "core/aprs.h"
#endif

/* keyboard_c62.c: hold keys as if pressed, for a time */
extern void kbd_c62_remotePress(uint32_t keys, uint32_t ms);

/* A short press, and one past the long-press time (700 ms, input.h) */
#define KEY_SHORT_MS 150
#define KEY_LONG_MS 900
#define KEY_GAP_MS 60
#define KEY_QUEUE_LEN 16

static struct {
    uint32_t keys;
    uint16_t holdMs;
} keyQueue[KEY_QUEUE_LEN];
static uint8_t keyQHead;
static uint8_t keyQTail;
static int64_t keyNextAt;

static void keyQueuePump(void)
{
    if (keyQTail == keyQHead)
        return;
    int64_t now = k_uptime_get();
    if (now < keyNextAt)
        return;
    uint8_t idx = keyQTail % KEY_QUEUE_LEN;
    uint32_t keys = keyQueue[idx].keys;
    uint16_t hold = keyQueue[idx].holdMs;
    keyQTail++;
    kbd_c62_remotePress(keys, hold);
    keyNextAt = now + hold + KEY_GAP_MS;
}

static const struct {
    const char *name;
    uint32_t key;
} keyNames[] = {
    { "0", KEY_0 },         { "1", KEY_1 },       { "2", KEY_2 },
    { "3", KEY_3 },         { "4", KEY_4 },       { "5", KEY_5 },
    { "6", KEY_6 },         { "7", KEY_7 },       { "8", KEY_8 },
    { "9", KEY_9 },         { "star", KEY_STAR }, { "hash", KEY_HASH },
    { "green", KEY_ENTER }, { "red", KEY_ESC },   { "up", KEY_UP },
    { "down", KEY_DOWN },   { "side", KEY_MONI }, { "p1", KEY_F1 },
    { "p2", KEY_F2 },
};

/**
 * "@k name[+name...] [l]": press keys together, l for a long press.
 * @return false for an unknown key.
 */
static bool pressKeys(char *spec, bool longPress)
{
    uint32_t keys = 0;
    for (char *name = strtok(spec, "+"); name; name = strtok(NULL, "+")) {
        size_t i = 0;
        while (i < sizeof(keyNames) / sizeof(keyNames[0])
               && strcmp(name, keyNames[i].name) != 0)
            i++;
        if (i == sizeof(keyNames) / sizeof(keyNames[0]))
            return false;
        keys |= keyNames[i].key;
    }
    if (keys == 0)
        return false;
    if ((uint8_t)(keyQHead - keyQTail) >= KEY_QUEUE_LEN)
        return false;
    uint8_t idx = keyQHead % KEY_QUEUE_LEN;
    keyQueue[idx].keys = keys;
    keyQueue[idx].holdMs = longPress ? KEY_LONG_MS : KEY_SHORT_MS;
    keyQHead++;
    keyQueuePump();
    return true;
}

/* Raw DesignWare UART registers, as the log sender uses them */
#define UART_BASE DT_REG_ADDR(DT_CHOSEN(zephyr_console))
#define UART_RBR 0x00
#define UART_LSR 0x14
#define LSR_DR BIT(0)
#define LSR_PE BIT(2)
#define LSR_FE BIT(3)
#define LSR_BI BIT(4)

#define PTT_PIN 15
#define TICK_MS 2
/* The PTT released this long: the pad goes back to the UART */
#define RELEASE_TICKS 25
/* A zero on the line, but the button not pressed: back this soon */
#define UNCONFIRMED_TICKS 3
/* The pad looked at as a GPIO this often while it is the UART: 20 ms, and
 * only after this long without a character: a look in the middle of one
 * found its start bit low, took it for the PTT, and with the computer's
 * audio streaming the pad never came back (2026-12-03, DMR keyed itself
 * over and over with the radio's own microphone) */
#define SAMPLE_TICKS 10
#define SAMPLE_QUIET_TICKS 10
/* Pressed: low at each of PRESS_LOOKS looks PRESS_GAP_US apart. No
 * character on the line stays low that long (87 us at most), the button
 * does */
#define PRESS_LOOKS 3
#define PRESS_GAP_US 50
/* Pressed only once low this long: plugging the cable in grounds the pad
 * for a moment as the plug slides in, and keyed the radio */
#define PRESS_CONFIRM_TICKS (100 / TICK_MS)
/* After the switch to the UART, what it saw before is not a break */
#define SETTLE_TICKS 2
/* The FIFO holds 32 characters: 23 arrive in 2 ms at 115200 baud */
#define READ_MAX 32
/* Room for the computer's audio while the log sender is busy sending an
 * info packet (~80 ms of it at 115200 baud) */
#define RX_RING 2048
/* "@a " and 20 ms of audio in base64 (112); "@s meta " and its 52; "@x "
 * and the longest AX.25 frame (330 bytes) in base64 (443) */
#define CMD_LINE_MAX 448

static struct k_timer padTimer;

/*
 * The commands are carried out by a thread of their own, every CMD_POLL_MS:
 * the log sender, which did it before, shares its priority with the rtx
 * thread while DMR raises it, and at the start of a DMR transmission it
 * missed its turn long enough for the computer's audio to stop (the PTT
 * failsafe dropped the call after 0.8 s, nothing sent).
 */
#define CMD_POLL_MS 5
#define CMD_STACK_SIZE 4096 /* A calibration saved takes some */
#define CMD_PRIORITY (K_LOWEST_APPLICATION_THREAD_PRIO - 3)
static struct k_thread cmdThread;
Z_KERNEL_STACK_DEFINE_IN(cmdStack, CMD_STACK_SIZE,
                         __attribute__((section(".psram_section"))));
static uint32_t gpioFunction;
static volatile bool padIsGpio = true;
static uint8_t releasedTicks;
static uint8_t settleTicks;
static uint8_t sampleTicks;
static uint8_t quietTicks;
static bool confirmed;
static uint8_t lowTicks;      /* Ticks the pad has read low in a row */
static volatile bool pttDown; /* The PTT as the radio reads it */

/** The pad held low: the button, not a character going past */
static bool padLow(void)
{
    for (int i = 0; i < PRESS_LOOKS; i++) {
        if (gpio_pin_get_dt(&button_ptt) <= 0)
            return false;
        if (i < PRESS_LOOKS - 1)
            k_busy_wait(PRESS_GAP_US);
    }
    return true;
}

/* Characters from the timer to the log sender; 0 marks a damaged one */
static uint8_t rx[RX_RING] __attribute__((section(".psram_section")));
static volatile uint32_t rxHead;
static volatile uint32_t rxTail;
static volatile bool rxOverflow;

static char line[CMD_LINE_MAX];
static size_t lineLen;
static bool lineBad;
static bool lineOverflow;
static uint32_t commands;

static void drainUart(void)
{
    for (int i = 0; i < READ_MAX; i++) {
        if (!(sys_read32(UART_BASE + UART_LSR) & LSR_DR))
            break;
        (void)sys_read32(UART_BASE + UART_RBR);
    }
}

static void toUart(void)
{
    IOMuxManager_PinConfigure(CSK_IOMUX_PAD_A, PTT_PIN, CSK_IOMUX_FUNC_ALTER3);
    padIsGpio = false;
    settleTicks = SETTLE_TICKS;
}

static void toGpio(void)
{
    IOMuxManager_PinConfigure(CSK_IOMUX_PAD_A, PTT_PIN, gpioFunction);
    padIsGpio = true;
    releasedTicks = 0;
    confirmed = false;
    lowTicks = 0;
    /* A command cut by the press is dropped */
    uint32_t head = rxHead;
    uint32_t tail = __atomic_load_n(&rxTail, __ATOMIC_ACQUIRE);
    if (head - tail < RX_RING) {
        rx[head % RX_RING] = 0;
        __atomic_store_n(&rxHead, head + 1, __ATOMIC_RELEASE);
    } else {
        __atomic_store_n(&rxOverflow, true, __ATOMIC_RELEASE);
    }
}

static void padTick(struct k_timer *timer)
{
    (void)timer;

    if (padIsGpio) {
        if (padLow()) {
            releasedTicks = 0;
            confirmed = true;
            if (lowTicks < PRESS_CONFIRM_TICKS)
                lowTicks++;
            pttDown = (lowTicks >= PRESS_CONFIRM_TICKS);
            return;
        }
        lowTicks = 0;
        pttDown = false;
        if (++releasedTicks >= (confirmed ? RELEASE_TICKS : UNCONFIRMED_TICKS))
            toUart();
        return;
    }
    pttDown = false;

    if (settleTicks > 0) {
        settleTicks--;
        drainUart();
        (void)sys_read32(UART_BASE + UART_LSR);
        return;
    }

    bool quiet = true;
    for (int i = 0; i < READ_MAX; i++) {
        uint32_t lsr = sys_read32(UART_BASE + UART_LSR);
        if (lsr & LSR_BI) {
            (void)sys_read32(UART_BASE + UART_RBR);
            toGpio();
            return;
        }
        if (!(lsr & LSR_DR))
            break;
        quiet = false;
        uint8_t ch = (uint8_t)sys_read32(UART_BASE + UART_RBR);
        /* The line held low: the break flag may have been read away */
        if (ch == 0) {
            toGpio();
            return;
        }
        if (lsr & (LSR_FE | LSR_PE))
            ch = 0;
        uint32_t head = rxHead;
        uint32_t tail = __atomic_load_n(&rxTail, __ATOMIC_ACQUIRE);
        if (head - tail < RX_RING) {
            rx[head % RX_RING] = ch;
            __atomic_store_n(&rxHead, head + 1, __ATOMIC_RELEASE);
        } else {
            __atomic_store_n(&rxOverflow, true, __ATOMIC_RELEASE);
        }
    }

    /* A press missed all the same: a look at the pad as a GPIO, once the
     * line has been quiet a while (no character to cut into) */
    quietTicks = quiet ? (quietTicks < 255 ? quietTicks + 1 : 255) : 0;
    if (quietTicks >= SAMPLE_QUIET_TICKS && ++sampleTicks >= SAMPLE_TICKS) {
        sampleTicks = 0;
        IOMuxManager_PinConfigure(CSK_IOMUX_PAD_A, PTT_PIN, gpioFunction);
        k_busy_wait(2);
        if (padLow()) {
            toGpio();
            confirmed = true;
            lowTicks = 1;
            return;
        }
        IOMuxManager_PinConfigure(CSK_IOMUX_PAD_A, PTT_PIN,
                                  CSK_IOMUX_FUNC_ALTER3);
    }
}

bool pclink_pttDown(void)
{
    return pttDown;
}

bool pclink_pttPadIsGpio(void)
{
    return padIsGpio;
}

static void cmdMain(void *a, void *b, void *c)
{
    (void)a;
    (void)b;
    (void)c;
    for (;;) {
        pclink_cmdPoll();
        k_msleep(CMD_POLL_MS);
    }
}

void pclink_padInit(void)
{
    uint32_t cfg = 0;
    if (IOMuxManager_GetConfig(CSK_IOMUX_PAD_A, PTT_PIN, &cfg) != 0)
        return;
    gpioFunction = cfg;
    /* Starts as the PTT: the UART only once the line has been high */
    releasedTicks = 0;
    pclink_txInit();
    k_thread_create(&cmdThread, cmdStack, K_THREAD_STACK_SIZEOF(cmdStack),
                    cmdMain, NULL, NULL, NULL, CMD_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&cmdThread, "pccmd");
    k_timer_init(&padTimer, padTick, NULL);
    k_timer_start(&padTimer, K_MSEC(TICK_MS), K_MSEC(TICK_MS));
}

/* IMA ADPCM, as the link's audio from the radio (pclink_c62.c) */
static const int16_t adpcmSteps[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,
    19,    21,    23,    25,    28,    31,    34,    37,    41,    45,
    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,
    337,   371,   408,   449,   494,   544,   598,   658,   724,   796,
    876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,
    5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};
static const int8_t adpcmIndex[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

static int base64Value(char c)
{
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    if (c == '+')
        return 62;
    if (c == '/')
        return 63;
    return -1;
}

/**
 * Decode RFC 4648 base64 (standard padding or unpadded).
 * Rejects invalid characters, impossible length (mod 4 == 1), non-zero
 * trailing padding bits, malformed padding, trailing characters after "=",
 * or decoded length above cap.
 * @return the bytes written, or -1 on error.
 */
static int base64Decode(const char *text, uint8_t *out, size_t cap)
{
    size_t n = 0;
    size_t chars = 0;
    uint32_t acc = 0;
    int bits = 0;
    const char *p = text;

    for (; *p != '\0' && *p != '='; p++) {
        int v = base64Value(*p);
        if (v < 0)
            return -1;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        chars++;
        if (bits >= 8) {
            bits -= 8;
            if (n == cap)
                return -1;
            out[n++] = (uint8_t)(acc >> bits);
        }
    }

    /* Impossible base64 length (6 leftover bits cannot form a byte) */
    if (bits == 6)
        return -1;
    /* Unused trailing padding bits must be zero */
    if (bits > 0 && (acc & ((1u << bits) - 1u)) != 0)
        return -1;
    /* Padding, if present, must match the quantum and reach end-of-string */
    if (*p == '=') {
        size_t need = (chars % 4 == 2) ? 2u : (chars % 4 == 3) ? 1u : 0u;
        if (need == 0)
            return -1;
        for (size_t i = 0; i < need; i++) {
            if (*p++ != '=')
                return -1;
        }
    }
    if (*p != '\0')
        return -1;

    return (int)n;
}

/**
 * "@a <base64>": 20 ms of the computer's microphone to transmit: i16
 * predictor and u8 step index, then the samples as 4-bit IMA ADPCM, two to a
 * byte, the first in the low nibble.
 */
static void txAudio(const char *text)
{
    uint8_t data[96];
    int n = base64Decode(text, data, sizeof(data));
    if (n < 4)
        return;

    int32_t pred = (int16_t)(data[0] | (data[1] << 8));
    int index = data[2] > 88 ? 88 : data[2];
    int16_t samples[2 * sizeof(data)];
    size_t count = 0;
    for (int i = 3; i < n; i++) {
        for (int half = 0; half < 2; half++) {
            int code = (data[i] >> (4 * half)) & 15;
            int step = adpcmSteps[index];
            int delta = step >> 3;
            if (code & 4)
                delta += step;
            if (code & 2)
                delta += step >> 1;
            if (code & 1)
                delta += step >> 2;
            pred += (code & 8) ? -delta : delta;
            if (pred > 32767)
                pred = 32767;
            if (pred < -32768)
                pred = -32768;
            index += adpcmIndex[code & 7];
            if (index < 0)
                index = 0;
            if (index > 88)
                index = 88;
            samples[count++] = (int16_t)pred;
        }
    }
    pclink_txAudio(samples, count);
}

#ifdef CONFIG_APRS
static const char *volatile aprsTxResult = "";
static volatile uint32_t aprsTxLines;

static void aprsTxRecord(const char *result)
{
    /* Publish result before bumping lines so pclink_aprsTxResult() never
     * pairs a new count with the previous result string. */
    __atomic_store_n(&aprsTxResult, result, __ATOMIC_RELEASE);
    __atomic_store_n(&aprsTxLines, aprsTxLines + 1, __ATOMIC_RELEASE);
}

/**
 * "@x <base64>": an AX.25 frame without its FCS, queued for the APRS mode
 * to transmit. The result goes in the info (pclink_aprsTxResult()).
 */
static bool aprsTx(const char *text)
{
    uint8_t data[AX25_MAX_FRAME];
    int n = base64Decode(text, data, sizeof(data));
    const char *res;

    if (!aprs_requested())
        res = "off";
    else if (n < 15)
        res = "bad";
    else if (!aprs_txAllowed(aprs_frequency()))
        res = "band";
    else if (!aprs_txQueue(data, (size_t)n))
        res = aprs_requested() ? "full" : "off";
    else
        res = "ok";

    aprsTxRecord(res);
    return strcmp(res, "ok") == 0;
}

const char *pclink_aprsTxResult(uint32_t *lines)
{
    *lines = __atomic_load_n(&aprsTxLines, __ATOMIC_ACQUIRE);
    return __atomic_load_n(&aprsTxResult, __ATOMIC_ACQUIRE);
}
#endif

static void execute(char *cmd)
{
    /* The status's mode letters, by OPMODE_ value (space at 6 = APRS) */
    static const char modes[] = "?FDMTN PYS";

    if ((cmd[0] == 'm') && (cmd[1] == ' ') && (cmd[2] != '\0')
        && (cmd[2] != ' ') && (cmd[3] == '\0')) {
        const char *at = strchr(modes + 1, cmd[2]);
        if (at != NULL && ui_requestMode((uint8_t)(at - modes)))
            commands++;
    } else if ((cmd[0] == 's') && (cmd[1] == ' ')) {
        /* The value is the rest of the line: the meta text has spaces */
        char *key = cmd + 2;
        char *value = strchr(key, ' ');
        if (value != NULL) {
            *value++ = '\0';
            bool taken = pclink_settingsSet(key, value);
            pclink_settingsResult(0, taken);
            if (taken)
                commands++;
        }
        /* Taken or not, the page sees the value the radio has */
        pclink_settingsRequest();
    } else if ((cmd[0] == 'S') && (cmd[1] == ' ')) {
        /* As "@s", with a number the settings packet gives back */
        char *key;
        errno = 0;
        unsigned long token = strtoul(cmd + 2, &key, 10);
        char *value = NULL;
        if (cmd[2] >= '0' && cmd[2] <= '9' && errno == 0 && token != 0
            && token <= UINT32_MAX && *key == ' ')
            value = strchr(++key, ' ');
        if (value != NULL) {
            *value++ = '\0';
            bool taken = pclink_settingsSet(key, value);
            pclink_settingsResult((uint32_t)token, taken);
            if (taken)
                commands++;
        }
        pclink_settingsRequest();
    } else if ((cmd[0] == 'k') && (cmd[1] == ' ')) {
        char *spec = cmd + 2;
        char *opt = strchr(spec, ' ');
        bool longPress = false;
        if (opt != NULL) {
            *opt++ = '\0';
            longPress = (opt[0] == 'l');
        }
        if (pressKeys(spec, longPress))
            commands++;
    } else if ((cmd[0] == 'a') && (cmd[1] == ' ')) {
        txAudio(cmd + 2);
    } else if ((cmd[0] == 'p') && (cmd[1] == ' ')
               && ((cmd[2] == '0') || (cmd[2] == '1')) && (cmd[3] == '\0')) {
        pclink_txKey(cmd[2] == '1');
        commands++;
    } else if ((cmd[0] == 'v') && (cmd[1] == '\0')) {
        pclink_screenRefresh();
        commands++;
    } else if ((cmd[0] == 'g') && (cmd[1] == '\0')) {
        pclink_settingsRequest();
        commands++;
#ifdef CONFIG_APRS
    } else if ((cmd[0] == 'A') && (cmd[1] == ' ')
               && ((cmd[2] == '0') || (cmd[2] == '1')) && (cmd[3] == '\0')) {
        ui_requestAprs(cmd[2] == '1');
        commands++;
    } else if ((cmd[0] == 'x') && (cmd[1] == ' ')) {
        if (aprsTx(cmd + 2))
            commands++;
#endif
    }
}

void pclink_cmdPoll(void)
{
    keyQueuePump();
    if (__atomic_exchange_n(&rxOverflow, false, __ATOMIC_ACQ_REL)) {
        uint32_t head = __atomic_load_n(&rxHead, __ATOMIC_ACQUIRE);
        __atomic_store_n(&rxTail, head, __ATOMIC_RELEASE);
        lineLen = 0;
        lineBad = true;
        lineOverflow = false;
    }

    for (;;) {
        uint32_t head = __atomic_load_n(&rxHead, __ATOMIC_ACQUIRE);
        uint32_t tail = rxTail;
        if (tail == head)
            break;
        uint8_t ch = rx[tail % RX_RING];
        __atomic_store_n(&rxTail, tail + 1, __ATOMIC_RELEASE);
        if (ch == 0) {
            lineBad = true;
        } else if (ch == '\n' || ch == '\r') {
            line[lineLen] = '\0';
            /* "@" starts a command: noise on the line is not one */
            if (!lineBad && !lineOverflow && lineLen > 1 && line[0] == '@'
                && state.devStatus == RUNNING) {
                execute(line + 1);
#ifdef CONFIG_APRS
            } else if (!lineBad && lineOverflow && lineLen >= 3
                       && line[0] == '@' && line[1] == 'x' && line[2] == ' '
                       && state.devStatus == RUNNING) {
                /* Oversized @x line: report "bad" rather than silently dropping */
                aprsTxRecord(aprs_requested() ? "bad" : "off");
#endif
            }
            lineLen = 0;
            lineBad = false;
            lineOverflow = false;
        } else if (lineLen < CMD_LINE_MAX - 1) {
            line[lineLen++] = (char)ch;
        } else {
            lineOverflow = true;
        }
    }
}

uint32_t pclink_commandCount(void)
{
    return commands;
}
