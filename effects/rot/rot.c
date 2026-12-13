/* effects/rot/rot.c - GerbilHamsterRecords ROT
 *
 * Every note starts fresh and goes stale the longer you hold it.
 *   ROT    how rotten a held note gets once it has gone stale
 *   SHELF  shelf life: how long a held note stays fresh (a blink to ~15 s)
 *   MOLD   fuzz and an unsteady clock growing on the rot
 *   TONE   how dark it is; the highs are always a little soft
 *   MIX, LEVEL
 *
 * What "stale" means here: a rotten copy of the note - crushed into few
 * steps, at a low sample rate, dark, with mold - fades in over the fresh one
 * as the note ages. The rotten copy is FIXED (set by the knobs), so nothing
 * sweeps or whooshes as it rots: it just fades in. The crush steps are scaled
 * to the note's own level, so a fading chord gets grainier but never chokes
 * into silence - degradation never swallows a note. A new note (or a rest)
 * brings it back fresh, though not always completely. It doesn't rot evenly.
 * Mono, like PARTY LINE: both outputs get the same signal.
 *
 * Built on the Stomphacks clean-room pipeline (MIT, Thomas Hammer). Kernel
 * rules (docs/building-effects.md): no calls, no divides, no math library,
 * no statics; guard prologue and output clamp are mandatory.
 *
 * Copyright (c) 2026 GerbilHamsterRecords. MIT license.
 */

#include <stdint.h>
#include "sh_params.h"

#define BLOCK_S       3.6281179e-4f   /* 16 / 44100 */
#define BLOCKS_PER_S  2756.25f

typedef union { float f; uint32_t u; } fbits;

/* 2^x for -30 < x < 30: integer part into the exponent, fraction by a cubic
 * (error ~1e-4) */
#define EXP2(x, out) do { float x_ = (x); int i_ = (int)x_; \
        if ((float)i_ > x_) i_ -= 1; \
        float f_ = x_ - (float)i_; \
        float p_ = 1.0f + f_ * (0.69583356f + f_ * (0.22606716f + f_ * 0.078024521f)); \
        fbits b_; b_.u = (uint32_t)(i_ + 127) << 23; (out) = p_ * b_.f; \
    } while (0)

/* 1/x for positive normal x: bit-trick guess + three Newton steps */
#define RECIP(x, out) do { float xr_ = (x); fbits b_; b_.f = xr_; \
        b_.u = 0x7EF311C3u - b_.u; float r_ = b_.f; \
        r_ = r_ * (2.0f - xr_ * r_); r_ = r_ * (2.0f - xr_ * r_); \
        r_ = r_ * (2.0f - xr_ * r_); (out) = r_; } while (0)

/* 1 - exp(-w), 0 <= w <= 1.3: the one-pole low-pass coefficient */
#define ONEPOLE(w, out) do { float w_ = (w); \
        (out) = w_ * (1.0f - w_ * (0.5f - w_ * (0.16666667f - w_ * \
                (0.041666667f - w_ * 0.0083333333f)))); } while (0)

#define RNG_STEP(r) ((r) = (r) * 1664525u + 1013904223u)
#define RNG_BI(r)   ((float)(int32_t)(r) * 4.6566129e-10f)

typedef struct {
    float kRot, kShelf, kMold, kTone, kMix, kLev;   /* smoothed knobs */
    float envF, envS, onsetT, quiet;  /* fast/slow level, onset hold-off, rest timer */
    float age, r, wob;                /* how stale (0..1), rot faded in, unevenness */
    float f1, f2;                     /* the fresh note's tone */
    float p1, p2;                     /* rotten copy: anti-alias before the clock */
    float ph, hold, incj;             /* rotten copy: the low sample clock */
    float l1, l2, l3;                 /* rotten copy: the darkening */
    float mlp;                        /* mold is a dark fuzz, not hiss */
    float lvF, lvM, ag;               /* level match: fresh, blend, its gain */
    float envq;                       /* the note's level, for the crush steps */
    float alive;                      /* 1 once started; 0 right after init */
    uint32_t rng;
} RotState;   /* 30 words = 120 bytes; the init guard lives in word 30 */

typedef char rot_state_size_check[(sizeof(RotState) == SH_STATE_BYTES) ? 1 : -1];

void SH_AUDIO_FN(void **instance, void **ctx)
{
    const float *coef = (const float *)instance[1];
    float *eff        = (float *)ctx[1];
    RotState *st      = (RotState *)instance[2];
    int i;

    /* ---- mandatory guard prologue (see effects/gain/gain.c) ------------
     * Read every coefficient ONCE into a local, check the locals, and use
     * only the locals below. Anything not sane: write silence. */
    unsigned ok = 1;
#ifdef SH_STATE_GUARD
    if (((const uint32_t *)instance[2])[SH_STATE_GUARD_WORD] != SH_STATE_GUARD)
        ok = 0;
#endif
    float fade   = coef[SH_COEFF_BYPASS];
    float tRot   = coef[SH_PARAM_ROT];
    float tShelf = coef[SH_PARAM_SHELF];
    float tMold  = coef[SH_PARAM_MOLD];
    float tTone  = coef[SH_PARAM_TONE];
    float tMix   = coef[SH_PARAM_MIX];
    float tLev   = coef[SH_PARAM_LEVEL];
    if (!(fade   >= 0.0f && fade   <= 1.0f))   ok = 0;
    if (!(tRot   >= 0.0f && tRot   <= 1.001f)) ok = 0;
    if (!(tShelf >= 0.0f && tShelf <= 1.001f)) ok = 0;
    if (!(tMold  >= 0.0f && tMold  <= 1.001f)) ok = 0;
    if (!(tTone  >= 0.0f && tTone  <= 1.001f)) ok = 0;
    if (!(tMix   >= 0.0f && tMix   <= 1.001f)) ok = 0;
    if (!(tLev   >= 0.0f && tLev   <= 1.6f))   ok = 0;

    if (!ok) {
        for (i = 0; i < SH_FRAMES; i++) {
            eff[i]                  = 0.0f;
            eff[i + SH_CH_B_OFFSET] = 0.0f;
        }
        return;
    }

    /* ---- self-heal: anything gone wild resets the moving parts ---------- */
    {
        float chk = st->envF + st->envS + st->age + st->r + st->wob + st->ph
                  + st->hold + st->incj + st->l1 + st->l2 + st->l3 + st->envq
                  + st->onsetT + st->quiet + st->mlp
                  + st->f1 + st->f2 + st->p1 + st->p2
                  + st->lvF + st->lvM + st->ag;
        if (!(chk > -1.0e6f && chk < 1.0e6f)) st->alive = 0.0f;
    }

    /* ---- fresh after init: snap the knobs, start clean ------------------ */
    if (st->alive != 1.0f) {
        st->alive = 1.0f;
        st->kRot = tRot; st->kShelf = tShelf; st->kMold = tMold;
        st->kTone = tTone; st->kMix = tMix; st->kLev = tLev;
        st->envF = st->envS = st->onsetT = st->quiet = 0.0f;
        st->age = st->r = st->wob = 0.0f;
        st->ph = st->hold = 0.0f; st->incj = 1.0f;
        st->l1 = st->l2 = st->l3 = 0.0f;
        st->f1 = st->f2 = st->p1 = st->p2 = 0.0f;
        st->lvF = st->lvM = 0.0f; st->ag = 1.0f;
        st->mlp = 0.0f;
        st->envq = 0.002f;
    }

    uint32_t rnd = st->rng;

    /* ---- control rate (once per 16-sample block) ------------------------ */
    const float KA = 0.03f;                       /* knob glide, ~12 ms */
    float kRot   = st->kRot   + 0.008f * (tRot - st->kRot);  /* ~45 ms: eases */
    float kShelf = st->kShelf + KA * (tShelf - st->kShelf);
    float kMold  = st->kMold  + KA * (tMold  - st->kMold);
    float kTone  = st->kTone  + KA * (tTone  - st->kTone);
    float mix0   = st->kMix;
    float mix1   = mix0 + KA * (tMix - mix0);
    float dmix   = (mix1 - mix0) * 0.0625f;
    float lev    = st->kLev;

    /* this block's loudest moment */
    float pk = 0.0f;
    for (i = 0; i < SH_FRAMES; i++) {
        float x = 0.5f * (eff[i] + eff[i + SH_CH_B_OFFSET]);
        if (x < 0.0f) x = -x;
        if (x > pk) pk = x;
    }

    /* how you're playing: a new note, a held note, or a rest */
    float envF = st->envF, envS = st->envS;
    if (pk > envF) envF = pk; else envF *= 0.996f;          /* holds ~90 ms */
    envS += ((envF > envS) ? 0.003f : 0.004f) * (envF - envS); /* follows the held level */
    float age = st->age, onsetT = st->onsetT - 1.0f, quiet = st->quiet;
    if (envF > 2.0f * envS + 0.006f && onsetT <= 0.0f) {    /* a clear new note */
        age *= 0.2f;                              /* fresh again, mostly */
        onsetT = 0.08f * BLOCKS_PER_S;
    }
    if (envF < 0.003f) {                          /* resting restocks the shelf */
        quiet += 1.0f;
        if (quiet > 0.4f * BLOCKS_PER_S) age = 0.0f;
    } else {
        quiet = 0.0f;
    }
    if (onsetT < -1.0f) onsetT = -1.0f;
    if (quiet > 1.0e6f) quiet = 1.0e6f;

    /* going stale: shelf life from 0.4 s (SHELF 0) to 15 s (SHELF 100) */
    float rate;
    EXP2(-5.23f * kShelf, rate);
    age += 2.5f * rate * BLOCK_S;
    if (age > 1.0f) age = 1.0f;

    /* it doesn't rot evenly */
    RNG_STEP(rnd);
    float wob = st->wob * 0.9993f + 0.01f * RNG_BI(rnd);
    float sm  = age * age * (3.0f - 2.0f * age);
    float rt  = sm * (1.0f + 0.25f * wob);        /* how far the rot has faded in */
    if (rt < 0.0f) rt = 0.0f;
    if (rt > 1.0f) rt = 1.0f;
    float r = st->r;
    r += ((rt < r) ? 0.025f : 0.02f) * (rt - r);  /* freshens in ~15 ms */

    /* the rotten copy is fixed by the knobs - nothing in it moves as the note
     * ages, so nothing sweeps. ROT sets how rotten it is.
     * The crush: from 12 bits of the note's own level (clean) to about 2.6,
     * always scaled to the note itself */
    float envq = st->envq * 0.997f;
    if (pk > envq) envq = pk;
    if (envq < 0.002f) envq = 0.002f;
    float L, inv;
    EXP2(12.0f - 9.4f * kRot, L);
    RECIP(envq, inv);
    float invStep = 0.5f * L * inv;
    float step;
    RECIP(invStep, step);

    /* the low sample clock: full rate at ROT 0, ~1.2 kHz at ROT 100 */
    float inc;
    EXP2(-5.2f * kRot, inc);
    float jit = 0.5f * kRot * kMold;              /* the clock wobbles with mold */

    /* tone: TONE sets the ceiling for both copies; the rotten copy is also
     * kept under its own clock (anti-alias before it, darkening after) */
    float fcT = 2000.0f + 7000.0f * kTone;
    float fcR = 0.42f * 44100.0f * inc;
    float fcA = 0.45f * 44100.0f * inc;
    if (fcR > fcT) fcR = fcT;
    if (fcA > 9000.0f) fcA = 9000.0f;
    float cT, c, cA;
    ONEPOLE(fcT * 1.4247585e-4f, cT);             /* 2*pi/44100 */
    ONEPOLE(fcR * 1.4247585e-4f, c);
    ONEPOLE(fcA * 1.4247585e-4f, cA);
    if (cT > 0.95f) cT = 0.95f;
    if (c  > 0.95f) c  = 0.95f;
    if (cA > 0.95f) cA = 0.95f;

    /* level match: the blend is kept exactly as loud as the fresh note, so
     * the fade never dips (the two copies can partly cancel) and full rot
     * isn't quieter. Measured on past blocks, applied smoothly. */
    float lvF = st->lvF, lvM = st->lvM, ag = st->ag;
    float agT = ag;
    if (lvF > 0.0016f) {                          /* only while there's a note */
        float im;
        RECIP(lvM + 1.0e-4f, im);
        agT = lvF * im;
        if (agT < 0.5f) agT = 0.5f;
        if (agT > 2.5f) agT = 2.5f;
    }
    float sF = 0.0f, sM = 0.0f;

    /* mold: fuzz that rides the note (silence stays silent) */
    float mAmt = kMold * kMold * envq * 0.5f
               * (1.0f + 0.4f * wob);         /* lives on the rotten copy only */
    if (mAmt < 0.0f) mAmt = 0.0f;

    /* ---- per sample ------------------------------------------------------ */
    float ph = st->ph, hold = st->hold, incj = st->incj;
    float f1 = st->f1, f2 = st->f2, p1 = st->p1, p2 = st->p2;
    float gR0 = st->r, dgR = (r - st->r) * 0.0625f;   /* the fade, per sample */
    float l1 = st->l1, l2 = st->l2, l3 = st->l3;
    float mlp = st->mlp;
    float mix = mix0;

    for (i = 0; i < SH_FRAMES; i++) {
        float a = eff[i];
        float b = eff[i + SH_CH_B_OFFSET];
        float x = 0.5f * (a + b);

        /* mold: noise darkened to ~1.2 kHz (x3.4 makes up the level) */
        RNG_STEP(rnd);
        mlp += 0.157f * (RNG_BI(rnd) - mlp);

        /* the fresh note: just its tone */
        f1 += cT * (x  - f1);
        f2 += cT * (f1 - f2);

        /* the rotten copy: anti-alias, then the low clock */
        p1 += cA * (x  - p1);
        p2 += cA * (p1 - p2);
        ph += incj;
        if (ph >= 1.0f) {
            ph -= 1.0f;
            if (ph >= 1.0f) ph = 0.0f;
            hold = p2 + mAmt * 3.4f * mlp;        /* mold, sampled by the clock */
            RNG_STEP(rnd);
            incj = inc * (1.0f + jit * RNG_BI(rnd));
        }

        /* the crush */
        float s = hold;
        float v = s * invStep;
        if (!(v > -1.0e6f && v < 1.0e6f)) v = 0.0f;
        int q = (int)(v + ((v >= 0.0f) ? 0.5f : -0.5f));
        s = (float)q * step;

        /* darkening: three gentle poles */
        l1 += c * (s  - l1);
        l2 += c * (l1 - l2);
        l3 += c * (l2 - l3);
        gR0 += dgR;
        float w = f2 + gR0 * (l3 - f2);           /* fresh -> rotten, a fade */
        sF += (f2 < 0.0f) ? -f2 : f2;
        sM += (w  < 0.0f) ? -w  : w;
        ag += 0.003f * (agT - ag);
        w *= ag;

        /* mix, level, bypass */
        mix += dmix;
        lev += 0.002f * (tLev - lev);
        float oa = (a + mix * (w - a)) * lev;
        float ob = (b + mix * (w - b)) * lev;
        oa = a + fade * (oa - a);
        ob = b + fade * (ob - b);

        /* mandatory output clamp: scrubs NaN, Inf and torn reads */
        if (!(oa > -8.0f && oa < 8.0f)) oa = 0.0f;
        if (!(ob > -8.0f && ob < 8.0f)) ob = 0.0f;
        eff[i]                  = oa;
        eff[i + SH_CH_B_OFFSET] = ob;
    }

    /* ---- store everything back ------------------------------------------ */
    st->kRot = kRot; st->kShelf = kShelf; st->kMold = kMold; st->kTone = kTone;
    st->kMix = mix1; st->kLev = lev;
    st->envF = envF; st->envS = envS; st->onsetT = onsetT; st->quiet = quiet;
    st->age = age; st->r = r; st->wob = wob;
    st->ph = ph; st->hold = hold; st->incj = incj;
    st->l1 = l1; st->l2 = l2; st->l3 = l3;
    st->f1 = f1; st->f2 = f2; st->p1 = p1; st->p2 = p2;
    st->lvF = lvF + 0.03f * (sF - lvF);
    st->lvM = lvM + 0.03f * (sM - lvM);
    st->ag = ag;
    st->mlp = mlp;
    st->envq = envq;
    st->rng = rnd;
}
