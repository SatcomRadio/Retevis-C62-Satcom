/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * APRS modem and parser self-check. Plain main, returns non-zero on failure.
 * With a file argument: decode raw s16 mono 24 kHz audio and print frames.
 */

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>
#include "core/aprs.h"
#include "protocols/APRS/Aprs.h"

typedef std::vector<uint8_t> Bytes;
typedef std::vector<float> Audio;

static int failures = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) {                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
            failures++;                                             \
        }                                                           \
    } while (0)

static void addAddr(Bytes &f, const char *call, bool last)
{
    const char *dash = strchr(call, '-');
    size_t n = dash ? (size_t)(dash - call) : strlen(call);
    for (size_t i = 0; i < 6; i++)
        f.push_back((uint8_t)((i < n ? call[i] : ' ') << 1));
    int ssid = dash ? atoi(dash + 1) : 0;
    f.push_back((uint8_t)(0x60 | (ssid << 1) | (last ? 1 : 0)));
}

static Bytes makeFrame(const char *src, const char *dst,
                       std::vector<const char *> digis, const Bytes &info)
{
    Bytes f;
    addAddr(f, dst, false);
    addAddr(f, src, digis.empty());
    for (size_t i = 0; i < digis.size(); i++)
        addAddr(f, digis[i], i + 1 == digis.size());
    f.push_back(0x03);
    f.push_back(0xF0);
    f.insert(f.end(), info.begin(), info.end());
    return f;
}

static Bytes str(const char *s)
{
    return Bytes(s, s + strlen(s));
}

static Audio modulate(const Bytes &f, int amp)
{
    afsk_mod_t m;
    Audio a;
    int16_t buf[37];
    size_t n;
    afsk_modInit(&m, f.data(), f.size(), 30, 2, (int16_t)amp);
    while ((n = afsk_modRead(&m, buf, 37)) > 0)
        a.insert(a.end(), buf, buf + n);
    return a;
}

/* Two cascaded first order stages giving space/mark gain = db. */
static void twist(Audio &a, float db)
{
    const float w1 = 2 * M_PI * 1200 / AFSK_SAMPLE_RATE;
    const float w2 = 2 * M_PI * 2200 / AFSK_SAMPLE_RATE;
    float lo = 0, hi = 0.999f, p = 0;
    for (int it = 0; it < 40; it++) {
        p = (lo + hi) / 2;
        float g1, g2;
        if (db < 0) { /* one-pole low-pass (de-emphasis) */
            g1 = 1 / (1 - 2 * p * cosf(w1) + p * p);
            g2 = 1 / (1 - 2 * p * cosf(w2) + p * p);
        } else { /* first difference (pre-emphasis) */
            g1 = 1 - 2 * p * cosf(w1) + p * p;
            g2 = 1 - 2 * p * cosf(w2) + p * p;
        }
        float stage = 10 * log10f(g2 / g1);
        if (fabsf(stage) < fabsf(db) / 2)
            lo = p;
        else
            hi = p;
    }
    double e0 = 0, e1 = 0;
    for (float v : a)
        e0 += v * v;
    for (int s = 0; s < 2; s++) {
        float y = 0, xp = 0;
        for (float &v : a) {
            float x = v;
            if (db < 0)
                y = (1 - p) * x + p * y;
            else
                y = x - p * xp;
            xp = x;
            v = y;
        }
    }
    for (float v : a)
        e1 += v * v;
    float k = sqrtf((float)(e0 / e1));
    for (float &v : a)
        v *= k;
}

struct Opts {
    int   amp = 12000;
    float twistDb = 0;
    float snrDb = 99;
    float rate = 1;
    float dc = 0;
    float gapNoise = 0; /* noise between packets, relative to signal RMS */
    int   reps = 3;
};

static std::mt19937 rng(1234);
static double demodSeconds = 0, audioSeconds = 0;

static void collect(const uint8_t *f, size_t len, void *ctx)
{
    ((std::vector<Bytes> *)ctx)->push_back(Bytes(f, f + len));
}

static std::vector<Bytes> demod(const std::vector<int16_t> &pcm)
{
    static afsk_demod_t d;
    std::vector<Bytes> out;
    afsk_demodInit(&d);
    auto t0 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < pcm.size(); i += 480)
        afsk_demodProcess(&d, &pcm[i], std::min<size_t>(480, pcm.size() - i),
                          collect, &out);
    demodSeconds += std::chrono::duration<double>(
                        std::chrono::steady_clock::now() - t0)
                        .count();
    audioSeconds += (double)pcm.size() / AFSK_SAMPLE_RATE;
    return out;
}

/* Returns frames decoded; extra counts unexpected or duplicate frames. */
static int run(const std::vector<Bytes> &frames, const Opts &o, int &total,
               int &extra)
{
    std::normal_distribution<float> g(0, 1);
    float sig = o.amp / sqrtf(2);
    Audio a;
    std::vector<Bytes> sent;
    for (int r = 0; r < o.reps; r++) {
        for (const Bytes &f : frames) {
            for (int i = 0; i < AFSK_SAMPLE_RATE / 4; i++)
                a.push_back(o.gapNoise * sig * g(rng));
            Audio m = modulate(f, o.amp);
            a.insert(a.end(), m.begin(), m.end());
            sent.push_back(f);
        }
    }
    for (int i = 0; i < AFSK_SAMPLE_RATE / 2; i++)
        a.push_back(o.gapNoise * sig * g(rng));

    if (o.twistDb != 0)
        twist(a, o.twistDb);

    std::vector<int16_t> pcm;
    float sn = sig / powf(10, o.snrDb / 20);
    for (double t = 0; t + 1 < a.size(); t += o.rate) {
        size_t i = (size_t)t;
        float v = a[i] + (float)(t - i) * (a[i + 1] - a[i]);
        v += sn * g(rng) + o.dc;
        v = std::max(-32768.0f, std::min(32767.0f, v));
        pcm.push_back((int16_t)lrintf(v));
    }

    std::vector<Bytes> got = demod(pcm);
    int ok = 0;
    for (const Bytes &f : got) {
        bool found = false;
        for (Bytes &s : sent) {
            if (s == f) {
                s.clear();
                found = true;
                break;
            }
        }
        if (found)
            ok++;
        else
            extra++;
    }
    total += (int)sent.size();
    return ok;
}

static void parseTests()
{
    CHECK(ax25_fcs((const uint8_t *)"123456789", 9) == 0x906E);

    Bytes f = makeFrame("VK5URD-1", "APZ001", { "WIDE1-1", "WIDE2-12" },
                        str(">C62 APRS test"));
    f[7 * 3 - 1] |= 0x80; /* H bit on WIDE1-1 */
    ax25_frame_t fr;
    char tnc2[200];
    CHECK(ax25_decode(f.data(), f.size(), &fr));
    ax25_toTnc2(&fr, tnc2, sizeof(tnc2));
    CHECK(strcmp(tnc2, "VK5URD-1>APZ001,WIDE1-1*,WIDE2-12:>C62 APRS test")
          == 0);
    CHECK(ax25_toTnc2(&fr, tnc2, 10) == 9 && strlen(tnc2) == 9);
    Bytes bad = f;
    bad[7 * 4] = 0x00; /* I frame */
    CHECK(!ax25_decode(bad.data(), bad.size(), &fr));

    aprs_info_t in;
    auto parse = [&](const char *s) { aprs_parse((const uint8_t *)s,
                                                 strlen(s), &in); };
    auto near = [](int32_t a, int32_t b) { return abs(a - b) <= 10; };

    parse("!4903.50N/07201.75W-Test 001234");
    CHECK(in.type == APRS_POSITION && in.hasPos);
    CHECK(near(in.lat, 49058333) && near(in.lon, -72029167));
    CHECK(in.symTable == '/' && in.symCode == '-');
    CHECK(strcmp(in.text, "Test 001234") == 0);

    parse("@092345z4903.50S/07201.75E>Test");
    CHECK(in.type == APRS_POSITION && near(in.lat, -49058333)
          && near(in.lon, 72029167) && strcmp(in.text, "Test") == 0);

    parse("=/5L!!<*e7>7P[Comment"); /* APRS101 example */
    CHECK(in.type == APRS_POSITION && in.hasPos);
    CHECK(near(in.lat, 49500000) && near(in.lon, -72750000));
    CHECK(in.symTable == '/' && in.symCode == '>');
    CHECK(strcmp(in.text, "Comment") == 0);

    /* Compressed base-91 invalid character '|' (ASCII 124 > '{' 123) */
    parse("=/5L||<*e7>7P[Bad");
    CHECK(in.type == APRS_OTHER && !in.hasPos);

    parse(":VK5URD   :Hello{001");
    CHECK(in.type == APRS_MESSAGE && strcmp(in.name, "VK5URD") == 0
          && strcmp(in.text, "Hello") == 0 && strcmp(in.msgId, "001") == 0
          && !in.isAck && !in.isRej);

    parse(":VK5URD   :Reply ack{42}1a");
    CHECK(in.type == APRS_MESSAGE && strcmp(in.text, "Reply ack") == 0
          && strcmp(in.msgId, "42") == 0 && !in.isAck && !in.isRej);

    parse(":VK5URD   :ack001");
    CHECK(in.type == APRS_MESSAGE && in.isAck && !in.isRej
          && strcmp(in.msgId, "001") == 0);

    parse(":VK5URD   :rej99");
    CHECK(in.type == APRS_MESSAGE && !in.isAck && in.isRej
          && strcmp(in.msgId, "99") == 0);

    /* Third-party '}' packet unwrap (single level) */
    Bytes tp = makeFrame("VK5IG-10", "APRS", { "WIDE1-1" },
                         str("}VK5ABC-9>APZ062,TCPIP*,qAC,T2SYD:!4903.50N/07201.75W-Hi"));
    CHECK(ax25_decode(tp.data(), tp.size(), &fr));
    char innerSrc[10] = { 0 };
    aprs_parseFrameEx(&fr, &in, innerSrc);
    CHECK(in.viaIgate && strcmp(innerSrc, "VK5ABC-9") == 0
          && in.type == APRS_POSITION && in.hasPos
          && strcmp(in.text, "Hi") == 0);

    parse(";LEADER   *092345z4903.50N/07201.75W>088/036");
    CHECK(in.type == APRS_OBJECT && strcmp(in.name, "LEADER") == 0
          && in.hasPos && near(in.lat, 49058333)
          && strcmp(in.text, "088/036") == 0);

    parse(")AID #2!4903.50N/07201.75WA");
    CHECK(in.type == APRS_ITEM && strcmp(in.name, "AID #2") == 0
          && in.hasPos && in.symCode == 'A');

    parse(">Net Control Center");
    CHECK(in.type == APRS_STATUS && strcmp(in.text, "Net Control Center")
                                        == 0);

    parse("T#005,199,000,255");
    CHECK(in.type == APRS_OTHER && strcmp(in.text, "T#005,199,000,255") == 0);

    /*
     * Mic-E, APRS101 ch. 10: dst S32U6T = 33 25.64 N, no offset, West.
     * Longitude 72 07.74: 'd' = 72+28, '#' = 7+28, 'f' = 74+28.
     */
    Bytes m = makeFrame("VK5URD", "S32U6T", {}, str("`d#f\"((>/Hi"));
    CHECK(ax25_decode(m.data(), m.size(), &fr));
    aprs_parseFrame(&fr, &in);
    CHECK(in.type == APRS_MICE && in.hasPos);
    CHECK(near(in.lat, 33427333) && near(in.lon, -72129000));
    CHECK(in.symCode == '>' && in.symTable == '/');
    CHECK(strcmp(in.text, "Hi") == 0);
    CHECK(!in.emergency && strcmp(in.micEStatus, "Returning") == 0);
    CHECK(in.hasSpeedCourse && in.speedKmh == 113 && in.courseDeg == 212);

    /* Mic-E Emergency (A/B/C = 000) */
    Bytes me = makeFrame("VK5URD", "332U6T", {}, str("`d#f\"((>/SOS"));
    CHECK(ax25_decode(me.data(), me.size(), &fr));
    aprs_parseFrame(&fr, &in);
    CHECK(in.type == APRS_MICE && in.hasPos && in.emergency
          && strcmp(in.micEStatus, "Emergency") == 0);

    /* Mic-E with out-of-range longitude minutes (0xFF - 28 - 60 = 167 > 59) */
    Bytes badMice = makeFrame("VK5URD", "S32U6T", {},
                              Bytes{ '`', 'd', 0xFF, 'f', '"', '(', '(', '>', '/' });
    CHECK(ax25_decode(badMice.data(), badMice.size(), &fr));
    aprs_parseFrame(&fr, &in);
    CHECK(in.type == APRS_MICE && !in.hasPos);

    /* ax25_encodeUi: status frame with digipeater, lowercase callsigns */
    uint8_t enc[AX25_MAX_FRAME];
    size_t encLen = ax25_encodeUi("apu062", 0, "vk5urd", 7, "wide1", 1,
                                  ">Ultra 62 handheld", enc, sizeof(enc));
    CHECK(encLen == 21U + 2U + strlen(">Ultra 62 handheld"));
    CHECK((enc[6] & 0x81U) == 0x80U);  /* dst: cmd=1, last=0 */
    CHECK((enc[13] & 0x81U) == 0x00U); /* src: cmd=0, last=0 */
    CHECK((enc[20] & 0x81U) == 0x01U); /* digi: cmd=0, last=1 */
    CHECK(enc[21] == 0x03U && enc[22] == 0xF0U);
    CHECK(ax25_decode(enc, encLen, &fr));
    ax25_toTnc2(&fr, tnc2, sizeof(tnc2));
    CHECK(strcmp(tnc2, "VK5URD-7>APU062,WIDE1-1:>Ultra 62 handheld") == 0);
    aprs_parse(fr.info, fr.infoLen, &in);
    CHECK(in.type == APRS_STATUS && !in.hasPos
          && strcmp(in.text, "Ultra 62 handheld") == 0);

    /* ax25_encodeUi: position frame without digipeater (NULL and "") */
    const char *posInfo = "!4903.50N/07201.75W[Portable / SOTA";
    encLen = ax25_encodeUi("APU062", 0, "VK5URD", 0, nullptr, 0, posInfo, enc,
                           sizeof(enc));
    CHECK(encLen == 14U + 2U + strlen(posInfo));
    CHECK((enc[6] & 0x81U) == 0x80U);  /* dst: cmd=1, last=0 */
    CHECK((enc[13] & 0x81U) == 0x01U); /* src: last=1 */
    CHECK(ax25_decode(enc, encLen, &fr));
    CHECK(fr.nDigi == 0 && strcmp(fr.dst, "APU062") == 0
          && strcmp(fr.src, "VK5URD") == 0);
    aprs_parse(fr.info, fr.infoLen, &in);
    CHECK(in.type == APRS_POSITION && in.hasPos);
    CHECK(near(in.lat, 49058333) && near(in.lon, -72029167));
    CHECK(in.symTable == '/' && in.symCode == '['
          && strcmp(in.text, "Portable / SOTA") == 0);

    size_t encLen2 = ax25_encodeUi("APU062", 0, "VK5URD", 0, "", 1, posInfo,
                                   enc, sizeof(enc));
    CHECK(encLen2 == encLen);

    /* ax25_encodeUi: invalid arguments & capacity checks */
    CHECK(ax25_encodeUi(nullptr, 0, "VK5URD", 0, nullptr, 0, ">Hi", enc,
                        sizeof(enc))
          == 0U);
    CHECK(ax25_encodeUi("", 0, "VK5URD", 0, nullptr, 0, ">Hi", enc,
                        sizeof(enc))
          == 0U);
    CHECK(ax25_encodeUi("APU062", 0, nullptr, 0, nullptr, 0, ">Hi", enc,
                        sizeof(enc))
          == 0U);
    CHECK(ax25_encodeUi("APU062", 0, "", 0, nullptr, 0, ">Hi", enc,
                        sizeof(enc))
          == 0U);
    CHECK(ax25_encodeUi("APU062", 0, "VK5URD", 0, nullptr, 0, ">Hi", nullptr,
                        sizeof(enc))
          == 0U);
    CHECK(ax25_encodeUi("APU062", 0, "VK5URD", 0, nullptr, 0, ">Hi", enc, 18U)
          == 0U); /* Needs 14 + 2 + 3 = 19 bytes */
    std::string hugeInfo(AX25_MAX_FRAME, 'A');
    CHECK(ax25_encodeUi("APU062", 0, "VK5URD", 0, nullptr, 0,
                        hugeInfo.c_str(), enc, sizeof(enc))
          == 0U);
}

static void coreTests()
{
    /* 1. Band-edge TX allow checks (2 m: 144-148 MHz, 70 cm: 420-450 MHz) */
    CHECK(aprs_txAllowed(144000000U));
    CHECK(aprs_txAllowed(145175000U));
    CHECK(aprs_txAllowed(148000000U));
    CHECK(aprs_txAllowed(420000000U));
    CHECK(aprs_txAllowed(432500000U));
    CHECK(aprs_txAllowed(450000000U));

    CHECK(!aprs_txAllowed(0U));
    CHECK(!aprs_txAllowed(143999000U));
    CHECK(!aprs_txAllowed(143999999U));
    CHECK(!aprs_txAllowed(148000001U));
    CHECK(!aprs_txAllowed(148001000U));
    CHECK(!aprs_txAllowed(419999000U));
    CHECK(!aprs_txAllowed(419999999U));
    CHECK(!aprs_txAllowed(450000001U));
    CHECK(!aprs_txAllowed(450001000U));

    /* 2. Frequency cache default and override */
    CHECK(aprs_frequency() == APRS_DEFAULT_FREQ);
    aprs_setFrequency(432500000U);
    CHECK(aprs_frequency() == 432500000U);
    aprs_setFrequency(145175000U);
    CHECK(aprs_frequency() == 145175000U);

    /* 3. Heard list insertion, dedup, non-UI handling, and LRU eviction */
    aprs_start();
    CHECK(aprs_requested());
    CHECK(aprs_rxTotal() == 0U);
    uint32_t gen0 = aprs_generation();

    Bytes fA = makeFrame("VK5AAA", "APZ001", {}, str(">Alpha"));
    Bytes fB = makeFrame("VK5BBB", "APZ001", {}, str(">Bravo"));
    aprs_rxFrame(fA.data(), fA.size());
    aprs_rxFrame(fB.data(), fB.size());

    CHECK(aprs_rxTotal() == 2U);
    CHECK(aprs_generation() == gen0 + 2U);
    CHECK(aprs_heardCount() == 2U);

    aprs_station_t st;
    CHECK(aprs_heardGet(0, &st) && strcmp(st.call, "VK5BBB") == 0
          && st.count == 1U);
    CHECK(aprs_heardGet(1, &st) && strcmp(st.call, "VK5AAA") == 0
          && st.count == 1U);
    CHECK(!aprs_heardGet(2, &st));

    /* Dedup: repeat call moves back to index 0 and increments count */
    aprs_rxFrame(fA.data(), fA.size());
    CHECK(aprs_heardCount() == 2U);
    CHECK(aprs_heardGet(0, &st) && strcmp(st.call, "VK5AAA") == 0
          && st.count == 2U);
    CHECK(aprs_heardGet(1, &st) && strcmp(st.call, "VK5BBB") == 0
          && st.count == 1U);

    /* Non-UI frame enters raw buffer and rxTotal, but NOT the heard list */
    Bytes nonUi = fA;
    nonUi[14] = 0x00; /* I-frame instead of 0x03 UI */
    aprs_rxFrame(nonUi.data(), nonUi.size());
    CHECK(aprs_rxTotal() == 4U);
    CHECK(aprs_heardCount() == 2U);

    /* LRU eviction: add APRS_HEARD_MAX new distinct stations */
    for (int i = 0; i < APRS_HEARD_MAX; i++) {
        char call[8];
        snprintf(call, sizeof(call), "ST%02d", i);
        Bytes fi = makeFrame(call, "APZ001", {}, str(">LRU"));
        aprs_rxFrame(fi.data(), fi.size());
    }
    CHECK(aprs_heardCount() == APRS_HEARD_MAX);
    CHECK(aprs_heardGet(0, &st) && strcmp(st.call, "ST23") == 0
          && st.count == 1U);
    CHECK(aprs_heardGet(APRS_HEARD_MAX - 1, &st)
          && strcmp(st.call, "ST00") == 0);
    CHECK(!aprs_heardGet(APRS_HEARD_MAX, &st));

    /* 4. Raw frame ring buffer (aprs_rawNext): overflow skip & sequential */
    uint8_t buf[AX25_MAX_FRAME];
    uint32_t seq = 0U;
    size_t drained = 0U;
    while (aprs_rawNext(&seq, buf, sizeof(buf)) > 0U)
        drained++;
    CHECK(drained == APRS_RAW_MAX);
    CHECK(aprs_rawNext(&seq, buf, sizeof(buf)) == 0U);

    /* Push 3 distinct frames and read them sequentially */
    Bytes r1 = makeFrame("VK5R1", "APZ001", {}, str(">Raw1"));
    Bytes r2 = makeFrame("VK5R2", "APZ001", {}, str(">Raw2"));
    Bytes r3 = makeFrame("VK5R3", "APZ001", {}, str(">Raw3"));
    aprs_rxFrame(r1.data(), r1.size());
    aprs_rxFrame(r2.data(), r2.size());
    aprs_rxFrame(r3.data(), r3.size());

    size_t n = aprs_rawNext(&seq, buf, sizeof(buf));
    CHECK(n == r1.size() && memcmp(buf, r1.data(), n) == 0);
    n = aprs_rawNext(&seq, buf, sizeof(buf));
    CHECK(n == r2.size() && memcmp(buf, r2.data(), n) == 0);
    n = aprs_rawNext(&seq, buf, sizeof(buf));
    CHECK(n == r3.size() && memcmp(buf, r3.data(), n) == 0);
    CHECK(aprs_rawNext(&seq, buf, sizeof(buf)) == 0U);

    /* Fall behind by more than APRS_RAW_MAX: oldest 3 dropped, newest kept */
    std::vector<Bytes> burst;
    for (int i = 0; i < APRS_RAW_MAX + 3; i++) {
        char info[16];
        snprintf(info, sizeof(info), ">Burst%02d", i);
        burst.push_back(makeFrame("VK5BST", "APZ001", {}, str(info)));
        aprs_rxFrame(burst.back().data(), burst.back().size());
    }
    for (int i = 3; i < APRS_RAW_MAX + 3; i++) {
        n = aprs_rawNext(&seq, buf, sizeof(buf));
        CHECK(n == burst[(size_t)i].size()
              && memcmp(buf, burst[(size_t)i].data(), n) == 0);
    }
    CHECK(aprs_rawNext(&seq, buf, sizeof(buf)) == 0U);

    /* Stale future sequence number resets to oldest kept frame */
    uint32_t staleSeq = 999999U;
    n = aprs_rawNext(&staleSeq, buf, sizeof(buf));
    CHECK(n == burst[3].size() && memcmp(buf, burst[3].data(), n) == 0);

    /* 5. TX queue (aprs_txQueue / aprs_txNext) */
    uint32_t sessBefore = aprs_session();
    aprs_stop();
    CHECK(!aprs_requested());
    CHECK(aprs_session() == sessBefore + 1U);
    CHECK(!aprs_txQueue(r1.data(), r1.size())); /* Rejected while stopped */

    aprs_start();
    CHECK(aprs_requested());

    /* Invalid lengths / NULL rejected */
    CHECK(!aprs_txQueue(nullptr, 20U));
    CHECK(!aprs_txQueue(r1.data(), 14U));
    Bytes tooLong(AX25_MAX_FRAME + 1U, 0x55U);
    CHECK(!aprs_txQueue(tooLong.data(), tooLong.size()));

    /* Out-of-band frequency rejected */
    aprs_setFrequency(143999000U);
    CHECK(!aprs_txQueue(r1.data(), r1.size()));
    aprs_setFrequency(148001000U);
    CHECK(!aprs_txQueue(r1.data(), r1.size()));

    /* In-band FIFO up to APRS_TXQ_MAX, then full */
    aprs_setFrequency(145175000U);
    std::vector<Bytes> txFrames;
    for (int i = 0; i < APRS_TXQ_MAX; i++) {
        char info[16];
        snprintf(info, sizeof(info), ">TX%d", i);
        txFrames.push_back(makeFrame("VK5TX", "APZ001", {}, str(info)));
        CHECK(aprs_txQueue(txFrames.back().data(), txFrames.back().size()));
    }
    CHECK(!aprs_txQueue(r1.data(), r1.size())); /* Queue full */

    for (int i = 0; i < APRS_TXQ_MAX; i++) {
        n = aprs_txNext(buf, sizeof(buf));
        CHECK(n == txFrames[(size_t)i].size()
              && memcmp(buf, txFrames[(size_t)i].data(), n) == 0);
    }
    CHECK(aprs_txNext(buf, sizeof(buf)) == 0U);

    /* aprs_stop() clears queued TX frames */
    CHECK(aprs_txQueue(r1.data(), r1.size()));
    aprs_stop();
    CHECK(aprs_txNext(buf, sizeof(buf)) == 0U);

    /* 6. On-radio beacon messages, intervals and aprs_sendBeacon() */
    CHECK(strcmp(aprs_beaconMsgName(0), "Ultra 62 handheld") == 0);
    for (uint8_t i = 0; i < APRS_BEACON_MSG_COUNT; i++)
        CHECK(aprs_beaconMsgName(i) != nullptr
              && strlen(aprs_beaconMsgName(i)) > 0);
    CHECK(strcmp(aprs_beaconMsgName(99), aprs_beaconMsgName(0)) == 0);

    CHECK(aprs_beaconIntervalMs(0) == 0U
          && strcmp(aprs_beaconIntervalName(0), "Off") == 0);
    CHECK(aprs_beaconIntervalMs(1) == 600000U
          && strcmp(aprs_beaconIntervalName(1), "10 min") == 0);
    CHECK(aprs_beaconIntervalMs(2) == 1200000U
          && strcmp(aprs_beaconIntervalName(2), "20 min") == 0);
    CHECK(aprs_beaconIntervalMs(3) == 1800000U
          && strcmp(aprs_beaconIntervalName(3), "30 min") == 0);
    CHECK(aprs_beaconIntervalMs(4) == 3600000U
          && strcmp(aprs_beaconIntervalName(4), "60 min") == 0);
    CHECK(aprs_beaconIntervalMs(99) == 0U
          && strcmp(aprs_beaconIntervalName(99), "Off") == 0);

    /* Effective SSID mapping: 0->7, 1..15->1..15, 16->0 */
    CHECK(aprs_effectiveSsid(0) == 7U);
    CHECK(aprs_effectiveSsid(9) == 9U);
    CHECK(aprs_effectiveSsid(16) == 0U);

    /* aprs_setMyCall(call, 16) sets SSID=None and bumps generation; -0 stripped in aprs_sendMessage */
    {
        aprs_start();
        aprs_setFrequency(145175000U);
        uint32_t gBefore = aprs_generation();
        aprs_setMyCall("VK5URD", 16);
        CHECK(aprs_generation() == gBefore + 1U);
        CHECK(aprs_sendMessage("VK5AAA-0", "hi") == APRS_TX_OK);
        uint8_t mbuf[AX25_MAX_FRAME];
        size_t mn = aprs_txNext(mbuf, sizeof(mbuf));
        ax25_frame_t mfr;
        CHECK(mn > 0U && ax25_decode(mbuf, mn, &mfr));
        CHECK(strcmp(mfr.src, "VK5URD") == 0);
        CHECK(mfr.infoLen >= 11 && memcmp(mfr.info, ":VK5AAA   :", 11) == 0);
        aprs_stop();
    }

    /* Stopped -> APRS_TX_OFF */
    CHECK(aprs_sendBeacon("VK5URD", 7, 0, 0, 0) == APRS_TX_OFF);

    aprs_start();
    aprs_setFrequency(145175000U);

    /* Invalid callsign / coordinates -> APRS_TX_BAD */
    CHECK(aprs_sendBeacon(nullptr, 0, 0, 0, 0) == APRS_TX_BAD);
    CHECK(aprs_sendBeacon("", 0, 0, 0, 0) == APRS_TX_BAD);
    CHECK(aprs_sendBeacon("N0CALL", 0, 0, 0, 0) == APRS_TX_BAD);
    CHECK(aprs_sendBeacon("n0call", 7, 0, 0, 0) == APRS_TX_BAD);
    CHECK(aprs_sendBeacon("N0CALL-1", 7, 0, 0, 0) == APRS_TX_BAD);
    CHECK(aprs_sendBeacon("VK5URD-16", 0, 0, 0, 0) == APRS_TX_BAD);
    CHECK(aprs_sendBeacon("VK5URD/P", 7, 0, 0, 0) == APRS_TX_BAD);
    CHECK(aprs_sendBeacon("ABCDEFG", 0, 0, 0, 0) == APRS_TX_BAD);
    CHECK(ax25_encodeUi("APZ062", 0, "W1AW-7", 7, "WIDE1", 1, ">test",
                        buf, sizeof(buf)) == 0U);
    CHECK(ax25_encodeUi("APZ062", 0, "VK5URD", 16, "WIDE1", 1, ">test",
                        buf, sizeof(buf)) == 0U);
    CHECK(aprs_sendBeacon("VK5URD", 7, 0, 900001, 0) == APRS_TX_BAD);
    CHECK(aprs_sendBeacon("VK5URD", 7, 0, 0, -1800001) == APRS_TX_BAD);

    /* Out of band -> APRS_TX_BAND */
    aprs_setFrequency(143999000U);
    CHECK(aprs_sendBeacon("VK5URD", 7, 0, 0, 0) == APRS_TX_BAND);
    aprs_setFrequency(145175000U);

    /* Status beacon (latE4 == 0 && lonE4 == 0), tocall APZ062 */
    CHECK(aprs_sendBeacon("VK5URD", 7, 0, 0, 0) == APRS_TX_OK);
    n = aprs_txNext(buf, sizeof(buf));
    CHECK(n > 0U);
    ax25_frame_t bfr;
    aprs_info_t bin;
    CHECK(ax25_decode(buf, n, &bfr));
    CHECK(strcmp(bfr.dst, "APZ062") == 0 && strcmp(bfr.src, "VK5URD-7") == 0
          && bfr.nDigi == 1 && strcmp(bfr.digi[0], "WIDE1-1") == 0);
    aprs_parseFrame(&bfr, &bin);
    CHECK(bin.type == APRS_STATUS && !bin.hasPos
          && strcmp(bin.text, "Ultra 62 handheld") == 0);

    /* Optional -SSID in callsign when aprsSsid == 0 */
    CHECK(aprs_sendBeacon("W1AW-5", 0, 0, 0, 0) == APRS_TX_OK);
    n = aprs_txNext(buf, sizeof(buf));
    CHECK(n > 0U && ax25_decode(buf, n, &bfr));
    CHECK(strcmp(bfr.src, "W1AW-5") == 0);

    /* Position beacon (S/E hemisphere: Adelaide -34.9285, +138.6007), '=' prefix */
    CHECK(aprs_sendBeacon("VK5URD", 9, 3, -349285, 1386007) == APRS_TX_OK);
    n = aprs_txNext(buf, sizeof(buf));
    CHECK(n > 0U && ax25_decode(buf, n, &bfr));
    CHECK(bfr.infoLen > 0 && bfr.info[0] == '=');
    aprs_parseFrame(&bfr, &bin);
    CHECK(bin.type == APRS_POSITION && bin.hasPos);
    CHECK(abs(bin.lat - (-34928500)) <= 200
          && abs(bin.lon - 138600700) <= 200);
    CHECK(bin.symTable == '/' && bin.symCode == '['
          && strcmp(bin.text, "Portable / SOTA") == 0);

    /* Extended beacon: symbol Car (/>), 2-hop path, dynamic QRV VFO MHz */
    CHECK(aprs_sendBeaconEx("VK5URD", 16, 1, 490583, -720292, 1, 1,
                            146520000U, nullptr) == APRS_TX_OK);
    n = aprs_txNext(buf, sizeof(buf));
    CHECK(n > 0U && ax25_decode(buf, n, &bfr));
    CHECK(strcmp(bfr.src, "VK5URD") == 0 && bfr.nDigi == 2
          && strcmp(bfr.digi[0], "WIDE1-1") == 0
          && strcmp(bfr.digi[1], "WIDE2-1") == 0);
    aprs_parseFrame(&bfr, &bin);
    CHECK(bin.type == APRS_POSITION && bin.hasPos);
    CHECK(abs(bin.lat - 49058333) <= 10 && abs(bin.lon - (-72029167)) <= 10);
    CHECK(bin.symTable == '/' && bin.symCode == '>'
          && strcmp(bin.text, "QRV 146.520 MHz") == 0);

    /* Custom comment beacon (idx 5) + fallback */
    CHECK(aprs_sendBeaconEx("VK5URD", 7, 5, 0, 0, 0, 4, 0, "SOTA VK5/SE-001")
          == APRS_TX_OK);
    n = aprs_txNext(buf, sizeof(buf));
    CHECK(n > 0U && ax25_decode(buf, n, &bfr));
    CHECK(bfr.nDigi == 0);
    aprs_parseFrame(&bfr, &bin);
    CHECK(bin.type == APRS_STATUS
          && strcmp(bin.text, "SOTA VK5/SE-001") == 0);

    /* Distance & bearing (float math) */
    uint32_t dist = 0;
    char brg[4] = { 0 };
    CHECK(!aprs_distBrg(0, 0, 10000, 10000, &dist, brg));
    CHECK(aprs_distBrg(-349285, 1386007, -339285, 1386007, &dist, brg));
    CHECK(dist >= 1100U && dist <= 1125U && strcmp(brg, "N") == 0);

    /* Digipeated own frame detection & omit from heard[] */
    aprs_setMyCall("VK5URD", 7);
    uint8_t heardBefore = aprs_heardCount();
    Bytes ownDigi = makeFrame("VK5URD-7", "APZ062", { "VK5RAA-1", "WIDE2-1" },
                              str(">Echo"));
    ownDigi[7 * 3 - 1] |= 0x80; /* H bit on VK5RAA-1 */
    aprs_rxFrame(ownDigi.data(), ownDigi.size());
    char digiOut[11] = { 0 };
    uint32_t digiSeq = 0;
    CHECK(aprs_lastDigi(digiOut, &digiSeq) && digiSeq == 1U
          && strcmp(digiOut, "VK5RAA-1") == 0);
    CHECK(aprs_heardCount() == heardBefore);

    /* Message inbox, dedup, auto-ACK, and outgoing message + ACK cancel */
    Bytes inMsg = makeFrame("VK5ABC-9", "APZ062", {},
                            str(":VK5URD-7 :Hello there{12"));
    aprs_rxFrame(inMsg.data(), inMsg.size());
    CHECK(aprs_msgCount() >= 1U && aprs_msgUnread() == 1U);
    aprs_msg_t msg;
    CHECK(aprs_msgGet(0, &msg) && !msg.outgoing && msg.unread
          && strcmp(msg.from, "VK5ABC-9") == 0
          && strcmp(msg.text, "Hello there") == 0
          && strcmp(msg.msgId, "12") == 0);
    /* Auto-ACK was queued */
    n = aprs_txNext(buf, sizeof(buf));
    CHECK(n > 0U && ax25_decode(buf, n, &bfr));
    aprs_parseFrame(&bfr, &bin);
    CHECK(bin.type == APRS_MESSAGE && bin.isAck
          && strcmp(bin.name, "VK5ABC-9") == 0
          && strcmp(bin.msgId, "12") == 0);
    /* Duplicate (from, id) does not add another inbox item */
    uint8_t mcBefore = aprs_msgCount();
    aprs_rxFrame(inMsg.data(), inMsg.size());
    CHECK(aprs_msgCount() == mcBefore);
    aprs_msgMarkRead();
    CHECK(aprs_msgUnread() == 0U);

    /* Outgoing message + incoming ACK marks it acked */
    CHECK(aprs_sendMessage("VK5ABC-9", "Roger 73") == APRS_TX_OK);
    n = aprs_txNext(buf, sizeof(buf));
    CHECK(n > 0U && ax25_decode(buf, n, &bfr));
    aprs_parseFrame(&bfr, &bin);
    CHECK(bin.type == APRS_MESSAGE && strcmp(bin.name, "VK5ABC-9") == 0
          && strcmp(bin.text, "Roger 73") == 0 && bin.msgId[0] != '\0');
    CHECK(aprs_msgGet(0, &msg) && msg.outgoing && !msg.acked);
    char ackPkt[32];
    snprintf(ackPkt, sizeof(ackPkt), ":VK5URD-7 :ack%s", bin.msgId);
    Bytes ackRx = makeFrame("VK5ABC-9", "APZ062", {}, str(ackPkt));
    aprs_rxFrame(ackRx.data(), ackRx.size());
    CHECK(aprs_msgGet(0, &msg) && msg.outgoing && msg.acked);

    /* TX drop counter */
    CHECK(aprs_txDropped() == 0U);
    aprs_txDrop();
    CHECK(aprs_txDropped() == 1U);

    /* Queue full -> APRS_TX_FULL */
    for (int i = 0; i < APRS_TXQ_MAX; i++)
        CHECK(aprs_sendBeacon("VK5URD", 7, (uint8_t)i, 0, 0) == APRS_TX_OK);
    CHECK(aprs_sendBeacon("VK5URD", 7, 0, 0, 0) == APRS_TX_FULL);

    aprs_stop();
}

static int decodeFile(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return 2;
    std::vector<int16_t> pcm;
    int16_t s;
    while (fread(&s, 2, 1, fp) == 1)
        pcm.push_back(s);
    fclose(fp);
    std::vector<Bytes> got = demod(pcm);
    for (const Bytes &f : got) {
        ax25_frame_t fr;
        char t[400];
        if (ax25_decode(f.data(), f.size(), &fr)) {
            ax25_toTnc2(&fr, t, sizeof(t));
            printf("%s\n", t);
        }
    }
    printf("%zu frame(s)\n", got.size());
    return got.empty() ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc > 1)
        return decodeFile(argv[1]);

    parseTests();
    coreTests();

    Bytes stuff = str("!stuffing ");
    for (int i = 0; i < 40; i++)
        stuff.push_back((i & 1) ? 0xFF : 0x7E);
    Bytes big(256, 0xFF);
    std::vector<Bytes> frames = {
        makeFrame("VK5URD-1", "APZ001", { "WIDE1-1" }, str(">C62 APRS test")),
        makeFrame("VK5URD", "APZ001", {},
                  str("!3455.00S/13836.00E-Adelaide")),
        makeFrame("N0CALL-9", "S32U6T", { "WIDE1-1", "WIDE2-1" },
                  str("`d#f\"((>/Mic-E")),
        makeFrame("AB1CD", "APRS", {}, stuff),
        makeFrame("AB1CD-15", "APRS",
                  { "D1", "D2", "D3", "D4", "D5", "D6", "D7", "D8" }, big),
        makeFrame("X", "Y", {}, Bytes()),
    };

    struct {
        const char *name;
        Opts        o;
        bool        must; /* 100% required */
    } cases[12];
    int nc = 0;
    cases[nc++] = { "clean", Opts(), true };
    cases[nc] = { "low level amp 300", Opts(), true };
    cases[nc++].o.amp = 300;
    cases[nc] = { "twist -8 dB", Opts(), true };
    cases[nc++].o.twistDb = -8;
    cases[nc] = { "twist +6 dB", Opts(), true };
    cases[nc++].o.twistDb = 6;
    cases[nc] = { "noise SNR 15 dB", Opts(), true };
    cases[nc++].o.snrDb = 15;
    cases[nc] = { "rate +1%", Opts(), true };
    cases[nc++].o.rate = 1.01f;
    cases[nc] = { "rate -1%", Opts(), true };
    cases[nc++].o.rate = 0.99f;
    cases[nc] = { "DC +5000, noise in gaps", Opts(), true };
    cases[nc].o.dc = 5000;
    cases[nc++].o.gapNoise = 1;
    cases[nc] = { "all: -6 dB twist, SNR 15, -1%, DC", Opts(), true };
    cases[nc].o.twistDb = -6;
    cases[nc].o.snrDb = 15;
    cases[nc].o.rate = 0.99f;
    cases[nc].o.dc = -3000;
    cases[nc++].o.gapNoise = 1;

    for (int i = 0; i < nc; i++) {
        int total = 0, extra = 0;
        int ok = run(frames, cases[i].o, total, extra);
        printf("%-36s %3d/%3d  extra %d\n", cases[i].name, ok, total, extra);
        if (cases[i].must)
            CHECK(ok == total && extra == 0);
    }

    /* Harder SNR, reported only */
    std::vector<Bytes> rnd;
    std::uniform_int_distribution<int> ch(' ', '~');
    for (int i = 0; i < 20; i++) {
        Bytes info;
        for (int k = 0; k < 60; k++)
            info.push_back((uint8_t)ch(rng));
        rnd.push_back(makeFrame("VK5URD-7", "APZ001", { "WIDE1-1" }, info));
    }
    for (float tw : { 0.0f, -6.0f }) {
        for (float snr : { 12.0f, 9.0f, 6.0f, 4.0f, 2.0f }) {
            Opts o;
            o.snrDb = snr;
            o.twistDb = tw;
            o.reps = 2;
            int total = 0, extra = 0;
            int ok = run(rnd, o, total, extra);
            printf("twist %4.0f dB SNR %4.1f dB        %3d/%3d  extra %d\n",
                   tw, snr, ok, total, extra);
        }
    }

    printf("demod real-time factor (native): %.0fx\n",
           audioSeconds / demodSeconds);
    printf("%s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
