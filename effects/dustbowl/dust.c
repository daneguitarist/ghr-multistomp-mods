/* effects/dustbowl/dust.c - GerbilHamsterRecords DUSTBOWL, for the pedal
 *
 * Whatever you play is played into a beat-up resonator guitar that's been out
 * in the desert: a bell-brass body, a spun aluminum cone, a biscuit bridge and
 * six strings. The strings ring along with you at their own pitches (a period
 * of delay each, damped, a little stiff, a little sharp when they're hit
 * hard), the cone and the body ring under them, a loose biscuit rattles when
 * you dig in, sand crackles in the cone, wind gusts across the strings, and it
 * all echoes off a canyon. Ported from the Organelle M patch DUSTBOWL 1.1.
 *
 *   MIX    0 = only your guitar, 100 = only the resonator (equal power)
 *   FRET   (v0.16: both ways) -12 .. OPEN .. +12: the open strings in the
 *          middle, up to an octave below them (the bar slides the whole
 *          resonator down) or up to an octave above. Turn it and the bar lifts,
 *          slides there and lands, quietly. In open G: -2 = C, -5 = A,
 *          +2 = A, +5 = C, +7 = D: slide to the key you're playing in and it
 *          rings much harder.
 *   RING   how long the strings ring, 0.5 .. 20 s (rust shortens it)
 *   RUST   duller, stiffer strings, each one sour its own way, the tuning
 *          wandering in the heat. Past 50 the second-highest string goes dead
 *          (a plunk), past 85 the second-lowest goes too.
 *   TUNE   open G (D G D G B D), open D, open D minor, standard, DADGAD
 *   DUST   (v0.14, in stages) up to 30: everything hangs in the air longer
 *          (up to 2.5x the ring); 30 .. 50: the bowl - the strings sing on
 *          and on (infinite sustain, a soft ceiling so they can); past 50:
 *          they warble, each wandering off pitch its own way; past 85, and
 *          only there: the grit - the loose biscuit buzzing when you dig in,
 *          sand crackling in the cone. (The wind is gone: it read as noise.)
 *   GORGE  the canyon: three far echoes off rock, darker each time, and a
 *          long tail, 1.5 .. 8 s - and (v0.14) the disc grows with it: the
 *          cone and the body down to 0.6x the size, every ring lower (up to
 *          9 semitones) and longer (up to 2x)
 *   LEVEL
 * Your playing plucks the strings (v0.12): every attack - the level jumping
 * 6 dB over where it's been - strums them like a harp (v0.13: a soft touch on
 * each string in turn, up then down, no noise), harder the harder you hit, and
 * your guitar goes into them mostly on its attacks (40% while a note holds),
 * so they're struck in time with you instead of swelling into a drone. When
 * you stop they ring out (RING) and go quiet, unless the wind is up. v0.12
 * also starts shorter and drier: RING 45 (about 2.6 s), GORGE 25, DUST 8.
 * The cone (60) sits where the Organelle has it; the bar takes 184 ms to land.
 *   WIDTH  (v0.16) MONO (the default: both outputs get the same) or STEREO:
 *          the low three strings on the left output, the high three on the
 *          right; the cone, the body and the canyon stay in the middle, and
 *          your guitar keeps whatever width it came in with.
 * v0.16: the strings don't drift any more. Every strum is a little push to
 * one side, and the high strings (which ring longest) were holding on to
 * every push: the offset piled up until they went sharp and buzzed against
 * the bowl's ceiling (the "phhhvvvrrr" up the neck, the crackle when the
 * notes came fast). Each string now has a DC blocker inside its loop (3.5 Hz,
 * its tiny phase lead made up in the string's length, so the tuning doesn't
 * move), and nothing in a string can build up past what it's played.
 *
 * Memory: everything lives in the slot's delay memory (instance[3], the
 * pedal's SDRAM): the bookkeeping behind a magic word, then six string loops
 * (v0.16: twice as long, for an octave down), the eight lines of the tail,
 * and 1.49 s of canyon. 422,016 bytes of the slot's 705,600. Everything it leaves there reads as an ordinary float (the
 * pedal doesn't clear the memory between effects, and the next one may read
 * it as audio without checking): the canyon is floats, not 16-bit pairs; the
 * random seed is kept as two 16-bit halves; the counters never go below 0;
 * and the bookkeeping values that run big (the string lengths, the notes, the
 * bar's fret, the cone's filter states, the level sums and dB readings) are
 * kept scaled down by a power of two (v0.14: the high-passes' states too), so
 * nothing in it reads bigger than 8.
 * The descriptor is
 * checked word by word (same check as SKIPPING STONE). It's all cleared a
 * slice at a time after an init (23 ms, your guitar passes straight through
 * meanwhile). Without the memory it just passes your guitar through.
 *
 * Built on the Stomphacks clean-room pipeline (MIT, Thomas Hammer). Kernel
 * rules (docs/building-effects.md): no calls, no divides, no math library,
 * no statics, no constant tables; guard prologue and output clamp mandatory.
 *
 * Copyright (c) 2026 GerbilHamsterRecords. MIT license.
 */

#include <stdint.h>
#include "sh_params.h"

#define BLOCK_S       3.6281179e-4f   /* 16 / 44100 */
#define FS            44100.0f
#define TWO_PI_FS     1.4247585e-4f   /* 2 pi / 44100 */

typedef union { float f; uint32_t u; } fbits;

#define EXP2(x, out) do { float x_ = (x); int i_ = (int)x_; \
        if ((float)i_ > x_) i_ -= 1; \
        float f_ = x_ - (float)i_; \
        float p_ = 1.0f + f_ * (0.69583356f + f_ * (0.22606716f + f_ * 0.078024521f)); \
        fbits b_; b_.u = (uint32_t)(i_ + 127) << 23; (out) = p_ * b_.f; \
    } while (0)

#define RECIP(x, out) do { float xr_ = (x); fbits b_; b_.f = xr_; \
        b_.u = 0x7EF311C3u - b_.u; float r_ = b_.f; \
        r_ = r_ * (2.0f - xr_ * r_); r_ = r_ * (2.0f - xr_ * r_); \
        r_ = r_ * (2.0f - xr_ * r_); (out) = r_; } while (0)

#define LOG2(x, out) do { fbits b_; b_.f = (x); \
        int e_ = (int)((b_.u >> 23) & 255u) - 127; \
        b_.u = (b_.u & 0x007FFFFFu) | 0x3F800000u; float m_ = b_.f - 1.0f; \
        (out) = (float)e_ + m_ * (1.43854537f - m_ * (0.67807154f - m_ * \
                (0.32361048f - m_ * 0.08427316f))); } while (0)

/* sin(pi/2 * x), 0 <= x <= 1 */
#define SINQ(x, out) do { float s_ = (x); float s2_ = s_ * s_; \
        (out) = s_ * (1.5707963f - s2_ * (0.64596410f - s2_ * (0.079692626f \
                - s2_ * 0.0046817541f))); } while (0)

/* Pd's bp~ cosine: 1 - g/2 + g^2/24 - g^3/720, g = w^2 */
#define QCOS(w, out) do { float g_ = (w) * (w); \
        (out) = 1.0f - g_ * (0.5f - g_ * (0.041666667f - g_ * 0.0013888889f)); } while (0)

/* Pd's bp~ coefficients for f (Hz) and Q */
#define BPCOEF(f, iq, c1, c2, gn) do { float w_ = (f) * TWO_PI_FS; \
        float om_ = w_ * (iq); if (om_ > 1.0f) om_ = 1.0f; \
        float r_ = 1.0f - om_, cs_; QCOS(w_, cs_); \
        (c1) = 2.0f * cs_ * r_; (c2) = -r_ * r_; \
        (gn) = 2.0f * om_ * (om_ + r_ * w_); } while (0)

#define RNG_STEP(r) ((r) = (r) * 1664525u + 1013904223u)
#define NOISE(r)    ((float)(int32_t)(r) * 4.6566129e-10f)   /* -1 .. 1 */

#define NS        6
#define SLEN      2048u
#define SMASK     2047u
#define NV        8
#define CN        65536u                 /* canyon: 1.49 s, float */
#define CMASK     (CN - 1u)
#define CAMAX     4.0f                   /* the canyon's full scale: +-4.0 */
#define CT1       18963u                 /* the three echoes: 430, 790, 1310 ms */
#define CT2       34839u
#define CT3       57771u
#define NCONE     16
#define NBODY     5

/* the tail's eight lines (samples): 48.23 53.69(+-0.9 swaying) 62.27 69.81
 * 77.09 87.23 96.07 108.29 ms; line 1 sways, so it gets a longer ring */
#define VL0 2127u
#define VL1 2432u
#define VL2 2746u
#define VL3 3079u
#define VL4 3400u
#define VL5 3847u
#define VL6 4237u
#define VL7 4776u

/* the memory map (bytes from the base of the delay memory) */
#define OFF_STR   4096u
#define OFF_VERB  (OFF_STR + NS * SLEN * 4u)            /*  53,248 */
#define VTOT      (VL0 + VL1 + VL2 + VL3 + VL4 + VL5 + VL6 + VL7)   /* 26,644 floats */
#define OFF_CAN   ((OFF_VERB + VTOT * 4u + 63u) & ~63u)  /* 159,872: 64-aligned */
#define MEM_BYTES (OFF_CAN + CN * 4u)                    /* 422,016 */
#ifndef PLUCK_A
#define PLUCK_A 1.0f
#endif
#define MEM_MAGIC 0x44555337u                           /* "DUS7" (v0.16; "DUS6" v0.15; "DUS5" v0.14, "DUS4" v0.13, "DUS3" v0.12, "DUS2" v0.11, "DUST" the 16-bit canyon) */
#define CLR_STEP  6144u                                 /* bytes cleared per block (all of it in 69 blocks, 25 ms) */

typedef struct {
    uint32_t magic, clr, seedLo, blk;   /* the seed: low 16 bits here... */
    /* knobs, smoothed */
    float kMix, kRing, kRust, kDust, kCan, lev, dg, wg;
    /* the bar */
    float pos, posStep, landed;
    int32_t posLeft, fretTgt;
    /* the tuning */
    int32_t tun, noteLeft;
    float note[NS], noteStep[NS];
    /* the strings */
    uint32_t swp;
    float sD[NS], sG[NS], sEnv[NS], sLp[NS], a1x[NS], a1y[NS], a2x[NS], a2y[NS];
    float dcm[NS];                   /* v0.16: each string's DC blocker (what it has drifted to) */
    float width;                     /* v0.16: WIDTH on its way, 0 MONO .. 1 STEREO */
    float det[NS], heat[NS], heatS[NS], heatStep[NS];
    int32_t heatLeft, heatClock;
    float sW, sAp, sTk, ringc, damp;
    /* the input */
    float inG, inGt, msIn, msX, msC, msW;
    int32_t nIn, nEnv;
    float h1w, h2w;                  /* the strings' two 40 Hz high-passes */
    float pickLp, strumT, strumA, strumSp, strumDir;   /* (pickLp: unused since v0.12) */
    /* the wind */
    float wAmp, wStep;
    int32_t wLeft, wClock;
    float wl1, wl2, wr1, wr2;
    /* the cone and the body */
    float cl1[NCONE], cl2[NCONE], cc1[NCONE], cc2[NCONE], cg[NCONE];
    float coneDb;
    /* the biscuit */
    float rh1, rh2, rlp;
    /* the sand */
    float sandS, thr, thrStep, hiss, hissStep, sGate;
    int32_t thrLeft, hissLeft;
    float kb1, kb2, khp, hhp;
    /* the canyon */
    uint32_t cwp;
    float t1lp, t2lp, t3lp, chp, canAmt;
    uint32_t vp[NV];
    float vlp[NV], vg[NV], vph;
    /* the mix and the guard */
    float gAvg, guard, gCeil, dampT, whp, wlp;
    /* the pluck listener: fast and slow level (mean squares), and the wait before the next (kept /64) */
    float onF, onS, onHold, att, fgPrev, lift, liftPrev;   /* lift: the bar off the strings, 0..1 */     /* att: how much of an attack we're in, 0..1 */
    float zero;                      /* always 0, read from memory: a clearing loop can't become a memset call */
    uint32_t seedHi;                 /* ...high 16 bits here (a whole random word can read as NaN) */
} DustMem;

typedef char dust_mem_size_check[(sizeof(DustMem) <= OFF_STR) ? 1 : -1];
typedef char dust_map_check[(OFF_CAN >= OFF_VERB + VTOT * 4u && MEM_BYTES <= 705600u) ? 1 : -1];

typedef struct {
    float alive;
    uint32_t blk;
    float spare0, spare1;
} DustState;

typedef char dust_state_size_check[(sizeof(DustState) == SH_STATE_BYTES) ? 1 : -1];


void SH_AUDIO_FN(void **instance, void **ctx)
{
    const float *coef = (const float *)instance[1];
    float *eff        = (float *)ctx[1];
    DustState *st     = (DustState *)instance[2];
    int i;

    /* ---- mandatory guard prologue -------------------------------------- */
    unsigned ok = 1;
#ifdef SH_STATE_GUARD
    if (((const uint32_t *)instance[2])[SH_STATE_GUARD_WORD] != SH_STATE_GUARD)
        ok = 0;
#endif
    float fade  = coef[SH_COEFF_BYPASS];
    float tMix  = coef[SH_PARAM_MIX];
    float tFret = coef[SH_PARAM_FRET];
    float tRing = coef[SH_PARAM_RING];
    float tRust = coef[SH_PARAM_RUST];
    float tTune = coef[SH_PARAM_TUNE];
    float tDust = coef[SH_PARAM_DUST];
    float tCan  = coef[SH_PARAM_GORGE];
    float tLev  = coef[SH_PARAM_LEVEL];
    float tWid  = coef[SH_PARAM_WIDTH];
    if (!(fade  >= 0.0f && fade  <= 1.0f))   ok = 0;
    if (!(tMix  >= 0.0f && tMix  <= 1.001f)) ok = 0;
    if (!(tFret >= 0.0f && tFret <= 1.001f)) ok = 0;
    if (!(tRing >= 0.0f && tRing <= 1.001f)) ok = 0;
    if (!(tRust >= 0.0f && tRust <= 1.001f)) ok = 0;
    if (!(tTune >= 0.0f && tTune <= 1.001f)) ok = 0;
    if (!(tDust >= 0.0f && tDust <= 1.001f)) ok = 0;
    if (!(tCan  >= 0.0f && tCan  <= 1.001f)) ok = 0;
    if (!(tLev  >= 0.0f && tLev  <= 1.6f))   ok = 0;
    if (!(tWid  >= 0.0f && tWid  <= 1.001f)) ok = 0;

    if (!ok) {
        for (i = 0; i < SH_FRAMES; i++) {
            eff[i]                  = 0.0f;
            eff[i + SH_CH_B_OFFSET] = 0.0f;
        }
        return;
    }

    int fresh = 0;
    if (st->alive != 1.0f) { st->alive = 1.0f; st->blk = 0u; fresh = 1; }
    st->blk++;

    /* ---- the delay memory: is it there? ----------------------------------- */
    DustMem *mem = 0;
    {
        uintptr_t dp = (uintptr_t)instance[3];
        if (dp != 0u && (dp & 3u) == 0u) {
            const uint32_t *dd = (const uint32_t *)dp;
            uint32_t b = dd[0], e = dd[1], sz = dd[2];
            if (b >= 0xC0000000u && b < 0xE0000000u && (b & 3u) == 0u
                && e > b && e <= 0xE0000000u && (uint32_t)(e - b) == sz
                && sz >= MEM_BYTES)
                mem = (DustMem *)(uintptr_t)b;
        }
    }
    if (!mem) {
        /* no memory, no guitar: your playing straight through */
        return;
    }
    uint8_t *base = (uint8_t *)mem;
    float *sbuf = (float *)(base + OFF_STR);
    float *vbuf = (float *)(base + OFF_VERB);
    float *cbuf = (float *)(base + OFF_CAN);

    /* ---- the bookkeeping: checked every block, started over if anything in
     * it looks wrong (or the effect was just initialised) ------------------- */
    {
        uint32_t magic = MEM_MAGIC ^ (uint32_t)(uintptr_t)mem;
        int bad = fresh || mem->magic != magic;
        float chk = mem->kMix + mem->kRing + mem->kRust + mem->kDust + mem->kCan + mem->lev
                  + mem->dg + mem->wg + mem->pos + mem->inG + mem->guard + mem->gCeil
                  + mem->gAvg + mem->wAmp + mem->sandS + mem->damp + mem->ringc + mem->whp
                  + mem->chp + mem->t1lp + mem->t2lp + mem->t3lp + mem->h1w + mem->h2w
                  + mem->msIn + mem->msX + mem->msC + mem->msW + mem->coneDb + mem->wlp;
        chk += mem->pickLp + mem->rh1 + mem->rh2 + mem->rlp + mem->kb1 + mem->kb2
             + mem->khp + mem->hhp + mem->thr + mem->hiss + mem->sGate
             + mem->wl1 + mem->wl2 + mem->wr1 + mem->wr2 + mem->posStep + mem->wStep
             + mem->thrStep + mem->hissStep + mem->strumT + mem->vph + mem->canAmt + mem->dampT
             + mem->onF + mem->onS + mem->onHold + mem->strumA + mem->att + mem->fgPrev + mem->lift + mem->liftPrev + mem->width;
        {
            int k;
            #pragma UNROLL(1)
            for (k = 0; k < NS; k++)
                chk += mem->sLp[k] + mem->a1x[k] + mem->a1y[k] + mem->a2x[k] + mem->a2y[k]
                     + mem->heatS[k] + mem->heatStep[k] + mem->noteStep[k] + mem->det[k] + mem->heat[k] + mem->dcm[k];
            #pragma UNROLL(1)
            for (k = 0; k < NCONE; k++) chk += mem->cl1[k] + mem->cl2[k] + mem->cc1[k] + mem->cc2[k] + mem->cg[k];
            #pragma UNROLL(1)
            for (k = 0; k < NV; k++) chk += mem->vlp[k];
        }
        if (!(chk > -1.0e7f && chk < 1.0e7f)) bad = 1;
        if (mem->clr > MEM_BYTES || mem->swp > SMASK || mem->cwp > CMASK) bad = 1;
        if (mem->tun < 0 || mem->tun > 4 || mem->fretTgt < 0 || mem->fretTgt > 24) bad = 1;
        if (!(mem->pos >= -3.125f && mem->pos <= 3.125f)) bad = 1;           /* -12.5 .. 12.5 semitones, /4 */
        if (!(mem->width >= 0.0f && mem->width <= 1.0f)) bad = 1;
        if (!(mem->guard >= 0.0f && mem->guard <= 1.0f && mem->damp >= 0.9f && mem->damp <= 1.0f)) bad = 1;
        if (!(mem->onF >= 0.0f && mem->onF <= 4.0f && mem->onS >= 0.0f && mem->onS <= 4.0f
              && mem->onHold >= 0.0f && mem->onHold <= 4.0f && mem->strumA >= 0.0f && mem->strumA <= 4.0f
              && mem->att >= 0.0f && mem->att <= 1.0f && mem->fgPrev >= 0.0f && mem->fgPrev <= 1.0f
              && mem->lift >= 0.0f && mem->lift <= 1.0f && mem->liftPrev >= 0.2f && mem->liftPrev <= 1.0f
              && mem->strumSp >= 0.015f && mem->strumSp <= 0.03f && mem->strumDir >= 0.0f && mem->strumDir <= 1.0f)) bad = 1;
        if (mem->vp[0] >= VL0 || mem->vp[1] >= VL1 || mem->vp[2] >= VL2 || mem->vp[3] >= VL3
            || mem->vp[4] >= VL4 || mem->vp[5] >= VL5 || mem->vp[6] >= VL6 || mem->vp[7] >= VL7) bad = 1;
        {
            int s;
            #pragma UNROLL(1)
            for (s = 0; s < NS; s++) {
                if (!(mem->sD[s] >= 0.0234375f && mem->sD[s] <= 15.9375f)) bad = 1;   /* 3 .. 2040, /128 */
                if (!(mem->dcm[s] > -8.0f && mem->dcm[s] < 8.0f)) bad = 1;
                if (!(mem->sG[s] >= 0.0f && mem->sG[s] < 1.0f)) bad = 1;
                if (!(mem->sEnv[s] >= 0.0f && mem->sEnv[s] < 8.0f)) bad = 1;
                if (!(mem->note[s] > 1.875f && mem->note[s] < 4.375f)) bad = 1;      /* 30 .. 70, /16 */
            }
        }
        if (bad) {
            /* field by field: a zeroing loop could become a memset call */
            int s;
            mem->magic = magic;
            mem->clr = OFF_STR;
            mem->zero = 0.0f;
            uint32_t sd = 0x2545F491u ^ (uint32_t)(uintptr_t)mem;
            mem->blk = 0u;
            mem->kMix = tMix; mem->kRing = tRing; mem->kRust = tRust;
            mem->kDust = tDust; mem->kCan = tCan; mem->lev = tLev;
            {
                float sa, sb;
                SINQ(1.0f - tMix, sa); SINQ(tMix, sb);
                mem->dg = sa; mem->wg = sb;
            }
            {
                int f = (int)(tFret * 24.0f + 0.5f);              /* v0.16: 0 .. 24 = -12 .. +12, OPEN at 12 */
                if (f < 0) f = 0;
                if (f > 24) f = 24;
                mem->fretTgt = f; mem->pos = (float)(f - 12) * 0.25f; mem->landed = mem->pos;
            }
            mem->posStep = 0.0f; mem->posLeft = 0;
            {
                int t = (int)(tTune * 4.0f + 0.5f);
                if (t < 0) t = 0;
                if (t > 4) t = 4;
                mem->tun = t;
                /* open G, open D, open Dm, standard, DADGAD */
                mem->note[0] = ((t == 3) ? 40.0f : 38.0f) * 0.0625f;   /* (notes kept /16) */
                mem->note[1] = ((t == 0) ? 43.0f : 45.0f) * 0.0625f;
                mem->note[2] = 50.0f * 0.0625f;
                mem->note[3] = ((t == 1) ? 54.0f : (t == 2) ? 53.0f : 55.0f) * 0.0625f;
                mem->note[4] = ((t == 0 || t == 3) ? 59.0f : 57.0f) * 0.0625f;
                mem->note[5] = ((t == 3) ? 64.0f : 62.0f) * 0.0625f;
            }
            mem->noteLeft = 0;
            mem->swp = 0u;
            #pragma UNROLL(1)
            for (s = 0; s < NS; s++) {
                mem->noteStep[s] = 0.0f;
                mem->sD[s] = 100.0f * 0.0078125f; mem->sG[s] = 0.0f; mem->sEnv[s] = 0.0f;
                mem->sLp[s] = 0.0f; mem->a1x[s] = 0.0f; mem->a1y[s] = 0.0f;
                mem->a2x[s] = 0.0f; mem->a2y[s] = 0.0f; mem->dcm[s] = 0.0f;
                RNG_STEP(sd);
                mem->det[s] = NOISE(sd);              /* each string sour its own way */
                mem->heat[s] = 0.0f; mem->heatS[s] = 0.0f; mem->heatStep[s] = 0.0f;
            }
            mem->seedLo = sd & 0xFFFFu; mem->seedHi = sd >> 16;
            mem->heatLeft = 0; mem->heatClock = 0;
            mem->sW = 1.0f; mem->sAp = 0.0f; mem->sTk = 0.0f; mem->ringc = 1.0f;
            mem->damp = 1.0f;
            mem->inG = 1.0f; mem->inGt = 1.0f;
            mem->msIn = 0.0f; mem->msX = 0.0f; mem->msC = 0.0f; mem->msW = 0.0f;
            mem->nIn = 0; mem->nEnv = 0;
            mem->h1w = 0.0f; mem->h2w = 0.0f;
            mem->pickLp = 0.0f; mem->strumT = -1.0f; mem->strumA = 0.054f; mem->strumSp = 0.022f; mem->strumDir = 0.0f;
            mem->wAmp = 0.0f; mem->wStep = 0.0f; mem->wLeft = 0; mem->wClock = 0;
            mem->wl1 = 0.0f; mem->wl2 = 0.0f; mem->wr1 = 0.0f; mem->wr2 = 0.0f;
            #pragma UNROLL(1)
            for (s = 0; s < NCONE; s++) {
                mem->cl1[s] = 0.0f; mem->cl2[s] = 0.0f;
                mem->cc1[s] = 0.0f; mem->cc2[s] = 0.0f; mem->cg[s] = 0.0f;
            }
            mem->coneDb = 0.0f;                        /* (kept /32) */
            mem->rh1 = 0.0f; mem->rh2 = 0.0f; mem->rlp = 0.0f;
            mem->sandS = 0.0f; mem->thr = 1.0f; mem->thrStep = 0.0f; mem->thrLeft = 0;
            mem->hiss = 0.0f; mem->hissStep = 0.0f; mem->hissLeft = 0; mem->sGate = 0.0f;
            mem->kb1 = 0.0f; mem->kb2 = 0.0f; mem->khp = 0.0f; mem->hhp = 0.0f;
            mem->cwp = 0u;
            mem->t1lp = 0.0f; mem->t2lp = 0.0f; mem->t3lp = 0.0f; mem->chp = 0.0f;
            mem->canAmt = tCan;
            #pragma UNROLL(1)
            for (s = 0; s < NV; s++) { mem->vp[s] = 0u; mem->vlp[s] = 0.0f; mem->vg[s] = 0.0f; }
            mem->vph = 0.0f;
            mem->gAvg = 0.0f; mem->guard = 1.0f; mem->gCeil = 1.0f; mem->dampT = 1.0f;
            mem->whp = 0.0f; mem->wlp = 0.0f;
            mem->onF = 0.0f; mem->onS = 0.0f; mem->onHold = 0.0f; mem->att = 0.0f; mem->fgPrev = 0.14f; mem->lift = 0.0f; mem->liftPrev = 1.0f;
            mem->width = (tWid > 0.5f) ? 1.0f : 0.0f;
        }
    }

    /* ---- the delay lines are cleared a slice at a time (25 ms in all);
     * meanwhile your guitar goes straight through ---------------------------- */
    if (mem->clr < MEM_BYTES) {
        float z = mem->zero;
        float *p = (float *)(base + mem->clr);
        uint32_t n = (MEM_BYTES - mem->clr) >> 2;
        if (n > (CLR_STEP >> 2)) n = CLR_STEP >> 2;
        uint32_t k;
        #pragma UNROLL(1)
        for (k = 0; k < n; k++) p[k] = z;
        mem->clr += n << 2;
        return;
    }

    /* =================== control rate (once a block) =================== */
    const float KA = 0.05f;
    float kMix  = mem->kMix  + KA * (tMix  - mem->kMix);
    float kRing = mem->kRing + KA * (tRing - mem->kRing);
    float kRust = mem->kRust + KA * (tRust - mem->kRust);
    float kDust = mem->kDust + KA * (tDust - mem->kDust);
    float kCan  = mem->kCan  + KA * (tCan  - mem->kCan);
    mem->kMix = kMix; mem->kRing = kRing; mem->kRust = kRust; mem->kDust = kDust; mem->kCan = kCan;
    /* DUST (v0.14), in stages: up to 30 everything hangs in the air longer;
     * 30 .. 50 the bowl - it sings on and on (infinite sustain); past 50 the
     * strings start to warble (random, wandering); only past 85 the grit -
     * the biscuit's buzz and the sand's crackle - and even then gently */
    float dHang, dBowl, dWob, dGrit;
    {
        float x = kDust * 3.3333333f; if (x > 1.0f) x = 1.0f;
        dHang = 1.0f + 1.5f * x;                                   /* 1x .. 2.5x the ring */
        x = (kDust - 0.3f) * 5.0f; if (x < 0.0f) x = 0.0f; if (x > 1.0f) x = 1.0f;
        dBowl = x * x * (3.0f - 2.0f * x);
        x = (kDust - 0.5f) * 2.0f; if (x < 0.0f) x = 0.0f; if (x > 1.0f) x = 1.0f;
        dWob = x;
        x = (kDust - 0.85f) * 6.6666667f; if (x < 0.0f) x = 0.0f; if (x > 1.0f) x = 1.0f;
        dGrit = x;
    }
    uint32_t seed = (mem->seedLo & 0xFFFFu) | ((mem->seedHi & 0xFFFFu) << 16);

    /* the bar: FRET 0..23, the bar slides there over 184 ms (quietly: the
     * brush when it landed was too loud through the pedal) */
    {
        int f = (int)(tFret * 24.0f + 0.5f);                     /* v0.16: -12 .. +12 (OPEN = 12) */
        if (f < 0) f = 0;
        if (f > 24) f = 24;
        if (f != mem->fretTgt) {
            mem->fretTgt = f;
            mem->posLeft = 507;                                  /* 184 ms */
            mem->posStep = ((float)(f - 12) * 0.25f - mem->pos) * 1.9723866e-3f; /* / 507 (the bar's place, in semitones, is kept /4) */
        }
        /* v0.15: the bar lifts off while it moves (the glide through the
         * strings came out as a little "phhew"): down 12 dB in ~40 ms, back up
         * over ~80 ms once it's landed */
        if (mem->posLeft > 0) mem->lift += 0.0091f * (1.0f - mem->lift);
        else mem->lift += 0.0045f * (0.0f - mem->lift);
        if (mem->lift < 1.0e-6f) mem->lift = 0.0f;
        if (mem->posLeft > 0) {
            mem->pos += mem->posStep;
            mem->posLeft--;
            if (mem->posLeft == 0) mem->pos = (float)(mem->fretTgt - 12) * 0.25f;
        }
        if (mem->posLeft == 0 && mem->landed != (float)(mem->fretTgt - 12) * 0.25f)
            mem->landed = (float)(mem->fretTgt - 12) * 0.25f;
    }

    /* the tuning: each string glides to its new note over 400 ms */
    {
        int t = (int)(tTune * 4.0f + 0.5f);
        if (t < 0) t = 0;
        if (t > 4) t = 4;
        float n0, n1, n2, n3, n4, n5;
        /* open G: D G D G B D | open D: D A D F# A D | open Dm: D A D F A D
         * standard: E A D G B E | DADGAD                                    */
        n0 = 38.0f; n2 = 50.0f; n5 = 62.0f;
        n1 = 45.0f; n3 = 55.0f; n4 = 57.0f;
        if (t == 0) { n1 = 43.0f; n4 = 59.0f; }
        else if (t == 1) { n3 = 54.0f; }
        else if (t == 2) { n3 = 53.0f; }
        else if (t == 3) { n0 = 40.0f; n4 = 59.0f; n5 = 64.0f; }
        n0 *= 0.0625f; n1 *= 0.0625f; n2 *= 0.0625f;              /* notes are kept /16 */
        n3 *= 0.0625f; n4 *= 0.0625f; n5 *= 0.0625f;
        if (t != mem->tun) {
            mem->tun = t;
            mem->noteLeft = 1102;                                 /* 400 ms */
            mem->noteStep[0] = (n0 - mem->note[0]) * 9.0744102e-4f;
            mem->noteStep[1] = (n1 - mem->note[1]) * 9.0744102e-4f;
            mem->noteStep[2] = (n2 - mem->note[2]) * 9.0744102e-4f;
            mem->noteStep[3] = (n3 - mem->note[3]) * 9.0744102e-4f;
            mem->noteStep[4] = (n4 - mem->note[4]) * 9.0744102e-4f;
            mem->noteStep[5] = (n5 - mem->note[5]) * 9.0744102e-4f;
        }
        if (mem->noteLeft > 0) {
            int s;
            #pragma UNROLL(1)
            for (s = 0; s < NS; s++) mem->note[s] += mem->noteStep[s];
            mem->noteLeft--;
            if (mem->noteLeft == 0) {
                mem->note[0] = n0; mem->note[1] = n1; mem->note[2] = n2;
                mem->note[3] = n3; mem->note[4] = n4; mem->note[5] = n5;
            }
        }
    }

    /* the heat: every 300 ms each string's tuning wanders a little (with rust) */
    if (++mem->heatClock >= 827) {
        int s;
        mem->heatClock = 0;
        if (kRust > 0.01f) {
            #pragma UNROLL(1)
            for (s = 0; s < NS; s++) {
                RNG_STEP(seed);
                float h = mem->heat[s] * 0.97f + NOISE(seed) * 0.25f;
                if (h > 1.0f) h = 1.0f;
                if (h < -1.0f) h = -1.0f;
                mem->heat[s] = h;
                mem->heatStep[s] = (h - mem->heatS[s]) * 1.2091898e-3f;   /* over 300 ms */
            }
            mem->heatLeft = 827;
        }
    }
    if (mem->heatLeft > 0) {
        int s;
        #pragma UNROLL(1)
        for (s = 0; s < NS; s++) mem->heatS[s] += mem->heatStep[s];
        mem->heatLeft--;
    }

    /* the strings: ring, rust, damping, stiffness */
    float t60, sW, sAp, sTk, ringc;
    {
        EXP2(-1.0f + 5.3219281f * kRing, t60);                    /* 0.5 * 40^RING s */
        float lpf;
        EXP2(12.965784f - 2.7369656f * kRust, lpf);               /* 8000 * 0.15^RUST Hz */
        sW = lpf * TWO_PI_FS;
        if (sW > 1.0f) sW = 1.0f;
        sAp = 0.08f + 0.6f * kRust;                               /* stiffness */
        sTk = -0.04f * (1.0f - 0.5f * kRust);                     /* sharp when hit hard */
        EXP2(1.4629995f - 2.6609640f * kRing, ringc);             /* sqrt(3.8 / t60) */
        if (ringc < 0.3f) ringc = 0.3f;
        if (ringc > 2.5f) ringc = 2.5f;
        {   /* DUST's longer hang holds more: feed it a little less (1/sqrt), or the guard steps in and cuts it short */
            float lh, ih;
            LOG2(dHang, lh);
            EXP2(-0.5f * lh, ih);
            ringc *= ih;
        }
        float iw, iap, comp;
        RECIP(sW, iw);
        RECIP(1.0f - sAp, iap);
        comp = (iw - 1.0f) + 2.0f * (1.0f + sAp) * iap;           /* the filters' own delay */
        float tEff = t60 * (1.0f - 0.6f * kRust) * dHang;
        if (tEff < 0.1f) tEff = 0.1f;
        tEff += (120.0f - tEff) * dBowl;                           /* the bowl: two minutes, near enough forever */
        int s;
        #pragma UNROLL(1)
        for (s = 0; s < NS; s++) {
            float m = mem->note[s] * 16.0f + mem->pos * 4.0f + mem->det[s] * kRust * 0.18f
                    + mem->heatS[s] * (kRust * 0.12f + dWob * 0.15f);       /* the heat, and DUST's warble (more and the bowl stops singing) */
            float P;
            EXP2((69.0f - m) * 0.083333333f, P);
            P *= 100.22727f;                                       /* 44100 / 440 */
            /* v0.16: the DC blocker in the loop leads the phase by atan(3.5 Hz / note):
             * the loop comes round that much early, so the line is made that much longer */
            float dcx = 7.9577e-5f * P, dcph = dcx * (1.0f - 0.33333333f * dcx * dcx);
            float D = P - comp + dcph * P * 0.15915494f;
            if (D < 3.0f) D = 3.0f;
            if (D > 2040.0f) D = 2040.0f;
            mem->sD[s] = D * 0.0078125f;                          /* kept /128 */
            float te = tEff;
            if (s == 4 && kRust > 0.5f) te *= 0.07f;               /* a dead string: a plunk */
            if (s == 1 && kRust > 0.85f) te *= 0.12f;
            float ite, g;
            RECIP(te, ite);
            EXP2(-2.2598196e-4f * P * ite, g);                     /* 10^(-3 P / (t60 FS)) */
            {   /* v0.15: make up the loop's own low-pass loss at the string's note. Without
                 * it a high string (up the neck, or with RUST) lost several % every trip
                 * round, hundreds of trips a second: it starved out in a moment */
                float om, cw, ip, al = 1.0f - sW, h2, lh, mk;
                RECIP(P, ip);
                om = 6.2831853f * ip;                              /* the note, in radians per sample */
                QCOS(om, cw);
                h2 = sW * sW;
                RECIP(1.0f - 2.0f * al * cw + al * al, ip);
                h2 *= ip;                                          /* |H|^2 of the one-pole at the note */
                LOG2(h2 + 1.0e-12f, lh);
                EXP2(-0.5f * lh, mk);                              /* 1 / |H| */
                mk *= 1.0f + 0.5f * dcph * dcph;                   /* v0.16: and the DC blocker's own loss at the note */
                if (mk > 1.25f) mk = 1.25f;
                g *= mk;
            }
            g *= mem->damp * (1.0f - 0.004f * mem->lift);          /* v0.15: the bar lifted (sliding) - a little damping too */
            if (g > 0.9999f) g = 0.9999f;
            mem->sG[s] += 0.025f * (g - mem->sG[s]);               /* ~40 ms */
        }
    }
    mem->sW = sW; mem->sAp = sAp; mem->sTk = sTk; mem->ringc = ringc;

    /* the strum (your attacks start it, below): not a brush of noise any more
     * (v0.13 - the noise came through as a static burst) but a harp's: each string touched in turn by a soft 1.5 ms
     * bump - no static, just the strings - low to high, then high to low the
     * next time, faster the harder you hit (16 .. 28 ms between strings) */
    float stT = mem->strumT, stA = mem->strumA * 0.5f * ringc, stSp = mem->strumSp, stIsp;
    RECIP(stSp, stIsp);
    int stOn = (stT >= 0.0f) ? 1 : 0;
    int stDn = (mem->strumDir > 0.5f) ? 1 : 0;
    if (stOn) {
        mem->strumT = stT + BLOCK_S;
        if (mem->strumT > 6.0f * stSp + 0.002f) mem->strumT = -1.0f;
    }

    /* the wind (gone in v0.14: it read as noise; the bowl sings instead) */
    float windV;
    {
        windV = 0.0f;                                              /* v0.14: no wind - the bowl sings instead */
        if (++mem->wClock >= 4685) mem->wClock = 0;
        if (mem->wClock == 1) {
            RNG_STEP(seed);
            float tgt = (0.25f + 0.375f * (NOISE(seed) + 1.0f)) * windV;
            RNG_STEP(seed);
            float tR = 0.9f + 0.8f * (NOISE(seed) + 1.0f);          /* 0.9 .. 2.5 s */
            float itR;
            RECIP(tR * 2756.25f, itR);
            mem->wLeft = (int32_t)(tR * 2756.25f);
            mem->wStep = (tgt - mem->wAmp) * itR;
        }
        if (mem->wLeft > 0) { mem->wAmp += mem->wStep; mem->wLeft--; }
        if (mem->wAmp < 0.0f) mem->wAmp = 0.0f;
        if (windV <= 0.0f && mem->wAmp > 0.0f) mem->wAmp *= 0.995f; /* DUST below 10: the wind dies down */
    }

    /* the sand: the crackle's threshold and the hiss follow how loud it is */
    float sandAmt = dGrit;                                         /* v0.14: only past 85 */
    float rattleAmt = 2.0f * dGrit * (0.35f + 0.65f * dGrit);    /* and half as hard */

    /* the canyon */
    float rt, vg[NV];
    {
        mem->canAmt += 0.0045f * (kCan - mem->canAmt);             /* 80 ms */
        rt = 1.5f + 6.5f * kCan;
        float irt;
        RECIP(rt, irt);
        /* 10^(-3 len / rt) for each line */
        EXP2(-0.48064769f * irt, vg[0]);   /* -3 * log2(10) * 0.04823 */
        EXP2(-0.53506030f * irt, vg[1]);
        EXP2(-0.62056714f * irt, vg[2]);
        EXP2(-0.69570973f * irt, vg[3]);
        EXP2(-0.76826144f * irt, vg[4]);
        EXP2(-0.86931453f * irt, vg[5]);
        EXP2(-0.95741065f * irt, vg[6]);
        EXP2(-1.07918705f * irt, vg[7]);
    }
    /* line 1 sways: 53.69 +- 0.9 ms at 0.1 Hz */
    float vD1;
    {
        float ph = mem->vph + 3.6281179e-5f;                       /* 0.1 Hz */
        if (ph >= 1.0f) ph -= 1.0f;
        mem->vph = ph;
        float x = ph * 4.0f, sn;                                   /* sin(2 pi ph) by quadrants */
        if (x < 1.0f)      { SINQ(x, sn); }
        else if (x < 2.0f) { SINQ(2.0f - x, sn); }
        else if (x < 3.0f) { SINQ(x - 2.0f, sn); sn = -sn; }
        else               { SINQ(4.0f - x, sn); sn = -sn; }
        vD1 = (53.69f + 0.9f * sn) * 44.1f;
    }

    /* the mix: equal power, the guard on the wet side */
    float dgT, wgT;
    SINQ(1.0f - kMix, dgT);
    SINQ(kMix, wgT);
    float dg0 = mem->dg, wg0 = mem->wg;
    float dg1 = dg0 + 0.04f * (dgT - dg0);
    float wg1 = wg0 + 0.04f * (wgT * mem->guard - wg0);
    mem->dg = dg1; mem->wg = wg1;
    float lev0 = mem->lev, lev1 = lev0 + KA * (tLev - lev0);
    mem->lev = lev1;

    /* the cone's body modes: 83, 96, 129, 161, 178 Hz, each dropping a little
     * when it's driven hard (the thin cone softens) */
    /* GORGE grows the disc too (v0.14): up to 0.6x the size - every mode
     * drops (up to 9 semitones) and rings longer (up to 2x) */
    if (fresh || mem->cg[0] == 0.0f || mem->nEnv == 0) {
        float sag = (mem->coneDb * 32.0f - 50.0f) * 0.022222222f;
        if (sag < 0.0f) sag = 0.0f;
        if (sag > 1.0f) sag = 1.0f;
        float zs = 1.0f - 0.4f * mem->canAmt, zq = 1.0f - 0.5f * mem->canAmt;
        BPCOEF(zs * 83.2f  * (1.0f - 0.01745f * sag), zq * 0.11111111f, mem->cc1[0], mem->cc2[0], mem->cg[0]);
        BPCOEF(zs * 95.7f  * (1.0f - 0.02650f * sag), zq * 0.11111111f, mem->cc1[1], mem->cc2[1], mem->cg[1]);
        BPCOEF(zs * 128.8f * (1.0f - 0.04500f * sag), zq * 0.11111111f, mem->cc1[2], mem->cc2[2], mem->cg[2]);
        BPCOEF(zs * 161.2f * (1.0f - 0.03512f * sag), zq * 0.11111111f, mem->cc1[3], mem->cc2[3], mem->cg[3]);
        BPCOEF(zs * 177.5f * (1.0f - 0.00126f * sag), zq * 0.11111111f, mem->cc1[4], mem->cc2[4], mem->cg[4]);
        /* the cone: one broad peak at 300 Hz, narrow metallic ones above */
        BPCOEF(zs * 300.0f,  zq * 0.76923077f,  mem->cc1[5],  mem->cc2[5],  mem->cg[5]);
        BPCOEF(zs * 412.0f,  zq * 0.045454545f, mem->cc1[6],  mem->cc2[6],  mem->cg[6]);
        BPCOEF(zs * 563.0f,  zq * 0.038461538f, mem->cc1[7],  mem->cc2[7],  mem->cg[7]);
        BPCOEF(zs * 742.0f,  zq * 0.033333333f, mem->cc1[8],  mem->cc2[8],  mem->cg[8]);
        BPCOEF(zs * 958.0f,  zq * 0.029411765f, mem->cc1[9],  mem->cc2[9],  mem->cg[9]);
        BPCOEF(zs * 1213.0f, zq * 0.026315789f, mem->cc1[10], mem->cc2[10], mem->cg[10]);
        BPCOEF(zs * 1487.0f, zq * 0.023809524f, mem->cc1[11], mem->cc2[11], mem->cg[11]);
        BPCOEF(zs * 1806.0f, zq * 0.021739130f, mem->cc1[12], mem->cc2[12], mem->cg[12]);
        BPCOEF(zs * 2214.0f, zq * 0.011111111f, mem->cc1[13], mem->cc2[13], mem->cg[13]);
        BPCOEF(zs * 2869.0f, zq * 0.0090909091f, mem->cc1[14], mem->cc2[14], mem->cg[14]);
        BPCOEF(zs * 3541.0f, zq * 0.0076923077f, mem->cc1[15], mem->cc2[15], mem->cg[15]);
    }
    /* each mode's level folded into its gain: 0.55 x5, 0.5, 0.32 .. 0.05 */
    float cgm[NCONE];
    cgm[0] = mem->cg[0] * 0.55f; cgm[1] = mem->cg[1] * 0.55f; cgm[2] = mem->cg[2] * 0.55f;
    cgm[3] = mem->cg[3] * 0.55f; cgm[4] = mem->cg[4] * 0.55f; cgm[5] = mem->cg[5] * 0.5f;
    cgm[6] = mem->cg[6] * 0.32f; cgm[7] = mem->cg[7] * 0.28f; cgm[8] = mem->cg[8] * 0.25f;
    cgm[9] = mem->cg[9] * 0.22f; cgm[10] = mem->cg[10] * 0.18f; cgm[11] = mem->cg[11] * 0.15f;
    cgm[12] = mem->cg[12] * 0.12f; cgm[13] = mem->cg[13] * 0.07f; cgm[14] = mem->cg[14] * 0.06f;
    cgm[15] = mem->cg[15] * 0.05f;

    /* the levels: everything that listens to "how loud" works on ~23 ms windows */
    float thr = mem->thr, hiss = mem->hiss;
    {
        if (mem->thrLeft > 0) { thr += mem->thrStep; mem->thrLeft--; }
        if (mem->hissLeft > 0) { hiss += mem->hissStep; mem->hissLeft--; }
        float gt = (kDust > 0.01f) ? 1.0f : 0.0f;
        mem->sGate += 0.0045f * (gt - mem->sGate);
    }

    /* ============================= audio ============================= */
    float dStep = (dg1 - dg0) * 0.0625f, wStepM = (wg1 - wg0) * 0.0625f, lStep = (lev1 - lev0) * 0.0625f;
    float dgv = dg0, wgv = wg0, lev = lev0;
    float inG = mem->inG, inGt = mem->inGt;
    float msIn = mem->msIn * 16384.0f, msX = mem->msX * 16384.0f, msC = mem->msC * 16384.0f, msW = mem->msW * 16384.0f;   /* (kept /16384) */
    float h1w = mem->h1w * 64.0f, h2w = mem->h2w * 64.0f, pickLp = mem->pickLp;   /* (the high-passes' states are kept /64: v0.14's bowl and big disc drive them past 8) */
    float wl1 = mem->wl1 * 64.0f, wl2 = mem->wl2 * 64.0f, wr1 = mem->wr1 * 64.0f, wr2 = mem->wr2 * 64.0f, wAmp = mem->wAmp;   /* (the wind's states are kept /64) */
    float rh1 = mem->rh1, rh2 = mem->rh2, rlp = mem->rlp;
    float kb1 = mem->kb1, kb2 = mem->kb2, khp = mem->khp, hhp = mem->hhp, sGate = mem->sGate;
    float chp = mem->chp * 64.0f, t1lp = mem->t1lp, t2lp = mem->t2lp, t3lp = mem->t3lp, canAmt = mem->canAmt;
    float whp = mem->whp * 64.0f, wlp = mem->wlp;
    uint32_t swp = mem->swp, cwp = mem->cwp;
    float dcl[NS];                                       /* v0.16: the strings' DC blockers, kept here for the block */
    dcl[0] = mem->dcm[0]; dcl[1] = mem->dcm[1]; dcl[2] = mem->dcm[2];
    dcl[3] = mem->dcm[3]; dcl[4] = mem->dcm[4]; dcl[5] = mem->dcm[5];
    /* WIDTH (v0.16): MONO .. STEREO, a 17 ms crossfade */
    float wdv, wdStep;
    {
        float w0 = mem->width, w1 = (tWid > 0.5f) ? 1.0f : 0.0f;
        if (w1 > w0 + 0.020833334f) w1 = w0 + 0.020833334f;
        if (w1 < w0 - 0.020833334f) w1 = w0 - 0.020833334f;
        wdv = w0; wdStep = (w1 - w0) * 0.0625f;
        mem->width = w1;
    }
    float rustm = 0.192f * (1.0f + 0.9f * kRust);       /* 0.3 x 0.64 (the cone at 60) x rust's make-up */
    float bc1, bc2, bgn;      /* wind: bp~ 400 and 500 Hz, Q 2 */
    float bd1, bd2, bdg;
    BPCOEF(400.0f, 0.5f, bc1, bc2, bgn);
    BPCOEF(500.0f, 0.5f, bd1, bd2, bdg);
    float kc1, kc2, kcg;      /* sand crackle: bp~ 3200 Hz, Q 1.2 */
    BPCOEF(3200.0f, 0.83333333f, kc1, kc2, kcg);

    float blkSq = 0.0f;
    int bowlOn = (dBowl > 0.001f) ? 1 : 0;
    float liftG = mem->liftPrev, liftEnd = 1.0f - 0.75f * mem->lift;
    float liftStep = (liftEnd - liftG) * 0.0625f;
    mem->liftPrev = liftEnd;
    /* your playing goes into the strings mostly on the attacks (v0.12): 40% of
     * it while a note holds, up to 2.4x at the start of one - so the strings
     * get struck in time with you instead of swelling into a drone */
    float fg = mem->fgPrev, fgEnd = 0.35f * (0.4f + 2.0f * mem->att);
    float fgStep = (fgEnd - fg) * 0.0625f;
    mem->fgPrev = fgEnd;
    for (i = 0; i < SH_FRAMES; i++) {
        float a = eff[i], b = eff[i + SH_CH_B_OFFSET];
        float inm = 0.5f * (a + b);
        msIn += inm * inm;
        blkSq += inm * inm;
        inG += 0.00075f * (inGt - inG);                          /* ~30 ms */
        float X = inm * inG;
        msX += X * X;

        RNG_STEP(seed); float n1 = NOISE(seed);
        RNG_STEP(seed); float n2 = NOISE(seed);
        RNG_STEP(seed); float n3 = NOISE(seed);

        /* the pick (the strum) and the wind */
        pickLp = 0.0f;                                            /* (the noise pick is gone in v0.12) */
        float wiL = n2 + bc1 * wl1 + bc2 * wl2; wl2 = wl1; wl1 = wiL;
        float wiR = n3 + bd1 * wr1 + bd2 * wr2; wr2 = wr1; wr1 = wiR;
        float wL = bgn * wiL * wAmp, wR = bdg * wiR * wAmp;

        /* into the strings: through two 40 Hz high-passes. A guitar in the
         * strings' key makes them bloom 12-16 dB over the dry sound (a voice
         * into the Organelle rarely lines up like that), so your playing goes
         * in 9 dB lower than on the Organelle: in key they bloom about 4 dB
         * over your guitar, out of key they sit a little under it */
        fg += fgStep;
        float sx = (fg * X + 0.6f * (wL + wR)) * 0.5f * ringc;
        {
            float nw = sx + 0.99430f * h1w; float y1 = 0.99715f * (nw - h1w); h1w = nw;
            float nw2 = y1 + 0.99430f * h2w; sx = 0.99715f * (nw2 - h2w); h2w = nw2;
        }

        /* ---- the six strings ---- */
        float ysum = 0.0f, ylo = 0.0f;
        /* the harp's touch: which string (if any) gets it this sample, and how much */
        int hS = -1; float hV = 0.0f;
        if (stOn) {
            int k = (int)(stT * stIsp);
            float tl = stT - (float)k * stSp;
            if (k >= 0 && k < NS && tl < 0.0015f) {
                /* v0.16: a rounded touch (sin^2, same size as the old triangle)
                 * instead of a pointed one: the triangle's corners ticked, and
                 * when the notes came fast the ticks ran together into a crackle */
                float u = tl * 666.66667f, sq, uq = (u < 0.5f) ? 2.0f * u : 2.0f - 2.0f * u;
                SINQ(uq, sq);
                hS = stDn ? (NS - 1 - k) : k;
                hV = stA * sq * sq;
            }
        }
        {
            float base_f = (float)(swp + SLEN);
            int s;
            #pragma UNROLL(1)
            for (s = 0; s < NS; s++) {
                float *bf = sbuf + s * SLEN;
                float dd = mem->sD[s] * 128.0f * (1.0f + sTk * mem->sEnv[s]);
                if (dd < 3.0f) dd = 3.0f;
                float fi = base_f - dd;
                int ii = (int)fi;
                float fr = fi - (float)ii;
                float ya = bf[(uint32_t)(ii - 1) & SMASK];
                float yb = bf[(uint32_t)ii & SMASK];
                float yc = bf[(uint32_t)(ii + 1) & SMASK];
                float yd = bf[(uint32_t)(ii + 2) & SMASK];
                float cmb = yc - yb;
                float y = yb + fr * (cmb - 0.16666667f * (1.0f - fr)
                          * ((yd - ya - 3.0f * cmb) * fr + (yd + 2.0f * ya - 3.0f * yb)));
                {   /* v0.16: the DC blocker (3.5 Hz; scaled so it never adds gain anywhere) */
                    float e = y - dcl[s];
                    dcl[s] += 5.0e-4f * e;
                    y = 0.99975f * e;
                }
                float ay = y < 0.0f ? -y : y;
                mem->sEnv[s] += 8.5486e-4f * (ay - mem->sEnv[s]);   /* lop~ 6 */
                float lp = mem->sLp[s] + sW * (y - mem->sLp[s]);
                mem->sLp[s] = lp;
                float u1 = mem->a1x[s] - sAp * lp + sAp * mem->a1y[s];
                mem->a1x[s] = lp; mem->a1y[s] = u1;
                float u2 = mem->a2x[s] - sAp * u1 + sAp * mem->a2y[s];
                mem->a2x[s] = u1; mem->a2y[s] = u2;
                float w = sx + u2 * mem->sG[s];
                if (s == hS) w += hV;                             /* the harp's touch: one string at a time */
                if (bowlOn) {                                     /* the bowl: a soft ceiling, so it can sing forever */
                    if (w > 1.5f) w = 1.0f;
                    else if (w < -1.5f) w = -1.0f;
                    else w -= 0.14814815f * w * w * w;
                }
                if (!(w > -8.0f && w < 8.0f)) w = 0.0f;
                bf[swp] = w;
                ysum += y;
                if (s < 3) ylo += y;
            }
        }
        swp = (swp + 1u) & SMASK;
        stT += 2.2675737e-5f;                                       /* 1 / 44100 */
        ysum *= liftG; ylo *= liftG; liftG += liftStep;                          /* the bar's lift ducks them */

        /* ---- the cone and the body (hearing your guitar and the bridge) ---- */
        float cin = X * 0.6f + ysum * 1.5f;
        msC += cin * cin;
        float cone = 0.0f;
        {
            int k;
            #pragma UNROLL(1)
            for (k = 0; k < NCONE; k++) {
                float o = cin * 4.8828125e-4f + mem->cc1[k] * mem->cl1[k] + mem->cc2[k] * mem->cl2[k];
                mem->cl2[k] = mem->cl1[k]; mem->cl1[k] = o;     /* (its states are kept /2048) */
                cone += cgm[k] * o;
            }
            cone *= 2048.0f;
        }

        /* ---- the biscuit: it only buzzes past +-0.4, and (v0.14) eases into it
         * instead of hard-clipping - a hard edge read as digital static ---- */
        float rat;
        {
            float ax = X < 0.0f ? -X : X;
            float a0 = ax - 0.4f; if (a0 < 0.0f) a0 = 0.0f;
            float r = a0 * a0 * 6.0f; if (X < 0.0f) r = -r;
            if (r > 0.25f) r = 0.25f;
            if (r < -0.25f) r = -0.25f;
            float nw = r + 0.90028f * rh1; float y1 = 0.95014f * (nw - rh1); rh1 = nw;   /* hip~ 700, twice */
            float nw2 = y1 + 0.90028f * rh2; float y2 = 0.95014f * (nw2 - rh2); rh2 = nw2;
            rlp += 0.85486f * (y2 - rlp);                                               /* lop~ 6000 */
            rat = rlp * rattleAmt;
        }

        /* ---- the sand ---- */
        float sand;
        {
            float c = n1 - thr; if (c < 0.0f) c = 0.0f;
            float ki = c * 900.0f + kc1 * kb1 + kc2 * kb2; kb2 = kb1; kb1 = ki;
            float kx = kcg * ki;
            float nw = kx + 0.97863f * khp; float ky = 0.98931f * (nw - khp); khp = nw;  /* hip~ 150 */
            float hw = n2 + 0.64381f * hhp; float hy = 0.82191f * (hw - hhp); hhp = hw;  /* hip~ 2500 */
            sand = (ky * sandAmt + hy * hiss) * sGate;
        }

        /* ---- what the guitar sounds like (mono) ---- */
        float wet = rustm * (0.70710678f * ysum + 0.25f * (wL + wR))
                  + 0.3f * (0.48f * cone + rat + sand);

        /* ---- the canyon: three echoes and the long tail ---- */
        float cy;
        {
            float ci = 2.0f * wet;
            float nw = ci + 0.99430f * chp; ci = 0.99715f * (nw - chp) * canAmt; chp = nw;  /* hip~ 40 */
            float e1 = cbuf[(cwp - CT1) & CMASK];
            float e2 = cbuf[(cwp - CT2) & CMASK];
            float e3 = cbuf[(cwp - CT3) & CMASK];
            t1lp += 0.45592f * (e1 - t1lp);              /* lop~ 3200 */
            t2lp += 0.32770f * (e2 - t2lp);              /* lop~ 2300 */
            t3lp += 0.22796f * (e3 - t3lp);              /* lop~ 1600 */
            float cw = ci + 0.25f * t3lp;
            if (!(cw > -CAMAX && cw < CAMAX))
                cw = (cw > 0.0f) ? CAMAX : ((cw < 0.0f) ? -CAMAX : 0.0f);   /* NaN -> 0 */
            cbuf[cwp] = cw;
            cwp = (cwp + 1u) & CMASK;

            /* the tail: eight lines through a mixing matrix */
            float o[NV], S = 0.0f;
            float *L0 = vbuf, *L1 = L0 + VL0, *L2 = L1 + VL1, *L3 = L2 + VL2;
            float *L4 = L3 + VL3, *L5 = L4 + VL4, *L6 = L5 + VL5, *L7 = L6 + VL6;
            float r0 = L0[mem->vp[0]], r2 = L2[mem->vp[2]], r3 = L3[mem->vp[3]];
            float r4 = L4[mem->vp[4]], r5 = L5[mem->vp[5]], r6 = L6[mem->vp[6]], r7 = L7[mem->vp[7]];
            float r1;
            {
                float fi = (float)(mem->vp[1] + VL1) - vD1;
                int ii = (int)fi;
                float fr = fi - (float)ii;
                uint32_t j = (uint32_t)ii;
                if (j >= VL1) j -= VL1;
                uint32_t jm = (j == 0u) ? VL1 - 1u : j - 1u;
                uint32_t jp = (j + 1u >= VL1) ? j + 1u - VL1 : j + 1u;
                uint32_t jq = (jp + 1u >= VL1) ? jp + 1u - VL1 : jp + 1u;
                float ya = L1[jm], yb = L1[j], yc = L1[jp], yd = L1[jq];
                float cmb = yc - yb;
                r1 = yb + fr * (cmb - 0.16666667f * (1.0f - fr)
                     * ((yd - ya - 3.0f * cmb) * fr + (yd + 2.0f * ya - 3.0f * yb)));
            }
            mem->vlp[0] += 0.59843f * (r0 - mem->vlp[0]); o[0] = mem->vlp[0] * vg[0];
            mem->vlp[1] += 0.59843f * (r1 - mem->vlp[1]); o[1] = mem->vlp[1] * vg[1];
            mem->vlp[2] += 0.59843f * (r2 - mem->vlp[2]); o[2] = mem->vlp[2] * vg[2];
            mem->vlp[3] += 0.59843f * (r3 - mem->vlp[3]); o[3] = mem->vlp[3] * vg[3];
            mem->vlp[4] += 0.59843f * (r4 - mem->vlp[4]); o[4] = mem->vlp[4] * vg[4];
            mem->vlp[5] += 0.59843f * (r5 - mem->vlp[5]); o[5] = mem->vlp[5] * vg[5];
            mem->vlp[6] += 0.59843f * (r6 - mem->vlp[6]); o[6] = mem->vlp[6] * vg[6];
            mem->vlp[7] += 0.59843f * (r7 - mem->vlp[7]); o[7] = mem->vlp[7] * vg[7];
            S = o[0] + o[1] + o[2] + o[3] + o[4] + o[5] + o[6] + o[7];
            if (!(S > -32.0f && S < 32.0f)) {
                /* something in the tail went wrong: let it go quiet and start over */
                S = 0.0f;
                o[0] = 0.0f; o[1] = 0.0f; o[2] = 0.0f; o[3] = 0.0f;
                o[4] = 0.0f; o[5] = 0.0f; o[6] = 0.0f; o[7] = 0.0f;
            }
            float fb = -0.25f * S, vin = 0.5f * ci;
            if (!(vin > -8.0f && vin < 8.0f)) vin = 0.0f;
            L0[mem->vp[0]] = vin + o[0] + fb;
            L1[mem->vp[1]] = vin + o[1] + fb;
            L2[mem->vp[2]] = vin + o[2] + fb;
            L3[mem->vp[3]] = vin + o[3] + fb;
            L4[mem->vp[4]] = vin + o[4] + fb;
            L5[mem->vp[5]] = vin + o[5] + fb;
            L6[mem->vp[6]] = vin + o[6] + fb;
            L7[mem->vp[7]] = vin + o[7] + fb;
            if (++mem->vp[0] >= VL0) mem->vp[0] = 0u;
            if (++mem->vp[1] >= VL1) mem->vp[1] = 0u;
            if (++mem->vp[2] >= VL2) mem->vp[2] = 0u;
            if (++mem->vp[3] >= VL3) mem->vp[3] = 0u;
            if (++mem->vp[4] >= VL4) mem->vp[4] = 0u;
            if (++mem->vp[5] >= VL5) mem->vp[5] = 0u;
            if (++mem->vp[6] >= VL6) mem->vp[6] = 0u;
            if (++mem->vp[7] >= VL7) mem->vp[7] = 0u;
            cy = 0.5f * (0.42f * t1lp + 0.22f * t3lp + 0.3f * t2lp) + 0.0875f * S;
        }

        /* ---- the mix ---- */
        dgv += dStep; wgv += wStepM; lev += lStep;
        wlp += 0.72265f * ((wet + cy) - wlp);                     /* a one-pole near 9 kHz: the highs cut a little */
        float wv = wlp * wgv;
        msW += wv * wv;
        float nw = wv + 0.99886f * whp; float wh = 0.99943f * (nw - whp); whp = nw;   /* hip~ 8 */
        /* WIDTH (v0.16): the low strings to the left, the high ones to the right */
        float side = rustm * 0.70710678f * (2.0f * ylo - ysum) * wgv * wdv;
        wdv += wdStep;
        float oa = a * dgv + wh + side, ob = b * dgv + wh - side;
        /* a soft limit: straight up to 0.6, then rounding off to just under 1 */
        {
            float m = oa < 0.0f ? -oa : oa;
            if (m > 0.6f) {
                float u = (m - 0.6f) * 2.5641026f, tq, iq;
                if (u > 3.0f) tq = 1.0f;
                else { RECIP(27.0f + 9.0f * u * u, iq); tq = u * (27.0f + u * u) * iq; }
                float v = 0.6f + 0.39f * tq;
                oa = oa < 0.0f ? -v : v;
            }
            m = ob < 0.0f ? -ob : ob;
            if (m > 0.6f) {
                float u = (m - 0.6f) * 2.5641026f, tq, iq;
                if (u > 3.0f) tq = 1.0f;
                else { RECIP(27.0f + 9.0f * u * u, iq); tq = u * (27.0f + u * u) * iq; }
                float v = 0.6f + 0.39f * tq;
                ob = ob < 0.0f ? -v : v;
            }
        }
        /* on/off: the firmware's crossfade, each side keeps its own straight signal */
        oa = a * (1.0f - fade) + oa * lev * fade;
        ob = b * (1.0f - fade) + ob * lev * fade;
        if (!(oa > -8.0f && oa < 8.0f)) oa = 0.0f;
        if (!(ob > -8.0f && ob < 8.0f)) ob = 0.0f;
        eff[i] = oa;
        eff[i + SH_CH_B_OFFSET] = ob;
    }

    /* ===================== the pluck listener (v0.12) ===================== *
     * an attack - this block's level 6 dB over where it's been, and over
     * -50 dB - strums the strings: a light brush at -40 dB, a hard strum at
     * -6 dB and up; then at least 70 ms before the next */
    {
        float e = blkSq * 0.0625f;                                 /* mean square, this block */
        if (!(e >= 0.0f)) e = 0.0f;
        if (e > 4.0f) e = 4.0f;
        float f = mem->onF + 0.17f * (e - mem->onF);               /* ~2 ms */
        float sl = mem->onS + 0.003f * (f - mem->onS);             /* ~120 ms */
        float hold = mem->onHold * 64.0f - 1.0f;
        if (hold < 0.0f) hold = 0.0f;
        if (f > 4.0f * sl && f > 1.0e-5f && hold <= 0.0f) {
            float l2, st;
            LOG2(f, l2);
            st = (3.0103f * l2 + 40.0f) * 0.029411765f;            /* (dB + 40) / 34 */
            if (st < 0.0f) st = 0.0f;
            if (st > 1.0f) st = 1.0f;
            mem->strumA = PLUCK_A * (0.25f + 0.75f * st);
            mem->strumSp = 0.028f - 0.012f * st;                    /* harder = quicker */
            mem->strumDir = 1.0f - mem->strumDir;                  /* up, then down */
            mem->strumT = 0.0f;
            hold = 190.0f;
        }
        /* how far into an attack: the fast level over the slow, 0 dB .. 12 dB -> 0 .. 1,
         * straight up, back down over ~40 ms */
        {
            float lf, ls, at;
            LOG2(f + 1.0e-12f, lf);
            LOG2(sl + 1.0e-12f, ls);
            at = (lf - ls) * 0.25085833f;                          /* 3.0103 dB per unit / 12 dB */
            if (!(f > 1.0e-6f)) at = 0.0f;
            if (at < 0.0f) at = 0.0f;
            if (at > 1.0f) at = 1.0f;
            float av = mem->att * 0.991f;
            mem->att = (at > av) ? at : av;
        }
        mem->onF = f; mem->onS = sl; mem->onHold = hold * 0.015625f;
    }

    /* ======================= the slow listeners ======================= */
    mem->nIn += SH_FRAMES;
    if (mem->nIn >= 512) {
        /* the input: anything over about -20 dB is held back 3:1 (at most 24 dB) */
        float db, l2;
        LOG2(msIn * 1.953125e-3f + 1.0e-20f, l2);                  /* mean square over 512 */
        db = 100.0f + 3.0103f * l2;
        float gdb = (80.0f + (db - 80.0f) * 0.33333333f) - db;
        if (gdb > 0.0f) gdb = 0.0f;
        if (gdb < -24.0f) gdb = -24.0f;
        EXP2(gdb * 0.16609640f, inGt);                             /* 10^(dB/20) */
        msIn = 0.0f; mem->nIn = 0;
    }
    mem->nEnv += SH_FRAMES;
    if (mem->nEnv >= 1024) {
        float l2, db;
        /* the sand: louder playing kicks it up */
        LOG2(msX * 9.765625e-4f + 1.0e-20f, l2);
        db = 100.0f + 3.0103f * l2;
        float s = (db - 75.0f) * 0.055555556f;
        if (s < 0.0f) s = 0.0f;
        if (s > 1.0f) s = 1.0f;
        float thrT = 1.0f - (0.00015f + 0.0025f * s) * sandAmt;
        mem->thrStep = (thrT - thr) * 7.2568940e-3f; mem->thrLeft = 138;   /* 50 ms */
        float hissT = sandAmt * (0.004f + 0.02f * s);
        mem->hissStep = (hissT - hiss) * 6.0474710e-3f; mem->hissLeft = 165; /* 60 ms */
        /* the cone: how hard it's driven */
        LOG2(msC * 9.765625e-4f + 1.0e-20f, l2);
        mem->coneDb = (100.0f + 3.0103f * l2) * 0.03125f;
        /* the guard: if the guitar stays very loud it's pulled down fast, and
         * if that's not enough a hand comes down on the strings; it creeps
         * back, up to a ceiling that drops each time and recovers slowly */
        LOG2(msW * 9.765625e-4f + 1.0e-20f, l2);
        db = 100.0f + 3.0103f * l2;
        float avg = 0.93f * mem->gAvg * 32.0f + 0.07f * db;   /* (kept /32) */
        float g = mem->guard, ceil = mem->gCeil;
        /* v0.15: the guard is a plain compressor now: over 92 it pulls the
         * strings' side down to 92 (quickly), and lets go again over about a
         * second. The old one ratcheted a ceiling down every time it tripped and
         * took a minute to recover: up the neck, where the strings bloom much
         * harder, it kept tripping and the sound "starved" */
        {
            float gt = 1.0f;
            if (avg > 92.0f) EXP2((92.0f - avg) * 0.16609640f, gt);   /* 10^(dB/20) */
            if (gt < 0.03f) gt = 0.03f;
            if (gt < g) g += 0.5f * (gt - g);
            else { g += 0.02f; if (g > gt) g = gt; }
            ceil = 1.0f;
        }
        mem->gAvg = avg * 0.03125f; mem->guard = g; mem->gCeil = ceil;
        float dmp = 1.0f - 0.04f * (1.0f - 5.0f * g > 0.0f ? 1.0f - 5.0f * g : 0.0f);   /* a hand on the strings only when it's pulled down past -14 dB */
        mem->dampT = dmp;
        msX = 0.0f; msC = 0.0f; msW = 0.0f; mem->nEnv = 0;
    }
    mem->damp += 0.012f * (mem->dampT - mem->damp);                /* ~30 ms */

    /* ---- write back ---- */
    mem->seedLo = seed & 0xFFFFu; mem->seedHi = seed >> 16; mem->inG = inG; mem->inGt = inGt;
    mem->msIn = msIn * 6.1035156e-5f; mem->msX = msX * 6.1035156e-5f; mem->msC = msC * 6.1035156e-5f; mem->msW = msW * 6.1035156e-5f;
    mem->h1w = h1w * 0.015625f; mem->h2w = h2w * 0.015625f; mem->pickLp = pickLp;
    mem->wl1 = wl1 * 0.015625f; mem->wl2 = wl2 * 0.015625f; mem->wr1 = wr1 * 0.015625f; mem->wr2 = wr2 * 0.015625f;
    mem->rh1 = rh1; mem->rh2 = rh2; mem->rlp = rlp;
    mem->thr = thr; mem->hiss = hiss;
    mem->kb1 = kb1; mem->kb2 = kb2; mem->khp = khp; mem->hhp = hhp;
    mem->chp = chp * 0.015625f; mem->t1lp = t1lp; mem->t2lp = t2lp; mem->t3lp = t3lp;
    mem->whp = whp * 0.015625f; mem->wlp = wlp; mem->swp = swp; mem->cwp = cwp;
    {
        int k;
        #pragma UNROLL(1)
        for (k = 0; k < NS; k++) mem->dcm[k] = (dcl[k] > -8.0f && dcl[k] < 8.0f) ? dcl[k] : 0.0f;
    }
    /* anything that ran away is put back to rest */
    if (!(mem->wl1 > -156.25f && mem->wl1 < 156.25f && mem->wr1 > -156.25f && mem->wr1 < 156.25f)) {   /* +-1e4, /64 */
        mem->wl1 = 0.0f; mem->wl2 = 0.0f; mem->wr1 = 0.0f; mem->wr2 = 0.0f;
    }
    if (!(mem->kb1 > -1.0e5f && mem->kb1 < 1.0e5f)) { mem->kb1 = 0.0f; mem->kb2 = 0.0f; }
    {
        int k;
        #pragma UNROLL(1)
        for (k = 0; k < NCONE; k++)
            if (!(mem->cl1[k] > -4.8828125f && mem->cl1[k] < 4.8828125f)) { mem->cl1[k] = 0.0f; mem->cl2[k] = 0.0f; }   /* +-1e4, /2048 */
        #pragma UNROLL(1)
        for (k = 0; k < NV; k++)
            if (!(mem->vlp[k] > -8.0f && mem->vlp[k] < 8.0f)) mem->vlp[k] = 0.0f;
    }
    mem->blk++;
}
