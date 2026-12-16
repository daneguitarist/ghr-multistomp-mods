/* effects/skip/skip.c - GerbilHamsterRecords SKIPPING STONE
 *
 * A Kaos-pad style loop roll. Hold the switch (UNLATCH) and the moment you hit
 * gets repeated: a really fast stutter at first that slows as it goes, like a
 * stone skipping across water. Let go and you're back.
 *   TEMPO  the tempo the repeats count in (BPM; 270 = the Kaos-pad move)
 *   FAST   the first repeats' length (1/64 .. 1/2)
 *   SLOW   where it slows down to (set it faster than FAST to speed up)
 *   DRAG   how long FAST -> SLOW takes: 0.1 s .. 8 s
 *   PATH   SLIDE: every length in between (the drag). STEP: note to note
 *   SINK   the stone running out of steam: repeats sag in pitch, darken, fade
 *   LEVEL
 *   ON/OFF LATCH / UNLATCH (the firmware's footswitch mode)
 *
 * How: the input is always being written into the slot's delay memory (the
 * pedal's SDRAM, instance[3]). When the effect comes on, the slice starts at
 * that moment: the first pass is your playing itself, and every repeat goes
 * back to the start of it. The slice length is chosen again at every repeat,
 * so the roll slows down repeat by repeat. Once the longest slice it could
 * need is recorded, the recording stops, so a long hold never smears.
 * Each repeat gets a short fade at both ends (no clicks).
 *
 * Stereo (v0.20): both sides are recorded and read back from the same place,
 * so a stereo effect earlier in the chain keeps its width. With a guitar going
 * straight in, both sides are the same and it sounds exactly as v0.11 did.
 *
 * Delay memory: instance[3] points at a 3-word descriptor {base, end, size}
 * (zoom-faust-fx / nealstewart's stomphacks fork, hardware-checked on an
 * MS-70CDR+ 1.20). Every word is checked, and the buffer must sit inside the
 * SDRAM window and be big enough. If it isn't, the effect just passes your
 * guitar through: the knobs are fine, there's just nothing to roll.
 *
 * Built on the Stomphacks clean-room pipeline (MIT, Thomas Hammer). Kernel
 * rules (docs/building-effects.md): no calls, no divides, no math library,
 * no statics, no constant tables; guard prologue and output clamp mandatory.
 *
 * Copyright (c) 2026 GerbilHamsterRecords. MIT license.
 */

#include <stdint.h>
#include "sh_params.h"

#define BLOCK_S     3.6281179e-4f      /* 16 / 44100 */
#define FS          44100.0f
#define RING        65536u             /* 1.49 s, stereo: L R L R ... floats */
#define RING_MASK   (RING - 1u)
#define RING_BYTES  (RING * 8u)        /* 524,288 B of the slot's 705,600 */
#define MAX_SLICE   32768.0f           /* 0.74 s: the longest repeat */
#define MIN_SLICE   48.0f

typedef union { float f; uint32_t u; } fbits;

/* 2^x for -30 < x < 30 */
#define EXP2(x, out) do { float x_ = (x); int i_ = (int)x_; \
        if ((float)i_ > x_) i_ -= 1; \
        float f_ = x_ - (float)i_; \
        float p_ = 1.0f + f_ * (0.69583356f + f_ * (0.22606716f + f_ * 0.078024521f)); \
        fbits b_; b_.u = (uint32_t)(i_ + 127) << 23; (out) = p_ * b_.f; \
    } while (0)

/* 1/x for positive normal x */
#define RECIP(x, out) do { float xr_ = (x); fbits b_; b_.f = xr_; \
        b_.u = 0x7EF311C3u - b_.u; float r_ = b_.f; \
        r_ = r_ * (2.0f - xr_ * r_); r_ = r_ * (2.0f - xr_ * r_); \
        r_ = r_ * (2.0f - xr_ * r_); (out) = r_; } while (0)

/* 1 - exp(-w), 0 <= w <= 1.3 */
#define ONEPOLE(w, out) do { float w_ = (w); if (w_ > 1.3f) w_ = 1.3f; \
        (out) = w_ * (1.0f - w_ * (0.5f - w_ * (0.16666667f - w_ * \
                (0.041666667f - w_ * 0.0083333333f)))); } while (0)

typedef struct {
    float kLev, kSink, kDrag;          /* smoothed knobs */
    uint32_t wpos;                     /* where the next input sample is written */
    uint32_t start;                    /* where the slice starts (the moment it came on) */
    float t;                           /* samples since it came on */
    float phase;                       /* where we are in the slice */
    float L;                           /* this repeat's length */
    float rate, g, cLp, dk;            /* this repeat's playback rate, gain, darkening */
    float lp;                          /* the darkening filter (left) */
    float engaged;                     /* 1 while rolling */
    float rep;                         /* repeats so far */
    float keep;                        /* how much has to stay recorded */
    float alive;                       /* 1 once started; 0 right after init */
    float fadeIn;                      /* 1/fade length for this repeat */
    float F;                           /* fade length for this repeat */
    float lpB;                         /* ...and right */
} SkipState;   /* 20 words = 80 bytes; the init guard lives in word 20 */

typedef char skip_state_size_check[(sizeof(SkipState) == SH_STATE_BYTES) ? 1 : -1];

void SH_AUDIO_FN(void **instance, void **ctx)
{
    const float *coef = (const float *)instance[1];
    float *eff        = (float *)ctx[1];
    SkipState *st     = (SkipState *)instance[2];
    int i;

    /* ---- mandatory guard prologue -------------------------------------- */
    unsigned ok = 1;
#ifdef SH_STATE_GUARD
    if (((const uint32_t *)instance[2])[SH_STATE_GUARD_WORD] != SH_STATE_GUARD)
        ok = 0;
#endif
    float fade   = coef[SH_COEFF_BYPASS];
    float tTempo = coef[SH_PARAM_TEMPO];
    float tFast  = coef[SH_PARAM_FAST];
    float tSlow  = coef[SH_PARAM_SLOW];
    float tDrag  = coef[SH_PARAM_DRAG];
    float tPath  = coef[SH_PARAM_PATH];
    float tSink  = coef[SH_PARAM_SINK];
    float tLev   = coef[SH_PARAM_LEVEL];
    if (!(fade   >= 0.0f && fade   <= 1.0f))   ok = 0;
    if (!(tTempo >= 0.0f && tTempo <= 1.001f)) ok = 0;
    if (!(tFast  >= 0.0f && tFast  <= 1.001f)) ok = 0;
    if (!(tSlow  >= 0.0f && tSlow  <= 1.001f)) ok = 0;
    if (!(tDrag  >= 0.0f && tDrag  <= 1.001f)) ok = 0;
    if (!(tPath  >= 0.0f && tPath  <= 1.001f)) ok = 0;
    if (!(tSink  >= 0.0f && tSink  <= 1.001f)) ok = 0;
    if (!(tLev   >= 0.0f && tLev   <= 1.6f))   ok = 0;

    if (!ok) {
        for (i = 0; i < SH_FRAMES; i++) {
            eff[i]                  = 0.0f;
            eff[i + SH_CH_B_OFFSET] = 0.0f;
        }
        return;
    }

    /* ---- the delay memory: every word checked before it's touched ------- */
    float *buf = (float *)0;
    {
        uintptr_t dp = (uintptr_t)instance[3];
        if (dp != 0u && (dp & 3u) == 0u) {
            const uint32_t *dd = (const uint32_t *)dp;
            uint32_t b = dd[0], e = dd[1], sz = dd[2];
            if (b >= 0xC0000000u && b < 0xE0000000u && (b & 3u) == 0u
                && e > b && e <= 0xE0000000u && (uint32_t)(e - b) == sz
                && sz >= RING_BYTES)
                buf = (float *)(uintptr_t)b;
        }
    }

    /* ---- self-heal ------------------------------------------------------- */
    {
        float chk = st->kLev + st->kSink + st->kDrag + st->t + st->phase + st->L
                  + st->rate + st->g + st->cLp + st->dk + st->lp + st->engaged
                  + st->rep + st->keep + st->fadeIn + st->F + st->lpB;
        if (!(chk > -1.0e9f && chk < 1.0e9f)) st->alive = 0.0f;
        if (!(st->L >= 0.0f && st->L <= MAX_SLICE + 1.0f)) st->alive = 0.0f;
        if (!(st->phase >= 0.0f && st->phase <= MAX_SLICE + 2.0f)) st->alive = 0.0f;
        if (!(st->rate >= 0.0f && st->rate <= 1.0f)) st->alive = 0.0f;
    }
    if (st->alive != 1.0f) {
        st->alive = 1.0f;
        st->kLev = tLev; st->kSink = tSink; st->kDrag = tDrag;
        st->wpos = 0u; st->start = 0u;
        st->t = 0.0f; st->phase = 0.0f; st->L = MIN_SLICE;
        st->rate = 1.0f; st->g = 1.0f; st->cLp = 1.0f; st->dk = 0.0f;
        st->lp = 0.0f; st->engaged = 0.0f; st->rep = 0.0f; st->keep = 0.0f;
        st->fadeIn = 0.16666667f; st->F = 6.0f; st->lpB = 0.0f;
    }

    /* ---- control rate ---------------------------------------------------- */
    const float KA = 0.03f;
    float kSink = st->kSink + KA * (tSink - st->kSink);
    float kDrag = st->kDrag + KA * (tDrag - st->kDrag);
    float lev   = st->kLev;

    /* a quarter note in samples: 2,646,000 / BPM */
    float bpm = tTempo * 300.0f;
    if (bpm < 40.0f) bpm = 40.0f;
    float invBpm;
    RECIP(bpm, invBpm);
    float Q = 2646000.0f * invBpm;

    /* FAST and SLOW: 1/64 .. 1/2 = a quarter x 2^(k-4), k = 0..5 */
    int kf = (int)(tFast * 5.0f + 0.5f);
    int ks = (int)(tSlow * 5.0f + 0.5f);
    float Lf;
    EXP2((float)(kf - 4), Lf);
    Lf *= Q;
    if (Lf > MAX_SLICE) Lf = MAX_SLICE;
    if (Lf < MIN_SLICE) Lf = MIN_SLICE;
    float Ls;
    EXP2((float)(ks - 4), Ls);
    Ls *= Q;
    if (Ls > MAX_SLICE) Ls = MAX_SLICE;
    if (Ls < MIN_SLICE) Ls = MIN_SLICE;
    float steps = (float)(ks - kf);              /* octaves of length, FAST -> SLOW */

    /* DRAG: 0.1 s .. 8 s, exponential (50 is about 0.9 s) */
    float dragS;
    EXP2(6.32f * kDrag, dragS);
    dragS *= 0.1f;
    float invDrag;
    RECIP(dragS * FS, invDrag);

    /* ---- engage / release ------------------------------------------------ */
    float engaged = st->engaged;
    uint32_t wpos = st->wpos, start = st->start;
    float t = st->t, phase = st->phase, L = st->L;
    float rate = st->rate, g = st->g, cLp = st->cLp, dk = st->dk, lp = st->lp, lpB = st->lpB;
    float rep = st->rep, keep = st->keep, F = st->F, fadeIn = st->fadeIn;

    if (!buf) engaged = 0.0f;                    /* no memory: nothing to roll */
    else if (engaged == 0.0f && fade > 0.0005f) {
        engaged = 1.0f;                          /* came on: the slice starts now */
        start = wpos; t = 0.0f; phase = 0.0f; L = Lf; rep = 0.0f;
        rate = 1.0f; g = 1.0f; cLp = 1.0f; dk = 0.0f; lp = 0.0f; lpB = 0.0f;
        F = L * 0.125f; if (F > 96.0f) F = 96.0f; if (F < 4.0f) F = 4.0f;
        RECIP(F, fadeIn);
    } else if (engaged != 0.0f && fade <= 0.0005f) {
        engaged = 0.0f;                          /* all the way off: listen again */
    }
    /* keep recording until the longest slice it could need is in */
    float need = (Lf > Ls ? Lf : Ls) + 64.0f;
    if (need > keep) keep = need;
    if (engaged == 0.0f) keep = 0.0f;

    /* where the roll is: 0 at FAST .. 1 at SLOW */
    float u = t * invDrag;
    if (u > 1.0f) u = 1.0f;
    if (u < 0.0f) u = 0.0f;
    float Lt;
    if (tPath > 0.5f) {                          /* STEP: note value to note value */
        float sv = steps * u;
        int si = (int)(sv + (sv >= 0.0f ? 0.5f : -0.5f));
        EXP2((float)si, Lt);
    } else {
        EXP2(steps * u, Lt);                     /* SLIDE: every length in between */
    }
    Lt *= Lf;
    if (Lt > MAX_SLICE) Lt = MAX_SLICE;
    if (Lt < MIN_SLICE) Lt = MIN_SLICE;

    /* the next repeat's sag: pitch (to -6 semitones), gain, darkness */
    float su = kSink * u;
    float rateT = 1.0f - 0.29f * su;
    float gT = 1.0f - 0.6f * su;
    float fc;
    EXP2(-4.6f * su, fc);
    fc *= 9000.0f;
    float cT;
    ONEPOLE(fc * 1.4247585e-4f, cT);             /* 2*pi/44100 */
    float dkT = kSink * 4.0f;
    if (dkT > 1.0f) dkT = 1.0f;

    /* ---- per sample ------------------------------------------------------ */
    for (i = 0; i < SH_FRAMES; i++) {
        float a = eff[i];
        float b = eff[i + SH_CH_B_OFFSET];
        float wa = a, wb = b;

        if (buf) {
            /* record (always while off; while rolling, until enough is in) */
            if (engaged == 0.0f || t < keep) {
                float xa = a, xb = b;   /* a bad value from an effect earlier in the chain doesn't stay in the memory */
                if (!(xa > -8.0f && xa < 8.0f)) xa = 0.0f;
                if (!(xb > -8.0f && xb < 8.0f)) xb = 0.0f;
                uint32_t wp = (wpos & RING_MASK) << 1;
                buf[wp] = xa; buf[wp + 1u] = xb;
                wpos = (wpos + 1u) & RING_MASK;
            }
            if (engaged != 0.0f) {
                int ip = (int)phase;
                float fr = phase - (float)ip;
                uint32_t p0 = ((start + (uint32_t)ip) & RING_MASK) << 1;
                uint32_t p1 = ((start + (uint32_t)ip + 1u) & RING_MASK) << 1;
                float ya = buf[p0] + fr * (buf[p1] - buf[p0]);
                float yb = buf[p0 + 1u] + fr * (buf[p1 + 1u] - buf[p0 + 1u]);
                if (rep == 0.0f && phase >= t) { ya = a; yb = b; }   /* the first pass is live */
                /* short fades at both ends of each repeat */
                float w = 1.0f;
                if (rep > 0.0f && phase < F) w = phase * fadeIn;
                float tail = L - phase;
                if (tail < F) { float w2 = tail * fadeIn; if (w2 < w) w = w2; }
                if (w < 0.0f) w = 0.0f;
                ya *= w * g;
                yb *= w * g;
                lp += cLp * (ya - lp);
                lpB += cLp * (yb - lpB);
                wa = ya + dk * (lp - ya);
                wb = yb + dk * (lpB - yb);
                phase += rate;
                t += 1.0f;
                if (phase >= L) {                     /* next repeat */
                    phase -= L;
                    if (phase >= L) phase = 0.0f;
                    L = Lt; rep += 1.0f;
                    if (phase >= L) phase = 0.0f;
                    rate = rateT; g = gT; cLp = cT; dk = dkT;
                    F = L * 0.125f; if (F > 96.0f) F = 96.0f; if (F < 4.0f) F = 4.0f;
                    RECIP(F, fadeIn);
                }
                if (t > 1.0e7f) t = 1.0e7f;
                if (rep > 1.0e6f) rep = 1.0e6f;
            }
        }

        /* level, bypass */
        lev += 0.002f * (tLev - lev);
        float oa = a + fade * (wa * lev - a);
        float ob = b + fade * (wb * lev - b);

        /* mandatory output clamp */
        if (!(oa > -8.0f && oa < 8.0f)) oa = 0.0f;
        if (!(ob > -8.0f && ob < 8.0f)) ob = 0.0f;
        eff[i]                  = oa;
        eff[i + SH_CH_B_OFFSET] = ob;
    }
    if (!(lp > -8.0f && lp < 8.0f)) lp = 0.0f;
    if (!(lpB > -8.0f && lpB < 8.0f)) lpB = 0.0f;

    /* ---- store ----------------------------------------------------------- */
    st->kLev = lev; st->kSink = kSink; st->kDrag = kDrag;
    st->wpos = wpos; st->start = start;
    st->t = t; st->phase = phase; st->L = L;
    st->rate = rate; st->g = g; st->cLp = cLp; st->dk = dk; st->lp = lp; st->lpB = lpB;
    st->engaged = engaged; st->rep = rep; st->keep = keep;
    st->F = F; st->fadeIn = fadeIn;
}
