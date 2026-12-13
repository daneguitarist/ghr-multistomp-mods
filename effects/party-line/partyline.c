/* effects/partyline/partyline.c - GerbilHamsterRecords PARTY LINE
 *
 * Your guitar on an old shared country phone line:
 *   LINE   how bad the line is (carbon-mic grit, a narrower and honkier band)
 *   FIZZ   crackle and carbon fizz; play harder and it crackles more
 *   FADE   the line fading and dipping now and then (never below -13 dB, so
 *          it never swallows a note)
 *   PARTY  the other parties on the line: wordless neighbors murmuring, far
 *          off down the line. They hush when you play. Off at 0.
 *   MIX, LEVEL
 * Mono, like a real phone line: both outputs get the same line.
 *
 * Built on the Stomphacks clean-room pipeline (MIT, Thomas Hammer). Kernel
 * rules (docs/building-effects.md): no calls, no divides, no math library,
 * no statics; guard prologue and output clamp are mandatory. Everything the
 * effect remembers lives in the 172-byte state block below.
 * No hum, ever: Dane's call.
 *
 * Copyright (c) 2026 GerbilHamsterRecords. MIT license.
 */

#include <stdint.h>
#include "sh_params.h"

#define FS_INV        2.2675737e-5f   /* 1 / 44100 */
#define PI_OVER_FS    7.1237928e-5f   /* pi / 44100 */
#define BLOCKS_PER_S  2756.25f        /* 44100 / 16 */

/* 2*sin(pi*hz/fs): the Chamberlin SVF frequency coefficient (series to x^5,
 * well under 0.1% error below 4 kHz) */
#define SVF_F(hz, out) do { float x_ = (hz) * PI_OVER_FS; float x2_ = x_ * x_; \
        (out) = 2.0f * x_ * (1.0f - x2_ * (0.16666667f - x2_ * 0.0083333333f)); \
    } while (0)

/* 32-bit LCG; bipolar -1..1 from the whole word, unipolar 0..1 from the top
 * 24 bits. Two different steps are used when both are needed. */
#define RNG_STEP(r) ((r) = (r) * 1664525u + 1013904223u)
#define RNG_BI(r)   ((float)(int32_t)(r) * 4.6566129e-10f)
#define RNG_UNI(r)  ((float)(int32_t)((r) >> 8) * 5.9604645e-8f)

typedef struct {
    float kLine, kFizz, kFade, kParty, kMix, kLev;   /* smoothed knobs */
    float h1l, h1b, h2l, h2b;          /* line high-pass, two SVF stages */
    float l1l, l1b, l2l, l2b;          /* line low-pass, two SVF stages */
    float pkl, pkb;                    /* the earpiece honk (band peak) */
    float env, hush;                   /* playing level; the neighbors' hush */
    float alive;                       /* 1 once started; 0 right after init */
    float burst;                       /* current crackle burst */
    float fg, ftgt, ftime, fwan;       /* line fade: gain, target, timer, wander */
    float nph, nf0, nf0t;              /* neighbor voice: phase, pitch, target */
    float a1l, a1b, a2l, a2b;          /* neighbor formant filters */
    float nlp1, nlp2;                  /* the distance: neighbors' own low-pass */
    float nF1, nF2, nF1t, nF2t;        /* formant frequencies and targets */
    float sph, sinc, nleft, npause, namp; /* syllable phase/rate, syllables
                                             left, pause, syllable loudness */
    uint32_t rng;
} PLState;   /* 43 words = 172 bytes; the init guard lives in word 43 */

typedef char pl_state_size_check[(sizeof(PLState) == SH_STATE_BYTES) ? 1 : -1];

void SH_AUDIO_FN(void **instance, void **ctx)
{
    const float *coef = (const float *)instance[1];
    float *eff        = (float *)ctx[1];
    PLState *st       = (PLState *)instance[2];
    int i;

    /* ---- mandatory guard prologue (see effects/gain/gain.c) ------------
     * Read every coefficient ONCE into a local, check the locals, and use
     * only the locals below. Anything not sane: write silence. */
    unsigned ok = 1;
#ifdef SH_STATE_GUARD
    if (((const uint32_t *)instance[2])[SH_STATE_GUARD_WORD] != SH_STATE_GUARD)
        ok = 0;
#endif
    float fade  = coef[SH_COEFF_BYPASS];
    float tLine = coef[SH_PARAM_LINE];
    float tFizz = coef[SH_PARAM_FIZZ];
    float tFade = coef[SH_PARAM_FADE];
    float tPrty = coef[SH_PARAM_PARTY];
    float tMix  = coef[SH_PARAM_MIX];
    float tLev  = coef[SH_PARAM_LEVEL];
    if (!(fade  >= 0.0f && fade  <= 1.0f))   ok = 0;
    if (!(tLine >= 0.0f && tLine <= 1.001f)) ok = 0;
    if (!(tFizz >= 0.0f && tFizz <= 1.001f)) ok = 0;
    if (!(tFade >= 0.0f && tFade <= 1.001f)) ok = 0;
    if (!(tPrty >= 0.0f && tPrty <= 1.001f)) ok = 0;
    if (!(tMix  >= 0.0f && tMix  <= 1.001f)) ok = 0;
    if (!(tLev  >= 0.0f && tLev  <= 1.6f))   ok = 0;

    if (!ok) {
        for (i = 0; i < SH_FRAMES; i++) {
            eff[i]                  = 0.0f;
            eff[i + SH_CH_B_OFFSET] = 0.0f;
        }
        return;
    }

    /* ---- self-heal --------------------------------------------------------
     * If any running value has gone wild, reset the moving parts instead of
     * staying broken until the next init. */
    {
        float chk = st->h1l + st->h1b + st->h2l + st->h2b + st->l1l + st->l1b
                  + st->l2l + st->l2b + st->pkl + st->pkb + st->a1l + st->a1b
                  + st->a2l + st->a2b + st->burst + st->fg + st->env
                  + st->nlp1 + st->nlp2 + st->nf0 + st->nF1 + st->nF2 + st->fwan;
        if (!(chk > -1.0e5f && chk < 1.0e5f)) {
            st->h1l = st->h1b = st->h2l = st->h2b = 0.0f;
            st->l1l = st->l1b = st->l2l = st->l2b = 0.0f;
            st->pkl = st->pkb = st->a1l = st->a1b = st->a2l = st->a2b = 0.0f;
            st->burst = st->env = st->hush = st->fwan = 0.0f;
            st->nlp1 = st->nlp2 = 0.0f;
            st->alive = 0.0f;                      /* restarts below */
        }
    }

    /* ---- fresh after init: snap the knobs, start the line --------------- */
    if (st->alive != 1.0f) {
        st->alive = 1.0f;
        st->kLine = tLine; st->kFizz = tFizz;
        st->kFade = tFade; st->kParty = tPrty; st->kMix = tMix;
        st->kLev = tLev;
        st->fg = 0.0f; st->ftgt = 1.0f; st->ftime = 0.0f;  /* the line fades in */
        st->nf0 = 120.0f; st->nf0t = 120.0f;
        st->nF1 = 500.0f; st->nF1t = 500.0f;
        st->nF2 = 1500.0f; st->nF2t = 1500.0f;
        st->sph = 1.0f;                            /* -> starts with a pause */
    }

    uint32_t r = st->rng;
    float u;

    /* ---- control rate (once per 16-sample block) ------------------------ */
    const float KA = 0.03f;                      /* knob glide, ~12 ms */
    float kLine  = st->kLine  + KA * (tLine - st->kLine);
    float kFizz  = st->kFizz  + KA * (tFizz - st->kFizz);
    float kFade  = st->kFade  + KA * (tFade - st->kFade);
    float kParty = st->kParty + KA * (tPrty - st->kParty);
    float mix0   = st->kMix;
    float mix1   = mix0 + KA * (tMix - mix0);
    float dmix   = (mix1 - mix0) * 0.0625f;
    float lev    = st->kLev;

    /* the line fading: a dip now and then, back again, and a slow wander */
    float ftgt = st->ftgt, ftime = st->ftime;
    if (kFade < 0.01f) {
        ftgt = 1.0f; ftime = 0.0f;
    } else {
        ftime -= 1.0f;
        if (ftime <= 0.0f) {
            float sec;
            RNG_STEP(r); u = RNG_UNI(r);
            if (ftgt < 0.999f) {                 /* in a dip: come back */
                ftgt = 1.0f;
                sec = (0.3f + 1.4f * u) * (9.0f - 8.0f * kFade);
            } else {                             /* start a dip */
                ftgt = 0.22f + 0.45f * u;        /* -13 to -3.5 dB, never gone */
                RNG_STEP(r); u = RNG_UNI(r);
                sec = 0.08f + (0.15f + 0.6f * kFade) * u;
            }
            ftime = sec * BLOCKS_PER_S;
        }
    }
    RNG_STEP(r);
    float fwan = st->fwan * 0.999f + 0.004f * RNG_BI(r);
    float fgT  = ftgt * (1.0f + 1.2f * kFade * fwan);
    float dip  = 1.0f - st->fg;
    if (dip < 0.0f) dip = 0.0f;
    if (dip > 1.0f) dip = 1.0f;

    /* the line itself */
    float q = kLine;
    float cH, cL, cP;
    SVF_F(260.0f + 340.0f * q, cH);                          /* low cut  */
    SVF_F((3400.0f - 1500.0f * q) * (1.0f - 0.45f * dip), cL); /* high cut */
    SVF_F(1250.0f + 350.0f * q, cP);                         /* honk */
    const float qH1 = 1.4142f, qH2 = 1.0f, qL1 = 1.4142f, qP = 0.45f;
    float qL2    = 0.95f - 0.35f * q;
    float pkGain = 0.15f + 1.1f * q;
    float drive  = 1.6f + 3.0f * q;              /* into the carbon mic */
    float makeup = 0.8f * (0.62f - 1.035f * q + 0.538f * q * q); /* ~dry level */
    float hiss   = (0.0012f + 0.0030f * q) * (1.0f + 2.0f * dip);

    /* fizz and crackle */
    float fizzK = kFizz * 0.15f;                 /* carbon fizz rides your playing */
    float k2    = kFizz * (0.4f + 0.6f * kFizz) * (1.0f + 3.0f * dip);
    float pLo   = k2 * 0.00004f;                 /* crackles/sample, idle */
    float pHi   = k2 * 0.0012f;                  /* ... per unit of playing */
    float crkA  = 0.25f + 1.1f * kFizz;

    /* the neighbors: syllables, pauses, who's talking */
    float sph = st->sph, sinc = st->sinc, nleft = st->nleft;
    float npause = st->npause, namp = st->namp;
    float nf0t = st->nf0t, nF1t = st->nF1t, nF2t = st->nF2t;
    if (sph >= 1.0f) {
        sph = 0.0f;
        RNG_STEP(r); u = RNG_UNI(r);
        if (nleft >= 1.0f) {                     /* next syllable */
            nleft -= 1.0f;
            nF1t = 300.0f + 450.0f * u;
            RNG_STEP(r); u = RNG_UNI(r);
            nF2t = 900.0f + 1400.0f * u;
            if (nF2t < nF1t + 500.0f) nF2t = nF1t + 500.0f;
            RNG_STEP(r); u = RNG_UNI(r);
            sinc = (3.5f + 4.0f * u) * FS_INV;   /* 3.5 to 7.5 syllables/s */
            namp = 0.55f + 0.45f * u;
            nf0t *= 0.975f + 0.04f * u;          /* sentences drift down */
        } else {                                 /* end of a sentence: pause */
            npause = (0.5f + 2.8f * u) * 44100.0f;
            RNG_STEP(r); u = RNG_UNI(r);
            nleft = (float)(int)(3.0f + 9.0f * u);
            RNG_STEP(r); u = RNG_UNI(r);
            nf0t = (u < 0.5f) ? (102.0f + 25.0f * u) : (185.0f + 50.0f * u);
            sinc = (3.5f + 4.0f * u) * FS_INV;
            namp = 0.0f;
        }
    }
    float sincEff = sinc;
    if (npause > 0.0f) { npause -= 16.0f; sincEff = 0.0f; }
    float nf0 = st->nf0 + 0.02f * (nf0t - st->nf0);
    float nF1 = st->nF1 + 0.03f * (nF1t - st->nF1);
    float nF2 = st->nF2 + 0.03f * (nF2t - st->nF2);
    float c1, c2;
    SVF_F(nF1, c1);
    SVF_F(nF2, c2);
    float nInc = nf0 * FS_INV;
    float hush = st->hush;
    {
        float e = st->env;
        if (e > hush) hush += 0.05f * (e - hush);
        else          hush *= 0.9991f;           /* ~0.4 s to start up again */
    }
    float duck = 1.0f - 8.0f * hush;
    if (duck < 0.0f) duck = 0.0f;
    /* far away: about 15 dB quieter than before, and dark */
    float nAmt = 0.075f * kParty * duck * namp;
    const float NLP = 0.11f;                     /* ~800 Hz, two poles */

    /* ---- per sample ------------------------------------------------------ */
    float h1l = st->h1l, h1b = st->h1b, h2l = st->h2l, h2b = st->h2b;
    float l1l = st->l1l, l1b = st->l1b, l2l = st->l2l, l2b = st->l2b;
    float pkl = st->pkl, pkb = st->pkb;
    float a1l = st->a1l, a1b = st->a1b, a2l = st->a2l, a2b = st->a2b;
    float nlp1 = st->nlp1, nlp2 = st->nlp2;
    float env = st->env, burst = st->burst, fg = st->fg;
    float nph = st->nph;
    float mix = mix0;

    for (i = 0; i < SH_FRAMES; i++) {
        float a = eff[i];
        float b = eff[i + SH_CH_B_OFFSET];
        float x = 0.5f * (a + b);

        /* how hard you're playing */
        float ax = (x < 0.0f) ? -x : x;
        env += ((ax > env) ? 0.02f : 0.0006f) * (ax - env);

        /* the carbon microphone: driven, lopsided, rounded off */
        float d = x * drive + 0.12f;
        if (d >  1.5f) d =  1.5f;
        if (d < -1.5f) d = -1.5f;
        float y = d - 0.14814815f * d * d * d;
        fg += 0.0012f * (fgT - fg);
        y *= fg;

        /* crackle, fizz and line hiss */
        RNG_STEP(r); float n1 = RNG_BI(r);
        RNG_STEP(r); u = RNG_UNI(r);
        if (u < pLo + pHi * env * 4.0f)
            burst = crkA * (0.3f + 0.7f * ((n1 < 0.0f) ? -n1 : n1));
        y += burst * n1;
        burst *= 0.93f;
        y += n1 * (hiss + fizzK * env);

        /* the neighbors: a buzzy voice through two moving formants */
        nph += nInc;
        if (nph >= 1.0f) nph -= 1.0f;
        float src = (2.0f * nph - 1.0f) * 0.6f + n1 * 0.25f;
        a1l += c1 * a1b; { float t = src - a1l - 0.22f * a1b; a1b += c1 * t; }
        a2l += c2 * a2b; { float t = src - a2l - 0.28f * a2b; a2b += c2 * t; }
        float e = 4.0f * sph * (1.0f - sph);
        e = (e > 0.0f) ? e * e : 0.0f;
        sph += sincEff;
        nlp1 += NLP * ((a1b + 0.5f * a2b) * e * nAmt - nlp1);
        nlp2 += NLP * (nlp1 - nlp2);
        y += nlp2;

        /* the line: 24 dB/oct low cut, 24 dB/oct high cut, the honk */
        h1l += cH * h1b; { float t = y - h1l - qH1 * h1b; h1b += cH * t; y = t; }
        h2l += cH * h2b; { float t = y - h2l - qH2 * h2b; h2b += cH * t; y = t; }
        l1l += cL * l1b; { float t = y - l1l - qL1 * l1b; l1b += cL * t; }
        l2l += cL * l2b; { float t = l1l - l2l - qL2 * l2b; l2b += cL * t; }
        pkl += cP * pkb; { float t = l2l - pkl - qP * pkb; pkb += cP * t; }
        float w = (l2l + pkGain * pkb) * makeup;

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
    st->kLine = kLine; st->kFizz = kFizz;
    st->kFade = kFade; st->kParty = kParty; st->kMix = mix1; st->kLev = lev;
    st->h1l = h1l; st->h1b = h1b; st->h2l = h2l; st->h2b = h2b;
    st->l1l = l1l; st->l1b = l1b; st->l2l = l2l; st->l2b = l2b;
    st->pkl = pkl; st->pkb = pkb;
    st->env = env; st->hush = hush;
    st->burst = burst;
    st->fg = fg; st->ftgt = ftgt; st->ftime = ftime; st->fwan = fwan;
    st->nph = nph; st->nf0 = nf0; st->nf0t = nf0t;
    st->a1l = a1l; st->a1b = a1b; st->a2l = a2l; st->a2b = a2b;
    st->nlp1 = nlp1; st->nlp2 = nlp2;
    st->nF1 = nF1; st->nF2 = nF2; st->nF1t = nF1t; st->nF2t = nF2t;
    st->sph = sph; st->sinc = sinc; st->nleft = nleft;
    st->npause = npause; st->namp = namp;
    st->rng = r;
}
