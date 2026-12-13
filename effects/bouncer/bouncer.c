/* effects/bouncer/bouncer.c - GerbilHamsterRecords BOUNCER
 *
 * The first thing in the chain, for a guitar or a synth. Everything that
 * comes in gets checked at the door:
 *   INPUT    how hard you hit it, -24 .. +24 dB (24 = no change)
 *   GRIP     a heavy, smooth, bluesy compressor: 0 barely .. 100 slammed
 *   LEVEL    output (stock VOL curve, 80 = unity)
 *   SNAP     how much pick attack gets in first: 0.2 .. 24 ms
 *   BLEND    squeezed against straight (parallel compression)
 *   LOW      +-12 dB shelf around 140 Hz
 *   HIGH     +-12 dB shelf around 2.8 kHz
 *   HUSH     the noise gate: where it closes, 0 off .. 100 at -24 dBFS
 *
 * v0.30: the HUSH knob. Squeezing lifts the noise between notes (about 9 dB
 * at the defaults), and with a noisy keyboard or a drive in the chain the
 * fixed -62 dBFS hush of v0.20 never closed (heard on the pedal, 13 Dec
 * 2026). HUSH sets where it closes; 60 sits just above a cheap synth's noise.
 *
 * v0.20: a plain stompbox now. ON is the squeeze and the EQ, OFF is bypass
 * (the firmware's crossfade, mixed exactly, so it's click-free). v0.10 read
 * the footswitch as a door and meant the squeeze to stay on with the effect
 * OFF, but the MS-50G+ skips an effect completely while it's off (heard on
 * the pedal, 13 Dec 2026). The door is its own effect now: THE DOOR. Put it
 * after BOUNCER and stomp that one.
 *
 * The compressor: a peak detector on the trimmed input, a soft-knee gain
 * computer (threshold -8 .. -42 dBFS, ratio 1.5:1 .. 15.5:1 together on the
 * GRIP knob), and two release stages like an optical compressor: a quick
 * one (70 ms) and a slow memory (1.5 s) that builds up the longer it's been
 * squeezing, so a held note blooms instead of pumping. The detector reads the
 * whole 16-sample block before any of it goes out (it's already there), so a
 * pick attack is seen as it arrives, not a block late. Makeup gain keeps a
 * -12 dBFS note coming out at -12 dBFS whatever GRIP is. Below the HUSH
 * level (and 6 dB higher at full GRIP) an expander pulls the noise back down,
 * 2.5:1 .. 3.5:1, up to 40 dB, because heavy squeezing brings hum up. The gain is worked out once a block
 * (16 samples) and slid across the block. A soft ceiling at the end: nothing
 * gets past about -1 dBFS without being rounded off.
 *
 * Honest limit: if a synth is so hot that the pedal's input converter clips,
 * that happens before any effect runs. INPUT can't undo it; turn the synth
 * down (or pad it) for that.
 *
 * Mono, like the others: both outputs get the same (in bypass each keeps its own).
 *
 * Built on the Stomphacks clean-room pipeline (MIT, Thomas Hammer). Kernel
 * rules (docs/building-effects.md): no calls, no divides, no math library,
 * no statics, no constant tables; guard prologue and output clamp mandatory.
 *
 * Copyright (c) 2026 GerbilHamsterRecords. MIT license.
 */

#include <stdint.h>
#include "sh_params.h"

#define FS          44100.0f
#define BLOCK_S     3.6281179e-4f      /* 16 / 44100 */
#define DB_PER_OCT  6.0205999f         /* dB per factor of 2 */
#define OCT_PER_DB  0.16609640f        /* 1 / 6.0206 */

typedef union { float f; uint32_t u; } fbits;

/* 2^x for -30 < x < 30 */
#define EXP2(x, out) do { float x_ = (x); int i_ = (int)x_; \
        if ((float)i_ > x_) i_ -= 1; \
        float f_ = x_ - (float)i_; \
        float p_ = 1.0f + f_ * (0.69583356f + f_ * (0.22606716f + f_ * 0.078024521f)); \
        fbits b_; b_.u = (uint32_t)(i_ + 127) << 23; (out) = p_ * b_.f; \
    } while (0)

/* log2(x) for positive normal x (about 1e-4 off) */
#define LOG2(x, out) do { fbits b_; b_.f = (x); \
        int e_ = (int)((b_.u >> 23) & 255u) - 127; \
        b_.u = (b_.u & 0x007FFFFFu) | 0x3F800000u; float m_ = b_.f; \
        (out) = (float)e_ - 1.7417939f + m_ * (2.8212026f + m_ * (-1.4699568f \
                + m_ * (0.44717955f - 0.056570851f * m_))); \
    } while (0)

/* 1/x for positive normal x */
#define RECIP(x, out) do { float xr_ = (x); fbits b_; b_.f = xr_; \
        b_.u = 0x7EF311C3u - b_.u; float r_ = b_.f; \
        r_ = r_ * (2.0f - xr_ * r_); r_ = r_ * (2.0f - xr_ * r_); \
        r_ = r_ * (2.0f - xr_ * r_); (out) = r_; } while (0)

/* 1 - exp(-w), 0 <= w <= 1.3 */
#define ONEPOLE(w, out) do { float w_ = (w); if (w_ > 1.3f) w_ = 1.3f; if (w_ < 0.0f) w_ = 0.0f; \
        (out) = w_ * (1.0f - w_ * (0.5f - w_ * (0.16666667f - w_ * \
                (0.041666667f - w_ * 0.0083333333f)))); } while (0)

typedef struct {
    float kIn, kSq, kSnap, kBlend;     /* smoothed knobs */
    float kBass, kTreb, kHush, spare5;
    float gIn, lev;                    /* per-sample glides */
    float env;                         /* the detector */
    float grF, grS, grE;               /* fast release, slow memory, the hush (dB) */
    float g;                           /* the gain right now (linear) */
    float lpB, lpT;                    /* the shelves */
    float spare6, spare7;
    float spare8;
    float gB, gT;                      /* shelf gains */
    float spare9;
    float spare10;
    float spare1, spare2;
    float alive;                       /* 1 once started; 0 right after init */
    float spare3;
} BouncerState;   /* 28 words = 112 bytes; the init guard lives in word 28 */

typedef char bouncer_state_size_check[(sizeof(BouncerState) == SH_STATE_BYTES) ? 1 : -1];

void SH_AUDIO_FN(void **instance, void **ctx)
{
    const float *coef = (const float *)instance[1];
    float *eff        = (float *)ctx[1];
    BouncerState *st  = (BouncerState *)instance[2];
    int i;

    /* ---- mandatory guard prologue -------------------------------------- */
    unsigned ok = 1;
#ifdef SH_STATE_GUARD
    if (((const uint32_t *)instance[2])[SH_STATE_GUARD_WORD] != SH_STATE_GUARD)
        ok = 0;
#endif
    float fade   = coef[SH_COEFF_BYPASS];
    float tIn    = coef[SH_PARAM_INPUT];
    float tSq    = coef[SH_PARAM_GRIP];
    float tLev   = coef[SH_PARAM_LEVEL];
    float tSnap  = coef[SH_PARAM_SNAP];
    float tBlend = coef[SH_PARAM_BLEND];
    float tBass  = coef[SH_PARAM_LOW];
    float tTreb  = coef[SH_PARAM_HIGH];
    float tHush  = coef[SH_PARAM_HUSH];
    if (!(fade   >= 0.0f && fade   <= 1.0f))   ok = 0;
    if (!(tIn    >= 0.0f && tIn    <= 1.001f)) ok = 0;
    if (!(tSq    >= 0.0f && tSq    <= 1.001f)) ok = 0;
    if (!(tLev   >= 0.0f && tLev   <= 1.6f))   ok = 0;
    if (!(tSnap  >= 0.0f && tSnap  <= 1.001f)) ok = 0;
    if (!(tBlend >= 0.0f && tBlend <= 1.001f)) ok = 0;
    if (!(tBass  >= 0.0f && tBass  <= 1.001f)) ok = 0;
    if (!(tTreb  >= 0.0f && tTreb  <= 1.001f)) ok = 0;
    if (!(tHush  >= 0.0f && tHush  <= 1.001f)) ok = 0;

    if (!ok) {
        for (i = 0; i < SH_FRAMES; i++) {
            eff[i]                  = 0.0f;
            eff[i + SH_CH_B_OFFSET] = 0.0f;
        }
        return;
    }

    /* ---- self-heal ------------------------------------------------------- */
    {
        float chk = st->kIn + st->kSq + st->kSnap + st->kBlend + st->kBass + st->kTreb
                  + st->kHush + st->gIn + st->lev + st->env + st->grF
                  + st->grS + st->grE + st->g + st->lpB + st->lpT
                  + st->gB + st->gT;
        if (!(chk > -1.0e6f && chk < 1.0e6f)) st->alive = 0.0f;
        if (!(st->g >= 0.0f && st->g <= 64.0f)) st->alive = 0.0f;
        if (!(st->grF >= 0.0f && st->grF <= 80.0f)) st->alive = 0.0f;
        if (!(st->grS >= 0.0f && st->grS <= 80.0f)) st->alive = 0.0f;
        if (!(st->grE >= 0.0f && st->grE <= 40.0f)) st->alive = 0.0f;
        if (!(st->env >= 0.0f && st->env <= 64.0f)) st->alive = 0.0f;
    }
    if (st->alive != 1.0f) {
        st->alive = 1.0f;
        st->kIn = tIn; st->kSq = tSq; st->kSnap = tSnap; st->kBlend = tBlend;
        st->kBass = tBass; st->kTreb = tTreb; st->kHush = tHush; st->spare5 = 0.0f;
        st->gIn = 1.0f; st->lev = tLev;
        st->env = 0.0f; st->grF = 0.0f; st->grS = 0.0f; st->grE = 0.0f; st->g = 1.0f;
        st->lpB = 0.0f; st->lpT = 0.0f; st->spare6 = 0.0f; st->spare7 = 0.0f;
        st->spare8 = 0.0f; st->gB = 1.0f; st->gT = 1.0f; st->spare9 = 0.0f; st->spare10 = 0.0f;
        st->spare1 = 0.0f; st->spare2 = 0.0f; st->spare3 = 0.0f;
    }

    /* ---- control rate ---------------------------------------------------- */
    const float KA = 0.05f;
    float kIn    = st->kIn    + KA * (tIn    - st->kIn);
    float kSq    = st->kSq    + KA * (tSq    - st->kSq);
    float kSnap  = st->kSnap  + KA * (tSnap  - st->kSnap);
    float kBlend = st->kBlend + KA * (tBlend - st->kBlend);
    float kBass  = st->kBass  + KA * (tBass  - st->kBass);
    float kTreb  = st->kTreb  + KA * (tTreb  - st->kTreb);
    float kHush  = st->kHush  + KA * (tHush  - st->kHush);

    /* INPUT: -24 .. +24 dB */
    float gInT;
    EXP2((kIn * 48.0f - 24.0f) * OCT_PER_DB, gInT);

    /* GRIP: threshold, ratio, makeup */
    float thr = -8.0f - 34.0f * kSq;
    float ratio = 1.5f + 14.0f * kSq * kSq;
    float invR;
    RECIP(ratio, invR);
    float slope = 1.0f - invR;
    const float KNEE = 8.0f, HK = 4.0f, INV2K = 0.0625f;   /* 1 / (2 * knee) */
    float mk = slope * (-12.0f - thr);                       /* -12 dBFS in, -12 dBFS out */
    if (mk < 0.0f) mk = 0.0f;
    if (mk > 28.0f) mk = 28.0f;

    /* the detector, once a block, and it looks at this whole block first (the
     * block is already here, so that's 16 samples of look-ahead for free): the
     * loudest sample in it, against the last level decaying (~9 ms) */
    float env = st->env;
    {
        float pk = 0.0f, gq = st->gIn;
        #pragma UNROLL(1)
        for (i = 0; i < SH_FRAMES; i++) {
            float v = 0.5f * (eff[i] + eff[i + SH_CH_B_OFFSET]);
            if (v < 0.0f) v = -v;
            if (v > pk) pk = v;
        }
        pk *= gq > gInT ? gq : gInT;
        env *= 0.96f;                                   /* 0.99745 ^ 16 */
        if (pk > env) env = pk;
    }
    float lvl;
    LOG2(env + 1.0e-9f, lvl);
    lvl *= DB_PER_OCT;

    /* the gain computer (soft knee) */
    float over = lvl - thr, grT;
    if (over <= -HK) grT = 0.0f;
    else if (over < HK) { float q = over + HK; grT = slope * q * q * INV2K; }
    else grT = slope * over;
    (void)KNEE;

    /* SNAP: attack 0.2 .. 24 ms; quick release 70 ms; the slow memory 250 ms in, 1.5 s out */
    float atkS;
    EXP2(6.9f * kSnap, atkS);
    atkS *= 0.0002f;
    float invAtk;
    RECIP(atkS, invAtk);
    float aA, aRf, aSa, aSr;
    ONEPOLE(BLOCK_S * invAtk, aA);
    ONEPOLE(BLOCK_S * 14.285714f, aRf);    /* 1 / 0.07 s */
    ONEPOLE(BLOCK_S * 4.0f, aSa);          /* 1 / 0.25 s */
    ONEPOLE(BLOCK_S * 0.6666667f, aSr);    /* 1 / 1.5 s */

    float grF = st->grF, grS = st->grS, grE = st->grE;
    grF += (grT > grF ? aA : aRf) * (grT - grF);
    float sT = 0.6f * grT;
    grS += (sT > grS ? aSa : aSr) * (sT - grS);
    float gr = grF > grS ? grF : grS;

    /* the hush: an expander below HUSH (-84 + 60 dB x the knob, so 60 = -48
     * dBFS; 6 dB higher and steeper at full GRIP: more squeeze lifts more
     * hiss). HUSH 0 is off. */
    float eT = 0.0f;
    if (tHush > 0.005f) {
        eT = (2.5f + kSq) * (-84.0f + 60.0f * kHush + 6.0f * kSq - lvl);
        if (eT < 0.0f) eT = 0.0f;
        if (eT > 40.0f) eT = 40.0f;
    }
    {
        float aEo, aEc;
        ONEPOLE(BLOCK_S * 400.0f, aEo);    /* opens in 2.5 ms */
        ONEPOLE(BLOCK_S * 6.6666667f, aEc); /* closes over 150 ms */
        grE += (eT < grE ? aEo : aEc) * (eT - grE);
    }

    /* the gain for the end of this block: squeeze, makeup, hush */
    float gT;
    EXP2((mk - gr - grE) * OCT_PER_DB, gT);
    float g = st->g;
    float dg = (gT - g) * 0.0625f;         /* slid across the 16 samples */

    /* LOW and HIGH: one-pole shelves, +-12 dB */
    float gBT, gTT;
    EXP2((kBass * 24.0f - 12.0f) * OCT_PER_DB, gBT);
    EXP2((kTreb * 24.0f - 12.0f) * OCT_PER_DB, gTT);
    float gB = st->gB + 0.1f * (gBT - st->gB);
    float gTr = st->gT + 0.1f * (gTT - st->gT);
    float cB, cT;
    ONEPOLE(0.019948968f, cB);             /* 2 pi 140 / 44100 */
    ONEPOLE(0.39897936f, cT);              /* 2 pi 2800 / 44100 */

    /* the footswitch: the firmware's crossfade, 0 (bypass) .. 1 (on) */
    float wet = fade, keep = 1.0f - fade;

    float blend = kBlend, dry = 1.0f - kBlend;

    /* ---- per sample ------------------------------------------------------ */
    float gIn = st->gIn, lev = st->lev;
    float lpB = st->lpB, lpT = st->lpT;
    for (i = 0; i < SH_FRAMES; i++) {
        float a = eff[i];
        float b = eff[i + SH_CH_B_OFFSET];
        float x = 0.5f * (a + b);

        /* at the door: INPUT */
        gIn += 0.003f * (gInT - gIn);
        x *= gIn;

        /* the squeeze, and the straight signal back in */
        g += dg;
        float y = x * (blend * g + dry);

        /* the EQ */
        lpB += cB * (y - lpB);
        y += (gB - 1.0f) * lpB;
        lpT += cT * (y - lpT);
        y += (gTr - 1.0f) * (y - lpT);

        /* level, and the soft ceiling: rounds off anything past 0.7 toward 1.0 */
        lev += 0.002f * (tLev - lev);
        float o = y * lev;
        float ao = o < 0.0f ? -o : o;
        if (ao > 0.7f) {
            float u = (ao - 0.7f) * 3.3333333f, r;
            RECIP(1.0f + u, r);
            float c = 0.7f + 0.3f * u * r;
            o = o < 0.0f ? -c : c;
        }

        /* on/off: the crossfade, each side keeps its own straight signal */
        float oa = keep * a + wet * o;
        float ob = keep * b + wet * o;

        /* mandatory output clamp */
        if (!(oa > -8.0f && oa < 8.0f)) oa = 0.0f;
        if (!(ob > -8.0f && ob < 8.0f)) ob = 0.0f;
        eff[i]                  = oa;
        eff[i + SH_CH_B_OFFSET] = ob;
    }
    if (!(lpB > -8.0f && lpB < 8.0f)) lpB = 0.0f;
    if (!(lpT > -8.0f && lpT < 8.0f)) lpT = 0.0f;
    if (!(env >= 0.0f && env < 64.0f)) env = 0.0f;
    if (!(g >= 0.0f && g < 64.0f)) g = 1.0f;

    /* ---- store ----------------------------------------------------------- */
    st->kIn = kIn; st->kSq = kSq; st->kSnap = kSnap; st->kBlend = kBlend;
    st->kBass = kBass; st->kTreb = kTreb; st->kHush = kHush;
    st->gIn = gIn; st->lev = lev; st->env = env;
    st->grF = grF; st->grS = grS; st->grE = grE; st->g = g;
    st->lpB = lpB; st->lpT = lpT;
    st->gB = gB; st->gT = gTr;
}
