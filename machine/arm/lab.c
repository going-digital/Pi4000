// SPDX-License-Identifier: MIT
// Development service. One controller, authenticated stop-and-wait UDP.
// Only the network thread handles messages. Video and sound publish
// completed snapshots with release/acquire ordering.
#include "lab.h"
#include "bm_crypto.h"
#include <string.h>
typedef uint8_t byte;
typedef uint32_t u32;
enum {
    HELLO = 1,
    STATUS,
    PICTURE,
    SOUND,
    FETCH,
    INPUT,
    REPORT,
#ifdef CM5_MANAGED_LAB
    CONTROL,
#ifdef CM5_JOBS
    JOB = 10,
#if defined(CM5_NVME) && defined(CM5_IO_FAN)
    PLATFORM = 11,
    LAST_OP = PLATFORM,
#else
#ifdef CM5_CPU_TRIAL
    CPU_MODE = 12,
    LAST_OP = CPU_MODE,
#else
    LAST_OP = JOB,
#endif
#endif
#elif defined(CM5_DEPLOY)
    UPLOAD,
    LAST_OP = UPLOAD,
#else
    LAST_OP = CONTROL,
#endif
#else
    LAST_OP = REPORT,
#endif
    HEADER = 26,
    TAG = 32,
    CHUNK = 1024
};
enum { IDLE, REQUESTED, READY };
#define load(p) __atomic_load_n(&(p), __ATOMIC_ACQUIRE)
#define store(p, v) __atomic_store_n(&(p), v, __ATOMIC_RELEASE)
static u32 get(const byte *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static void put(byte *p, u32 v) {
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}
static int equal(const byte *a, const byte *b) {
    volatile unsigned diff = 0;
    for (int i = 0; i < TAG; i++)
        diff |= a[i] ^ b[i];
    return !diff;
}
static byte secret[32], previous[TAG], cached[LAB_MAX];
static unsigned cached_n;
static uint64_t boot;
static const char *model;
static u32 serial, frames, audio_total, jit, temp, throttled;
/* A controller read racing an off/on transition must see the drive
 * and edge count from the same measurement window. */
static uint64_t tach;
void lab_tach(u32 edges, u32 ms, u32 drive, u32 duty, u32 fault) {
    u32 control = drive | (duty << 8) | (fault << 16);
    if (ms > 32767) ms = 32767;
    store(tach, edges | ((uint64_t)ms << 32) | ((uint64_t)control << 47));
}
static u32 picture, sound, width, height, rate, written, goal;
static byte rgb[800 * 286 * 3], pcm[48000 * 4 * 2];
// Framed C:Report output. Never expose arbitrary RAM or a serial shell.
static byte report[CHUNK];
static u32 report_size, report_state;
void lab_report(byte v) {
    unsigned state = load(report_state);
    if (state == READY)
        return;
    if (v == 2) {
        report_size = 0;
        store(report_state, REQUESTED);
    } else if (state == REQUESTED) {
        if (v == 3)
            store(report_state, READY);
        else if (report_size < sizeof report)
            report[report_size++] = v;
    }
}
#ifdef CM5_JOBS
// Network worker queues a job. Guest takes it and publishes its return code.
// Top byte is phase, next byte is job ID, low 16 bits hold result or stage error.
extern uint32_t bm_wlan_ms(void);
static u32 job_state, job_start, job_duration;
// Six words each before FLUSH, after FLUSH and on return. The guest
// publishes the complete snapshot with the transition to phase 4.
static u32 meter[18], meter_count;
void lab_job_meter(u32 value) {
    if ((load(job_state)>>24)==3 && meter_count<18) meter[meter_count++]=value;
}
#ifndef CM5_68060
/* Scope the compatibility speed to the Silkcut benchmark only. A fast
 * 040 can return success at the dancer, before the mountain scenes. */
extern volatile u32 frf_cpu_ips;
static u32 saved_ips;
static int silk_limited;
static void restore_speed(void) {
    if (silk_limited) {
        store(frf_cpu_ips,saved_ips);
        silk_limited=0;
    }
}
#else
static void restore_speed(void) {}
#endif
void lab_jobs_reset(void) {
    restore_speed();
    store(report_state,IDLE);
    store(job_state,0);
}
void lab_staged(int rc) { store(job_state,rc ? (5u<<24)|(uint16_t)-rc : 0); }
u32 lab_job_take(void) {
    u32 state=load(job_state);
    if (!state) store(job_state,1u<<24);
    if ((state>>24)!=2) return 0;
#ifndef CM5_68060
    if (((state>>16)&255)==4) {
        saved_ips=load(frf_cpu_ips);
        if (!saved_ips || saved_ips>55000000u) {
            store(frf_cpu_ips,55000000u);
            silk_limited=1;
        }
    }
#endif
    meter_count=0;
    job_start=bm_wlan_ms();
    store(job_state,state+(1u<<24));
    return (state>>16)&255;
}
void lab_job_done(u32 rc) {
    u32 state=load(job_state);
    if ((state>>24)==3) {
        restore_speed();
        store(job_duration,bm_wlan_ms()-job_start);
        store(job_state,(state+(1u<<24))|(uint16_t)rc);
    }
}
#endif
static u32 input_kind, applied;
static int dx, dy;
static unsigned buttons;
void lab_init(const byte key[32], uint64_t session, const char *label) {
    memcpy(secret, key, 32);
#ifdef CM5_DEPLOY
    deploy_disconnect();
#endif
    boot = session;
    model = label;
    serial = cached_n = 0;
    temp = 0xffffffffu;
}
void lab_stats(u32 blocks, u32 mc, u32 flags) {
    store(jit, blocks);
    store(temp, mc);
    store(throttled, flags);
}
#ifdef CM5_SCENES
// One bounded, single-writer recording per trial. Only complete sheets
// are published. Downloading them cannot delay the next sampling point.
enum { SHEETS = 7, TILES = 20, STRIDE = 15, PIXELS = 800 * 240 };
static byte scenes[SHEETS][PIXELS];
static u32 armed, first_frame, published;
static void sample_scene(const u32 *p, unsigned w, unsigned h, u32 f) {
    if (!load(armed) || !p || w != 800 || h < 206) return;
    u32 elapsed = f - first_frame;
    if (elapsed >= SHEETS*TILES*STRIDE || elapsed % STRIDE) return;
    unsigned i = elapsed/STRIDE, sheet = i/TILES;
    // If a field was skipped, never publish a sheet containing a hole.
    static unsigned captured;
    if (i != captured) return;
    ++captured;
    unsigned offset = (i%TILES)/5 * 60*800 + i%5 * 160;
    // Match the prior Silkcut captures: green plane, centred guest crop.
    for (unsigned y=0; y<60; ++y)
        for (unsigned x=0; x<160; ++x)
            scenes[sheet][offset+y*800+x] = (byte)(p[(86+y*2)*800+114+4*x] >> 8);
    if (i%TILES == TILES-1) store(published, sheet+1);
}
#endif
void lab_frame(const u32 *p, unsigned w, unsigned h, u32 f, lab_input input) {
    store(frames, f);
#ifdef CM5_SCENES
    sample_scene(p, w, h, f);
#endif
    unsigned kind = load(input_kind);
    if (kind) {
        input(kind, dx, dy, buttons);
        store(applied, load(applied) + 1);
        store(input_kind, 0);
    }
    if (load(picture) != REQUESTED || !p || !w || !h || w > 800 || h > 286)
        return;
    width = w;
    height = h;
    for (unsigned i = 0; i < w * h; i++) {
        rgb[i * 3] = p[i] >> 16;
        rgb[i * 3 + 1] = p[i] >> 8;
        rgb[i * 3 + 2] = p[i];
    }
    store(picture, READY);
}
void lab_audio(const int16_t *p, unsigned n, unsigned hz) {
    store(audio_total, load(audio_total) + n);
    if (load(sound) != REQUESTED || !n || !hz)
        return;
    if (!written)
        rate = hz;
    if (n > goal - written)
        n = goal - written;
    for (unsigned i = 0; i < n * 2; i++) {
        unsigned k = 4 * written + i * 2;
        pcm[k] = p[i];
        pcm[k + 1] = (uint16_t)p[i] >> 8;
    }
    written += n;
    if (written == goal)
        store(sound, READY);
}
static unsigned sign_reply(byte *out, unsigned n) {
    bm_hmac_sha256(secret, 32, out, n, out + n);
    return n + TAG;
}
// Replies use the high opcode bit to prevent reflection. Cache the last
// result so a dropped acknowledgement cannot cause a second keypress.
unsigned lab_packet(const byte *q, unsigned n, byte *out, u32 ms) {
    if (!boot || n < HEADER + TAG || n > LAB_REQUEST_MAX) return 0;
#ifdef CM5_DEPLOY
    if (q[4] != UPLOAD && n != HEADER + TAG) return 0;
#endif
    if (memcmp(q, "P4L1", 4) || q[5] || q[4] < HELLO || q[4] > LAST_OP)
        return 0;
#ifdef CM5_JOBS
    if (q[4]==9) return 0;
#endif
    byte tag[TAG];
    bm_hmac_sha256(secret, 32, q, n-TAG, tag);
    if (!equal(tag, q + n-TAG))
        return 0;
    unsigned op = q[4];
    u32 seq = get(q + 14), a = get(q + 18), b = get(q + 22);
    uint64_t session = ((uint64_t)get(q + 6) << 32) | get(q + 10);
    memcpy(out, q, HEADER);
    out[4] |= 128;
    if (op == HELLO) {
        if (session)
            return 0;
        put(out + 6, boot >> 32);
        put(out + 10, boot);
        put(out + 18, serial);
        unsigned l = strlen(model);
        if (l > 80)
            l = 80;
        memcpy(out + HEADER, model, l);
        return sign_reply(out, HEADER + l);
    }
    if (session != boot)
        return 0;
    if (cached_n && seq == serial && equal(previous, tag)) {
        memcpy(out, cached, cached_n);
        return cached_n;
    }
    if (serial == 0xffffffffu || seq != serial + 1)
        return 0;
    serial = seq;
    byte *d = out + HEADER;
    unsigned len = 0;
#ifdef CM5_MANAGED_LAB
    lab_contact(); /* Fresh authenticated request, never a replay or HELLO. */
#endif
    switch (op) {
#ifdef CM5_MANAGED_LAB
#ifdef CM5_DEPLOY
    case UPLOAD:
        if (lab_restarting() || !deploy_packet(q,n-TAG)) out[5]=2;
        break;
#endif
#ifdef CM5_JOBS
#if defined(CM5_NVME) && defined(CM5_IO_FAN)
    case PLATFORM: {
        extern unsigned cm5_platform(uint32_t *, unsigned, uint32_t);
        u32 words[32];
#ifdef CM5_NVME_CHECK
        int invalid = a>7 || (a>=4 ? !b : !!b);
#else
        int invalid = (a>3 && a!=8) || b;
#endif
        if (invalid || (a>=2 && a!=8 && (load(job_state)>>24)!=1 && (load(job_state)>>24)!=4)) {
            out[5]=2; break;
        }
        unsigned count = cm5_platform(words, a, b);
        for (unsigned i=0; i<count; ++i) put(d+4*i,words[i]);
        len=4*count;
        break;
    }
#endif
#ifdef CM5_CPU_TRIAL
    case CPU_MODE: {
#ifdef CM5_SHADOW_TRIAL
        if (a==0 && b==146) {
            extern void m060_shadow_counts(u32 *);
            u32 data[8];
            m060_shadow_counts(data);
            for (unsigned i=0;i<8;i++) put(d+4*i,data[i]);
            len=32;
            break;
        }
        if (a==0 && b==145) {
            extern unsigned m060_shadow_report(u32 *);
            u32 data[35];
            unsigned count=m060_shadow_report(data);
            for (unsigned i=0;i<count;i++) put(d+4*i,data[i]);
            len=4*count;
            break;
        }
#endif
        u32 phase=load(job_state)>>24;
#ifdef CM5_68060
#ifdef CM5_LIVE_PROFILE
#ifdef CM5_FP_PHASES
        if (b==192 && a<16) {
            extern volatile u32 live_ticks[256][8];
            for (unsigned i=0;i<128;i++) put(d+4*i,live_ticks[a*16+i/8][i%8]);
            len=512;
            break;
        }
#endif
        if (b==193 && !a) {
            extern u32 live_chain[3];
            for (unsigned i=0;i<3;i++) put(d+4*i,live_chain[i]);
            len=12;
            break;
        }
        if (b==178 || b==180) {
            extern unsigned live_report(u32,u32 *,unsigned);
            u32 data[192];
            unsigned count=live_report(a,data,b==180);
            for (unsigned i=0;i<count;i++) put(d+4*i,data[i]);
            len=count*4;
            break;
        }
#endif
        if (!a && (b==146 || b==147 || b==148)) {
            extern u32 m060_segments[11];
            unsigned count=b==148 ? 11 : b==147 ? 6 : 5;
            for (unsigned i=0;i<count;i++) put(d+4*i,load(m060_segments[i]));
            len=count*4;
            break;
        }
#endif
        if (b || a>8 || (a && phase!=1 && phase!=4)) { out[5]=2; break; }
#ifdef CM5_68060
        extern void m060_lab_stats(u32, u32 *);
        u32 words[8];
        m060_lab_stats(a, words);
        for (unsigned i=0;i<8;i++) put(d+4*i,words[i]);
        len=32;
#else
        if (a) { out[5]=2; break; }
        memset(d,0,32);
        len=32;
#endif
        break;
    }
#define LAST_JOB 11
#else
#define LAST_JOB 9
#endif
    case JOB: {
        u32 phase=load(job_state)>>24;
#ifdef CM5_HYBRID_CORPUS
        if (a==11) { out[5]=2; break; } /* No truncated demo3. */
#elif defined(CM5_CPU_TRIAL)
        if (a==3) { out[5]=2; break; } /* Full demo unavailable in this overlay. */
#endif
        if (b || a>LAST_JOB) out[5]=2;
        else if (a && phase!=1 && phase!=4) out[5]=1;
        else {
            if (a) {
                store(report_state,IDLE);
                store(job_state,(2u<<24)|(a<<16));
            }
            u32 status=load(job_state);
            put(out+18,status);
            if ((status>>24)==4) {
                put(d,load(job_duration));
                len=4;
                for (unsigned i=0;i<meter_count;i++,len+=4) put(d+len,meter[i]);
            }
            put(out+22,ms);
        }
        break;
    }
#endif
    case CONTROL:
        if (b || a < LAB_RESET || a > LAB_TRY || !lab_control(a))
            out[5] = 2;
        break;
#endif
    case STATUS: {
        uint64_t sample = load(tach);
        u32 stats[] = {ms,
                       load(frames),
                       load(audio_total),
                       load(jit),
                       load(temp),
                       load(throttled),
                       load(applied),
                       load(input_kind),
                       (u32)sample,
                       (sample >> 32) & 32767};
        for (unsigned i = 0; i < sizeof stats / sizeof *stats; i++)
            put(d + i * 4, stats[i]);
        len = sizeof stats;
#ifdef BCM2712
        if (a == 201 && !b) {
            extern void cm5_display_status(u32 *);
            u32 display[6];
            cm5_display_status(display);
            for (unsigned i = 0; i < 6; ++i) put(d + 4*i, display[i]);
            len = sizeof display;
        }
#endif
#ifdef CM5_IO_FAN
        /* Preserve the ten-word status for older controllers. */
        if (a == 200 && !b && stats[9]) {
            put(d + len, sample >> 47);
            len += 4;
        }
#endif
        break;
    }
    case PICTURE:
#ifdef CM5_SCENES
        if (a == 205) {
            if (load(armed) || b > 30000) { out[5] = 2; break; }
            first_frame = load(frames) + b + 1;
            store(armed, 1);
            put(out+18, first_frame);
            put(out+22, 0x53434e31); // SCN1
            break;
        }
        if (a == 206) {
            if (b >= SHEETS || !load(armed)) { out[5] = 2; break; }
            if (load(published) <= b || load(picture) == REQUESTED) { out[5] = 1; break; }
            width = 800;
            height = 240;
            for (unsigned i=0; i<PIXELS; ++i)
                rgb[3*i] = rgb[3*i+1] = rgb[3*i+2] = scenes[b][i];
            store(picture, READY);
            break;
        }
#endif
        if (load(picture) == REQUESTED)
            out[5] = 1;
        else
            store(picture, REQUESTED);
        break;
    case SOUND:
        if (!a || a > sizeof pcm / 4)
            out[5] = 2;
        else if (load(sound) == REQUESTED)
            out[5] = 1;
        else {
            goal = a;
            written = 0;
            store(sound, REQUESTED);
        }
        break;
    case FETCH: {
        if (a != PICTURE && a != SOUND) {
            out[5] = 2;
            break;
        }
        if ((a == PICTURE ? load(picture) : load(sound)) != READY) {
            out[5] = 1;
            break;
        }
        unsigned size = a == PICTURE ? width * height * 3 : written * 4;
        if (b >= size) {
            out[5] = 2;
            break;
        }
        put(out + 18, size);
        put(out + 22, a == PICTURE ? (width << 16 | height) : rate);
        len = size - b;
        if (len > CHUNK)
            len = CHUNK;
        memcpy(d, (a == PICTURE ? rgb : pcm) + b, len);
        break;
    }
    case REPORT:
        if (load(report_state) != READY)
            out[5] = 1;
        else {
            len = report_size;
            memcpy(d, report, len);
            store(report_state, IDLE);
        }
        break;
    case INPUT: {
        unsigned kind = a >> 24;
        if (kind < 1 || kind > 3 || (kind == 1 && b > 255) || (kind == 2 && b > 7) ||
            (kind == 3 && b > 1)) {
            out[5] = 2;
            break;
        }
        if (load(input_kind)) {
            out[5] = 1;
            break;
        }
        dx = (int8_t)(a >> 8);
        dy = (int8_t)a;
        buttons = b;
        store(input_kind, kind);
        break;
    }
    }
    cached_n = sign_reply(out, HEADER + len);
    memcpy(previous, tag, TAG);
    memcpy(cached, out, cached_n);
    return cached_n;
}

uint32_t lab_frames(void) { return load(frames); }
