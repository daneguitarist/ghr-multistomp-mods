/* effects/lhr/lhr.c - GerbilHamsterRecords THE LAST HUMAN RECORDING, pedal stage 2
 *
 * Whatever you play is treated as a recording recovered from a damaged
 * archive. Three versions at once, one crossfade:
 *   ORIGINAL   as it came in, untouched
 *   DAMAGED    the archive failing: bands drop out (a different few every
 *              few seconds, gliding), bit rot crinkles and smears it, the
 *              highs fade, and now and then something goes wrong:
 *                LOST   a stretch fades thin and back
 *                STUCK  it freezes on the moment, and when it lets go, what
 *                       was stuck keeps ringing in the background, fading
 *                SKIP   it jumps back a moment and replays it
 *   RECOVERED  a restoration working from the damaged copy: it patches the
 *              missing bands, smooths the grain (and the attacks with it: a
 *              ghost of the attack), lifts the highs a little, INVENTS
 *              overtones that were never there, and when it notices the
 *              damage it repairs it: by carrying on what was there (a ghost
 *              of it), or by BORROWING a passage from earlier in the archive
 *              - the same note, if it can find one. Now and then it mistakes
 *              good music for damage and "repairs" that too.
 *   XFADE  ORIGINAL .. RECOVERED .. DAMAGED, equal loudness
 *   BLEED  the other two underneath (none .. -6 dB at 50 .. all equal at 100)
 *   WEAR   how damaged the archive is (DAMAGE on the VST)
 *   TRUST  the recovery: cautious .. bold .. inventive .. hallucinating
 *   ROT    worse the longer it runs (adds to WEAR over three minutes)
 *   (WEAR, TRUST, ROT and BLEED: 50 is where 100 used to be, in v0.30.
 *   Past 50 they keep going: stucks up to 3.5 s, skips up to 2.5 s back,
 *   bands down to 5%, darker, harsher; a recovery that hallucinates louder,
 *   longer and nearly always borrows the wrong thing.)
 *   RING   how long what was stuck rings on: 1 .. 30 s
 *   TONE   low-pass on RECOVERED and DAMAGED; ORIGINAL is never filtered
 *   LEVEL
 *   WIDTH  MONO (the default: both outputs get the same, as in v0.41) or
 *          STEREO: ORIGINAL keeps the width of a stereo effect earlier in the
 *          chain, and RECOVERED and DAMAGED stay in the middle - the archive is
 *          mono, so the past has lost its width. A guitar going straight in
 *          sounds the same either way. Switching is a short crossfade.
 * A lost stretch goes thin, never silent, and a lost band keeps 35-60% of
 * itself: it never swallows a note.
 *
 * The archive: the input is always being written into the slot's delay
 * memory (the pedal's SDRAM, instance[3]) - three seconds of it, as floats.
 * STUCK, SKIP and the borrowed passages play from there. The descriptor is
 * checked word by word (same check as SKIPPING STONE); if the memory isn't
 * there, this is stage 1 again: only the lost stretches, no stuck, no skip,
 * nothing borrowed. instance[2] is full (188 bytes), so the archive's own
 * bookkeeping lives at the start of the delay memory, behind a magic word,
 * and is checked and reset if anything in it looks wrong.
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
#define BLOCKS_PER_S  2756.25f
#define FS            44100.0f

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

/* 1 - exp(-w), 0 <= w <= 1.3 */
#define ONEPOLE(w, out) do { float w_ = (w); if (w_ > 1.3f) w_ = 1.3f; \
        (out) = w_ * (1.0f - w_ * (0.5f - w_ * (0.16666667f - w_ * \
                (0.041666667f - w_ * 0.0083333333f)))); } while (0)

/* sin(pi/2 * x), 0 <= x <= 1 */
#define SINQ(x, out) do { float s_ = (x); float s2_ = s_ * s_; \
        (out) = s_ * (1.5707963f - s2_ * (0.64596410f - s2_ * (0.079692626f \
                - s2_ * 0.0046817541f))); } while (0)

/* log2(x) for positive normal x: exponent + a quartic on the mantissa */
#define LOG2(x, out) do { fbits b_; b_.f = (x);         int e_ = (int)((b_.u >> 23) & 255u) - 127;         b_.u = (b_.u & 0x007FFFFFu) | 0x3F800000u; float m_ = b_.f - 1.0f;         (out) = (float)e_ + m_ * (1.43854537f - m_ * (0.67807154f - m_ *                 (0.32361048f - m_ * 0.08427316f))); } while (0)

/* sin and cos of w (|w| <= 0.5) for the invention oscillator */
#define SINCOS(w, s, c) do { float w_ = (w); float w2_ = w_ * w_; \
        (s) = w_ * (1.0f - w2_ * (0.16666667f - w2_ * 0.0083333333f)); \
        (c) = 1.0f - w2_ * (0.5f - w2_ * (0.041666667f - w2_ * 0.0013888889f)); \
    } while (0)

#define RNG_STEP(r) ((r) = (r) * 1664525u + 1013904223u)
#define RNG_UNI(r)  ((float)(int32_t)((r) >> 8) * 5.9604645e-8f)

/* the grain-smoother's gain from its two levels: fresh attacks only - a held
 * note (fast level within ~40% of the slow one) is left completely alone */
#define SMG(eF, eS, out) do { float g_ = 1.0f;                                       if ((eF) > 0.0005f) { float iv_; RECIP((eF), iv_);                              float df_ = (1.0f - (eS) * iv_ - 0.3f) * 1.4285714f;                        if (df_ < 0.0f) df_ = 0.0f;                                                  if (df_ > 1.0f) df_ = 1.0f;                                                  g_ = 1.0f - 0.8f * df_; }                                                (out) = g_; } while (0)

/* a stateless hash: the same input, the same answer (band holes, crinkle) */
#define HASH32(x) do { (x) ^= (x) >> 16; (x) *= 0x7feb352du; (x) ^= (x) >> 15; \
        (x) *= 0x846ca68bu; (x) ^= (x) >> 16; } while (0)
#define H_UNI(h) ((float)(int32_t)((h) >> 8) * 5.9604645e-8f)

/* the four bands that can go missing (250, 600, 1400, 3200 Hz, wide) */
#define BF0 0.0356171f
#define BF1 0.0854595f
#define BF2 0.1991357f
#define BF3 0.4519842f
#define BQ  0.83f

typedef struct {
    float kWear, kTrust, kRot, kTone, kLev;   /* smoothed knobs */
    float ap1, ap2, ap3;                      /* smear: three all-passes */
    float hf1, hf2;                           /* the highs fading */
    float b0l, b0b, b1l, b1b, b2l, b2b, b3l, b3b;  /* the four bands */
    float lostE, lostT, lostD;                /* a thin stretch: env, time left, depth */
    float envF, envS;                         /* recovery: the grain smoothed */
    float ivS, ivC, ivF, ivE, ivL, ivA;       /* an invention: osc, freq, env, life, amp */
    float pz, pc, f0;                         /* what note it hears */
    float pz2, lastP, agree;                  /* ...the bass, and only once it's steady */
    float lockAge;                            /* blocks since it last heard a clear note */
    float mE, mT;                             /* a mistake: env, time left */
    float t1, t2, top;                        /* TONE and the soft top */
    float gO, gR, gD;                         /* the crossfade */
    uint32_t blk;                             /* blocks since start (era, crinkle, rot) */
    uint32_t rng;
    float alive;
} LhrState;   /* 47 words = 188 bytes (the most proven); guard in word 47 */

typedef char lhr_state_size_check[(sizeof(LhrState) == SH_STATE_BYTES) ? 1 : -1];

/* ---- the archive, in the slot's delay memory ------------------------------
 *   +0       bookkeeping (LhrMem, 256 bytes)
 *   +256     what each 23 ms hop of the archive was: note, level (128 x 2)
 *   +1280    the archive: 131072 float samples, 2.97 s
 *   +525568  three stuck moments, copied out so they can ring for 30 s
 *            (4096 floats each, 64 bytes apart so they don't share cache
 *            rows with each other)
 *   574,912 bytes in all, of the 705,600 the slot has.
 * Everything it leaves in the memory reads as an ordinary float - no NaN,
 * no Inf, nothing huge - because the pedal doesn't clear the memory between
 * effects and the next effect may read it as audio without checking (stock
 * delays and reverbs do; thanks to Thomas Hammer for finding this). So:
 * one float sample per word, clamped to +-4.0; the random state kept as two
 * 16-bit halves; "no passage found" is 255, not 0xFFFFFFFF; the big
 * bookkeeping numbers (time left, the search score, the notes) kept scaled
 * down so they stay under 8; and every other word is a small whole number,
 * which reads as a tiny float.                                           */
#define RN        131072u              /* archive length (samples) */
#define RMASK     (RN - 1u)
#define HOPSH     10                   /* a hop is 1024 samples */
#define NHOP      128u
#define GW        4096u                /* a stuck moment: the last 93 ms */
#define GL        2048u                /* each grain: 46 ms, two at a time */
#define GHALF     1024u
#define AMAX      4.0f                 /* the archive's full scale: +-4.0 */
#define TSC       4.8828125e-4f        /* times left are kept in the memory /2048 */
#define TUN       2048.0f
#define SSC       7.8125e-3f           /* the search score is kept /128 */
#define NNONE     (-4.0f)              /* "no note", as kept in the memory */
/* a note (semitones from A440, -1000 = none) as kept in the memory, and back */
#define NENC(n)   (((n) < -500.0f) ? NNONE : (n) * 0.0625f)
#define NDEC(v)   (((v) < -3.5f) ? -1000.0f : (v) * 16.0f)   /* (real notes keep within +-2.7) */
#define OFF_HOP   256u
#define OFF_RING  1280u
#define OFF_SLOT  525568u
#define SLOT_STR  16448u               /* bytes: 16384 + 64 */
#define MEM_BYTES 574912u
#define MEM_MAGIC 0x4C485233u          /* "LHR3" (the 16-bit archive was "LHR2") */

#define PL_OFF    0u
#define PL_STUCK  1u
#define PL_RING   2u
#define PL_DYING  3u
#define PL_GHOST  4u

#define EV_NONE   0u
#define EV_STUCK  1u
#define EV_SKIP   2u

#define FM_OFF    0u
#define FM_GHOST  1u
#define FM_BORROW 2u
#define FM_SEARCH 3u
#define FM_GHREQ  4u               /* a ghost, starting next */

typedef struct {
    uint32_t state;          /* PL_* */
    uint32_t src;            /* where its moment starts in the archive */
    uint32_t copyN;          /* how much of it is copied out (GW = done) */
    uint32_t ph;             /* grain phase 0..GL-1 */
    uint32_t o1, o2;         /* where in the moment each grain reads */
    float    g;              /* ringing level */
    uint32_t pad;
} LhrGrain;                  /* 8 words */

typedef struct {
    uint32_t magic, wpos, filled, rngLo;     /* the random state: low 16 bits... */
    uint32_t evType, rd, fMode, fN;          /* event; fill mode, borrow position */
    uint32_t sK, sBest, sH0, sKMax;          /* the borrow search */
    float evT, evE, mDip, fT;                /* event time left + edge; mistake dip; fill time left */
    float fE, fAmt, fG, sScore;              /* fill env, amount, gain; best score */
    float lvNow, nNow, sRand, nLk;           /* the moment being repaired: level, note; the last note heard */
    LhrGrain pl[4];                          /* 0-2 stuck/ringing, 3 the fill's ghost */
    float ringSc;                            /* what's ringing, held under one note's worth */
    uint32_t rngHi;                          /* ...and high 16 bits (a whole word of it can read as NaN) */
    float width;                             /* WIDTH on its way: 0 MONO .. 1 STEREO */
} LhrMem;                                    /* 59 words = 236 bytes (of the 256 kept for it) */

typedef char lhr_mem_size_check[(sizeof(LhrMem) == 236) ? 1 : -1];

/* one grain player, one block: two overlapping 46 ms grains, each starting at a fresh random spot in the moment, so it holds
 * the moment as a texture rather than a loop. Reads the copied-out moment
 * once it's all there, the archive until then (the same samples).
 * The phase moves 16 a block, so the grain edges and the window's peak fall
 * on block edges: the window is worked out at the block's two ends and is a
 * straight line in between. */
#define GRAIN_BLOCK(pl_, slot_, out_) do { \
        uint32_t ph_ = (pl_)->ph & (GL - 16u); \
        uint32_t o1_ = (pl_)->o1 & (GW - GL - 1u), o2_ = (pl_)->o2 & (GW - GL - 1u); \
        const float *b16_; uint32_t s0_, mk_; \
        if ((pl_)->copyN >= GW) { b16_ = (slot_); s0_ = 0u; mk_ = GW - 1u; } \
        else { b16_ = ring; s0_ = (pl_)->src; mk_ = RMASK; } \
        if (ph_ == 0u || ph_ == GHALF) { \
            /* a grain starts: of 12 random spots, the one that lines up best \
             * with what the other grain plays where they cross (6 ms either \
             * side), so a held note stays a held note instead of beating */ \
            uint32_t ro_ = s0_ + ((ph_ == 0u) ? o2_ : o1_) + GHALF + 384u; \
            float rf_[32]; int k_, m_; \
            _Pragma("UNROLL(1)") \
            for (k_ = 0; k_ < 32; k_++) rf_[k_] = b16_[(ro_ + 8u * (uint32_t)k_) & mk_]; \
            uint32_t bo_ = 0u; float bxy_ = -1.0f, bden_ = 1.4901161e-8f; \
            _Pragma("UNROLL(1)") \
            for (m_ = 0; m_ < 12; m_++) { \
                RNG_STEP(mrng); \
                uint32_t c_ = mrng >> 21, co_ = s0_ + c_ + 384u; \
                float xy_ = 0.0f, den_ = 1.4901161e-8f;  /* (one 16-bit step, squared) */ \
                _Pragma("UNROLL(1)") \
                for (k_ = 0; k_ < 32; k_++) { \
                    float a_ = b16_[(co_ + 8u * (uint32_t)k_) & mk_]; \
                    xy_ += a_ * rf_[k_]; den_ += a_ * a_ + rf_[k_] * rf_[k_]; \
                } \
                if (m_ == 0 || xy_ * bden_ > bxy_ * den_) { bxy_ = xy_; bden_ = den_; bo_ = c_; } \
            } \
            if (ph_ == 0u) o1_ = bo_; else o2_ = bo_; \
        } \
        uint32_t pe_ = ph_ + 16u; \
        uint32_t ta_ = (ph_ < GHALF) ? ph_ : GL - ph_; \
        uint32_t tb_ = (pe_ <= GHALF) ? pe_ : GL - pe_; \
        float t0_ = (float)(int32_t)ta_ * 9.765625e-4f, t1_ = (float)(int32_t)tb_ * 9.765625e-4f; \
        /* smoothstep windows (all but a Hann window): the two add to 1 */ \
        float w1_ = t0_ * t0_ * (3.0f - 2.0f * t0_), w1b_ = t1_ * t1_ * (3.0f - 2.0f * t1_); \
        float dw1_ = (w1b_ - w1_) * 0.0625f; \
        float w2_ = 1.0f - w1_, dw2_ = -dw1_; \
        uint32_t i1_ = s0_ + o1_ + ph_, i2_ = s0_ + o2_ + ((ph_ + GHALF) & (GL - 1u)); \
        int j_; \
        _Pragma("UNROLL(1)") \
        for (j_ = 0; j_ < SH_FRAMES; j_++) { \
            float v1_ = b16_[(i1_ + (uint32_t)j_) & mk_]; \
            float v2_ = b16_[(i2_ + (uint32_t)j_) & mk_]; \
            (out_)[j_] = w1_ * v1_ + w2_ * v2_; \
            w1_ += dw1_; w2_ += dw2_; \
        } \
        (pl_)->ph = pe_ & (GL - 1u); (pl_)->o1 = o1_; (pl_)->o2 = o2_; \
    } while (0)

void SH_AUDIO_FN(void **instance, void **ctx)
{
    const float *coef = (const float *)instance[1];
    float *eff        = (float *)ctx[1];
    LhrState *st      = (LhrState *)instance[2];
    int i;

    /* ---- mandatory guard prologue (see effects/gain/gain.c) ------------ */
    unsigned ok = 1;
#ifdef SH_STATE_GUARD
    if (((const uint32_t *)instance[2])[SH_STATE_GUARD_WORD] != SH_STATE_GUARD)
        ok = 0;
#endif
    float fade   = coef[SH_COEFF_BYPASS];
    float tX     = coef[SH_PARAM_XFADE];
    float tBl    = coef[SH_PARAM_BLEED];
    float tWear  = coef[SH_PARAM_WEAR];
    float tTrust = coef[SH_PARAM_TRUST];
    float tRot   = coef[SH_PARAM_ROT];
    float tRing  = coef[SH_PARAM_RING];
    float tTone  = coef[SH_PARAM_TONE];
    float tLev   = coef[SH_PARAM_LEVEL];
    float tWid   = coef[SH_PARAM_WIDTH];
    if (!(fade   >= 0.0f && fade   <= 1.0f))   ok = 0;
    if (!(tX     >= 0.0f && tX     <= 1.001f)) ok = 0;
    if (!(tBl    >= 0.0f && tBl    <= 1.001f)) ok = 0;
    if (!(tWear  >= 0.0f && tWear  <= 1.001f)) ok = 0;
    if (!(tTrust >= 0.0f && tTrust <= 1.001f)) ok = 0;
    if (!(tRot   >= 0.0f && tRot   <= 1.001f)) ok = 0;
    if (!(tRing  >= 0.0f && tRing  <= 1.001f)) ok = 0;
    if (!(tTone  >= 0.0f && tTone  <= 1.001f)) ok = 0;
    if (!(tLev   >= 0.0f && tLev   <= 1.6f))   ok = 0;
    if (!(tWid   >= 0.0f && tWid   <= 1.001f)) ok = 0;

    if (!ok) {
        #pragma UNROLL(1)
        for (i = 0; i < SH_FRAMES; i++) {
            eff[i]                  = 0.0f;
            eff[i + SH_CH_B_OFFSET] = 0.0f;
        }
        return;
    }

    /* ---- self-heal: anything gone wild restarts it ---------------------- */
    {
        float chk = st->ap1 + st->ap2 + st->ap3 + st->hf1 + st->hf2
                  + st->b0l + st->b0b + st->b1l + st->b1b + st->b2l + st->b2b
                  + st->b3l + st->b3b + st->lostE + st->lostT + st->envF
                  + st->envS + st->ivS + st->ivC + st->ivF + st->ivE + st->ivL
                  + st->ivA + st->pz + st->pc + st->f0 + st->mE + st->mT
                  + st->pz2 + st->lastP + st->agree + st->lockAge
                  + st->t1 + st->t2 + st->top + st->gO + st->gR + st->gD;
        if (!(chk > -1.0e7f && chk < 1.0e7f)) st->alive = 0.0f;
    }

    /* the crossfade targets: ORIGINAL .. RECOVERED .. DAMAGED, equal
     * loudness, the other two bleeding in underneath */
    float to, tr, td;
    {
        float x2 = 2.0f * tX, y = x2, sa, sb;
        if (y > 1.0f) y -= 1.0f;
        SINQ(1.0f - y, sa);
        SINQ(y, sb);
        if (x2 <= 1.0f) { to = sa; tr = sb; td = 0.0f; }
        else            { to = 0.0f; tr = sa; td = sb; }
        float bl = tBl;                 /* BLEED 50 = -6 dB under; 100 = all three equal */
        if (to < bl) to = bl;
        if (tr < bl) tr = bl;
        if (td < bl) td = bl;
        /* the three are copies of one note, so where they overlap they add up
         * louder (up to +6 dB) - bring the total back to the dry level */
        float sum = to + tr + td, nl, nrm;
        LOG2(sum, nl);
        EXP2(-nl, nrm);
        to *= nrm; tr *= nrm; td *= nrm;
    }

    /* ---- fresh after init ---------------------------------------------- */
    int fresh = 0;
    if (st->alive != 1.0f) {
        st->alive = 1.0f;
        fresh = 1;
        st->kWear = tWear; st->kTrust = tTrust; st->kRot = tRot;
        st->kTone = tTone; st->kLev = tLev;
        st->ap1 = st->ap2 = st->ap3 = st->hf1 = st->hf2 = 0.0f;
        st->b0l = st->b0b = st->b1l = st->b1b = 0.0f;
        st->b2l = st->b2b = st->b3l = st->b3b = 0.0f;
        st->lostE = st->lostT = st->lostD = 0.0f;
        st->envF = st->envS = 0.0f;
        st->ivS = 0.0f; st->ivC = 1.0f; st->ivF = 0.0f;
        st->ivE = st->ivL = st->ivA = 0.0f;
        st->pz = st->pc = 0.0f; st->f0 = 200.0f;
        st->pz2 = st->lastP = st->agree = 0.0f;
        st->lockAge = 1.0e6f;
        st->mE = st->mT = 0.0f;
        st->t1 = st->t2 = st->top = 0.0f;
        st->gO = to; st->gR = tr; st->gD = td;
        st->blk = 0u;
    }

    uint32_t rnd = st->rng;
    uint32_t blk = st->blk;
    float u;

    /* ---- the archive: is the delay memory there? ------------------------ */
    LhrMem *mem = 0;
    float *ring = 0;
    float *hopTab = 0;
    const float *slot0 = 0;
    {
        uintptr_t dp = (uintptr_t)instance[3];
        if (dp != 0u && (dp & 3u) == 0u) {
            const uint32_t *dd = (const uint32_t *)dp;
            uint32_t b = dd[0], e = dd[1], sz = dd[2];
            if (b >= 0xC0000000u && b < 0xE0000000u && (b & 3u) == 0u
                && e > b && e <= 0xE0000000u && (uint32_t)(e - b) == sz
                && sz >= MEM_BYTES) {
                mem    = (LhrMem *)(uintptr_t)b;
                hopTab = (float *)(uintptr_t)(b + OFF_HOP);
                ring   = (float *)(uintptr_t)(b + OFF_RING);
                slot0  = (const float *)(uintptr_t)(b + OFF_SLOT);
            }
        }
    }
    if (mem) {
        /* its bookkeeping: checked every block, started over if anything in
         * it looks wrong (or the effect was just initialised) */
        uint32_t magic = MEM_MAGIC ^ (uint32_t)(uintptr_t)mem;
        int bad = fresh || mem->magic != magic;
        float chk = mem->evT + mem->evE + mem->mDip + mem->fT + mem->fE
                  + mem->fAmt + mem->fG + mem->sScore + mem->lvNow + mem->nNow
                  + mem->pl[0].g + mem->pl[1].g + mem->pl[2].g + mem->pl[3].g + mem->nLk;
        if (!(chk > -1.0e7f && chk < 1.0e7f)) bad = 1;
        if (mem->evType > EV_SKIP || mem->fMode > FM_GHREQ) bad = 1;
        if (!(mem->evE >= 0.0f && mem->evE <= 1.0f && mem->fE >= 0.0f && mem->fE <= 1.0f))
            bad = 1;
        if (!(mem->evT <= 6.0f && mem->fT <= 6.0f && mem->fAmt >= 0.0f && mem->fAmt <= 1.0f
              && mem->fG >= 0.0f && mem->fG <= 3.5f && mem->mDip >= 0.0f && mem->mDip <= 1.0f
              && mem->ringSc >= 0.0f && mem->ringSc <= 1.0001f
              && mem->width >= 0.0f && mem->width <= 1.0f))
            bad = 1;
        {
            int k;
            #pragma UNROLL(1)
            for (k = 0; k < 4; k++) {
                if (mem->pl[k].state > PL_GHOST) bad = 1;
                if (!(mem->pl[k].g >= 0.0f && mem->pl[k].g <= 1.0f)) bad = 1;
            }
        }
        if (bad) {
            /* nothing recorded, nothing going on, every player off
             * (field by field: a zeroing loop could become a memset call) */
            int k;
            mem->magic = magic;
            mem->wpos = 0u; mem->filled = 0u; mem->rngLo = 0xF491u; mem->rngHi = 0x2545u;
            mem->evType = EV_NONE; mem->rd = 0u; mem->fMode = FM_OFF; mem->fN = 0u;
            mem->sK = mem->sBest = mem->sH0 = mem->sKMax = 0u;
            mem->evT = mem->evE = mem->mDip = mem->fT = 0.0f;
            mem->fE = mem->fAmt = mem->fG = mem->sScore = 0.0f;
            mem->lvNow = mem->nNow = mem->sRand = 0.0f;
            mem->nLk = NNONE;
            mem->ringSc = 1.0f;
            mem->width = (tWid > 0.5f) ? 1.0f : 0.0f;
            #pragma UNROLL(1)
            for (k = 0; k < 4; k++) {
                LhrGrain *gp = &mem->pl[k];
                gp->state = PL_OFF; gp->src = 0u; gp->copyN = 0u; gp->ph = 0u;
                gp->o1 = 0u; gp->o2 = 0u; gp->g = 0.0f; gp->pad = 0u;
            }
        }
        if (mem->filled > RN) mem->filled = RN;
    }

    /* ---- control rate (once per 16-sample block) ------------------------ */
    const float KA = 0.03f;
    float kWear  = st->kWear  + KA * (tWear  - st->kWear);
    float kTrust = st->kTrust + KA * (tTrust - st->kTrust);
    float kRot   = st->kRot   + KA * (tRot   - st->kRot);
    float kTone  = st->kTone  + KA * (tTone  - st->kTone);
    float lev    = st->kLev;

    /* how damaged: WEAR (0..1.2) plus ROT over the first three minutes */
    float rotF = (float)(int32_t)(blk >> 4) * (16.0f * BLOCK_S * 0.0055555556f);  /* /180 s */
    if (rotF > 1.0f) rotF = 1.0f;
    float d = 2.4f * kWear + 2.0f * kRot * rotF;    /* WEAR 50 = the old WEAR 100 */
    if (d > 4.4f) d = 4.4f;
    float d1 = (d > 1.0f) ? 1.0f : d;
    /* past the old top: dx goes 0 -> 1 as WEAR goes 50 -> 100 (or ROT gets
     * it there): longer stucks, farther skips, deeper holes, darker, harsher */
    float dx = (d - 1.2f) * 0.83333333f;
    if (dx < 0.0f) dx = 0.0f;
    if (dx > 1.0f) dx = 1.0f;
    /* the recovery's confidence: c (0..1) and past it, hallucinating (cx) */
    float conf = 3.2f * kTrust;                   /* TRUST 50 = the old TRUST 100 */
    float c  = (conf > 1.0f) ? 1.0f : conf;
    float cx = (conf > 1.0f) ? conf - 1.0f : 0.0f;

    /* bit rot: how much it crinkles, how much it smears */
    float jit = 1.4f * d * (0.55f + 0.45f * d1);          /* ~1.4 d^0.75 */
    {
        float jc = 0.95f + 0.3f * dx;
        if (jit > jc) jit = jc;
    }
    jit *= 0.45f;                                         /* (wide bands, not bins) */
    float smear = 0.5f * d1 * d1 + 0.4f * dx;

    /* the bands that are lost this era, gliding to the next era's set */
    float hole0, hole1, hole2, hole3;
    {
        uint32_t era = blk >> 13;                         /* ~3 s */
        float ef = (float)(int32_t)(blk & 8191u) * 1.2207031e-4f;
        float bl = (ef - 0.85f) * 6.6666667f;
        if (bl < 0.0f) bl = 0.0f;
        bl = bl * bl * (3.0f - 2.0f * bl);
        float prob = 0.32f * d * (0.75f + 0.25f * d);    /* ~0.32 d^1.2 */
        if (prob > 0.7f + 0.1f * dx) prob = 0.7f + 0.1f * dx;
        float hv[8];
        int k;
        for (k = 0; k < 8; k++) {
            uint32_t h = (era + (uint32_t)(k >> 2)) * 0x9E3779B1u
                       + (uint32_t)(k & 3) * 0x85EBCA77u + 0x401e5u;
            HASH32(h);
            float g = 1.0f;
            if (H_UNI(h) < prob) {
                uint32_t h2 = h ^ 0x5bd1e995u;
                HASH32(h2);
                g = 1.0f - (0.4f + 0.25f * H_UNI(h2) + 0.2f * dx);  /* keeps 35-60% (15-40% past the old top) */
            }
            hv[k] = g;
        }
        hole0 = hv[0] + bl * (hv[4] - hv[0]);
        hole1 = hv[1] + bl * (hv[5] - hv[1]);
        hole2 = hv[2] + bl * (hv[6] - hv[2]);
        hole3 = hv[3] + bl * (hv[7] - hv[3]);
    }

    /* the crinkle: each band's level wavers in quick fades, a new value every
     * 23 ms, eased in and out - from a hash of the time, so it needs no memory.
     * (Not a fast flicker: that sounds like a struggling computer, not decay.) */
    float cn0a, cn1a, cn2a, cn3a, cn0b, cn1b, cn2b, cn3b;
    {
        uint32_t hop = blk >> 6;
        float fa = (float)(int32_t)(blk & 63u) * 0.015625f, fb = fa + 0.015625f;
        fa = fa * fa * (3.0f - 2.0f * fa);
        fb = fb * fb * (3.0f - 2.0f * fb);
        float n[8];
        int k;
        for (k = 0; k < 8; k++) {
            uint32_t h = (hop + (uint32_t)(k >> 2)) * 0x27d4eb2fu
                       + (uint32_t)(k & 3) * 0x165667b1u + 0x5eedu;
            HASH32(h);
            n[k] = 2.0f * H_UNI(h) - 1.0f;
        }
        cn0a = n[0] + fa * (n[4] - n[0]); cn0b = n[0] + fb * (n[4] - n[0]);
        cn1a = n[1] + fa * (n[5] - n[1]); cn1b = n[1] + fb * (n[5] - n[1]);
        cn2a = n[2] + fa * (n[6] - n[2]); cn2b = n[2] + fb * (n[6] - n[2]);
        cn3a = n[3] + fa * (n[7] - n[3]); cn3b = n[3] + fb * (n[7] - n[3]);
    }

    /* decisions, every 0.19 s: a thin stretch, a mistake, an invention */
    float lostT = st->lostT - 1.0f, lostD = st->lostD;
    float mT = st->mT - 1.0f;
    float ivL = st->ivL - 1.0f, ivF = st->ivF, ivA = st->ivA;
    if (lostT < -1.0f) lostT = -1.0f;
    if (mT < -1.0f) mT = -1.0f;
    if (ivL < -1.0e6f) ivL = -1.0e6f;
    /* a new grain player's phase: player k's grains start on blocks 16k, 16k+64,
     * ... so no two players ever line their grains up in the same block */
#define GPH0(k_) ((((blk - 16u * (k_)) & 63u)) << 4)

    /* (a repair, when the recovery notices: borrow a passage from earlier in
     * the archive - the search for one runs over the next few blocks - or
     * carry on what was there, a ghost of the moment before) */
#define FILL_START(amt_, len_) do { \
        mem->fAmt = ((amt_) > 1.0f) ? 1.0f : (amt_); \
        mem->fT = (len_) * TSC; \
        mem->lvNow = st->envF; \
        mem->fMode = FM_OFF; \
        RNG_STEP(rnd); \
        if (mem->filled >= 33075u && RNG_UNI(rnd) < 0.25f + 0.65f * c) { \
            uint32_t km_ = (mem->filled >> HOPSH) - 1u; \
            if (km_ > 126u) km_ = 126u; \
            if (km_ >= 18u) { \
                mem->sH0 = mem->wpos >> HOPSH; mem->sKMax = km_; mem->sK = 18u; \
                mem->sBest = 255u; mem->sScore = 4.0f;   /* none yet (0xFFFFFFFF would read as NaN) */ \
                mem->nNow = (st->lockAge < 0.3f * BLOCKS_PER_S) ? mem->nLk : NNONE; \
                RNG_STEP(rnd); \
                mem->sRand = (RNG_UNI(rnd) < 0.6f * cx) ? 1.0f : 0.0f; \
                mem->fMode = FM_SEARCH; \
            } \
        } \
        if (mem->fMode == FM_OFF) { mem->sH0 = mem->wpos >> HOPSH; mem->fMode = FM_GHREQ; } \
    } while (0)

    float mdip = 1.0f;
    float wantAmt = -1.0f, wantLen = 0.0f;
    int wantMis = 0;
    if ((blk & 511u) == 0u) {
        RNG_STEP(rnd); u = RNG_UNI(rnd);
        int idle = (lostT <= 0.0f) && st->lostE < 0.01f     /* the last thin stretch all gone */
                && (!mem || (mem->evType == EV_NONE && mem->evE <= 0.0f));
        float pEv = mem ? 0.3f : 0.1125f;
        if (idle && u < pEv * d * d1 * (0.6f + 0.4f * d1)) {
            RNG_STEP(rnd); float u1 = RNG_UNI(rnd);
            RNG_STEP(rnd); float u3 = RNG_UNI(rnd);
            int type = 0;                        /* 0 LOST, 1 STUCK, 2 SKIP */
            if (mem) type = (u1 < 0.42f) ? 0 : (u1 < 0.72f) ? 1 : 2;
            int pk = -1;
            if (type == 1) {
                int k;
                if (mem->filled >= GW + 64u)
                    #pragma UNROLL(1)
                    for (k = 0; k < 3; k++) if (mem->pl[k].state == PL_OFF) { pk = k; break; }
                if (pk < 0) {
                    /* all three still ringing: skip instead, and make room */
                    int q = 0;
                    #pragma UNROLL(1)
                    for (k = 1; k < 3; k++) if (mem->pl[k].g < mem->pl[q].g) q = k;
                    if (mem->pl[q].state == PL_RING) mem->pl[q].state = PL_DYING;
                    type = 2;
                }
            }
            float back = 0.0f;
            if (type == 2) {
                RNG_STEP(rnd);
                back = (0.08f + 0.42f * RNG_UNI(rnd)) * (1.0f + 4.0f * dx) * FS;   /* up to 2.5 s back */
                if ((float)(int32_t)mem->filled < back + 64.0f) type = 0;
            }
            float evLen;
            if (type == 0) {
                RNG_STEP(rnd); lostD = 0.3f + 0.3f * RNG_UNI(rnd) + 0.15f * dx;   /* keeps 40-70% (25-55%) */
                lostT = (0.05f + 0.4f * u3 * (0.5f + d1)) * BLOCKS_PER_S;
                evLen = lostT;
            } else if (type == 1) {
                LhrGrain *gp = &mem->pl[pk];
                evLen = (0.15f + 1.0f * u3) * (1.0f + 2.0f * dx) * BLOCKS_PER_S;
                mem->evType = EV_STUCK; mem->evT = evLen * TSC;
                gp->state = PL_STUCK; gp->src = (mem->wpos - GW) & RMASK;
                gp->copyN = 0u; gp->ph = GPH0((uint32_t)pk);
                RNG_STEP(rnd); gp->o1 = rnd >> 21; RNG_STEP(rnd); gp->o2 = rnd >> 21;
                gp->g = 0.0f;
            } else {
                evLen = (0.1f + 0.4f * u3) * (1.0f + 2.0f * dx) * BLOCKS_PER_S;
                mem->evType = EV_SKIP; mem->evT = evLen * TSC;
                mem->rd = (mem->wpos - (uint32_t)(int32_t)back) & RMASK;
            }
            /* does the recovery notice? (cautious: less often; bold: nearly always) */
            if (mem && mem->fMode == FM_OFF && st->envF > 0.003f) {
                float nP = (type == 0) ? 1.0f : (type == 1) ? 0.35f + 0.6f * c : 0.25f + 0.6f * c;
                float amt = (type == 0) ? 0.45f + 0.55f * c : 0.6f + 0.4f * c;
                RNG_STEP(rnd);
                if (RNG_UNI(rnd) < nP) { wantAmt = amt; wantLen = evLen + 24.0f; }
            }
        }
        RNG_STEP(rnd); u = RNG_UNI(rnd);
        if (mT <= 0.0f && (!mem || st->mE < 0.01f)
                && u < (0.004f + 0.02f * c + 0.05f * cx) * (0.3f + d1)) {
            RNG_STEP(rnd);
            mT = (0.1f + 0.3f * RNG_UNI(rnd)) * BLOCKS_PER_S;
            if (mem) {
                /* with the archive, a mistake is a real "repair": music taken
                 * for damage and replaced (when nothing else is going on) */
                mem->mDip = 1.0f;
                if (mem->fMode == FM_OFF && st->envF > 0.003f && mem->evType == EV_NONE
                        && lostT <= 0.0f && wantAmt < 0.0f) {
                    wantAmt = 0.6f + 0.4f * c; wantLen = mT; wantMis = 1;
                }
            }
        }
        RNG_STEP(rnd); u = RNG_UNI(rnd);
        float pInv = (c * (0.6f + 0.4f * c) * 0.2f + 0.45f * cx)
                   * (0.25f + d1) * 0.75f;
        if (ivL < -0.2f * BLOCKS_PER_S && u < pInv && st->envF > 0.01f
                && st->lockAge < 1.5f * BLOCKS_PER_S) {   /* a note it heard clearly, lately */
            RNG_STEP(rnd); float u1 = RNG_UNI(rnd);
            RNG_STEP(rnd); float u2 = RNG_UNI(rnd);
            RNG_STEP(rnd); float u3 = RNG_UNI(rnd);
            RNG_STEP(rnd); float u4 = RNG_UNI(rnd);
            float ratio;
            if (u1 < 0.5f * cx) {                    /* hallucinating: stranger */
                int k = (int)(u2 * 6.0f);
                ratio = k == 0 ? 1.414f : k == 1 ? 1.78f : k == 2 ? 2.5f
                      : k == 3 ? 0.75f : k == 4 ? 1.2f : 0.667f;
            } else {
                int k = (int)(u2 * 7.0f);
                ratio = k == 0 ? 2.0f : k == 1 ? 3.0f : k == 2 ? 1.5f
                      : k == 3 ? 0.5f : k == 4 ? 2.01f : k == 5 ? 1.333f : 4.0f;
            }
            float f = st->f0 * ratio * (1.0f + 0.006f * (u3 - 0.5f));
            if (f > 40.0f && f < 3000.0f) {
                float db;
                float ex = -(13.0f + 13.0f * u4) * 0.16609640f + 7.0f * cx * 0.16609640f;
                if (ex > 0.0f) ex = 0.0f;          /* never louder than the note itself */
                EXP2(ex, db);
                ivF = f;
                ivA = db;              /* relative: it follows the note's level */
                ivL = (0.6f + 3.0f * u3) * (1.0f + 1.5f * cx) * BLOCKS_PER_S;
                if (ivL > 8.0f * BLOCKS_PER_S) ivL = 8.0f * BLOCKS_PER_S;
            }
        }
    }
    if (mem) {
        if (wantAmt >= 0.0f) {
            FILL_START(wantAmt, wantLen);
            if (wantMis && mem->fMode != FM_OFF) mem->mDip = 0.0f;
        }
        mdip = mem->mDip;
    }
    /* thin stretches and mistakes come and go as quick fades
     * (~30 ms in, ~50 ms out), never as a crackle */
    float lostTgt = (lostT > 0.0f) ? 1.0f : 0.0f;
    float lostE = st->lostE + ((lostTgt > st->lostE) ? 0.012f : 0.007f) * (lostTgt - st->lostE);
    float mTgt = (mT > 0.0f) ? 1.0f : 0.0f;
    float mE = st->mE + ((mTgt > st->mE) ? 0.012f : 0.007f) * (mTgt - st->mE);
    if (lostE < 1.0e-6f) lostE = 0.0f;        /* no denormals */
    if (mE < 1.0e-6f) mE = 0.0f;

    /* damaged lane: band gains, crinkle, thinness */
    float jl = jit;
    /* recovered lane: patched bands, half the crinkle, fills the thin stretch */
    float patch = 0.45f + 0.6f * c + 0.3f * cx;
    if (patch > 1.0f) patch = 1.0f;
    float jr = 0.5f * jl;
    float fill = (0.72f + 0.88f * c);
    if (fill > 1.0f) fill = 1.0f;
    /* these glide across the block too, from last block's values to this one's
     * (a level that steps every 16 samples buzzes) */
    float lE0 = st->lostE, mE0 = st->mE;
    float gLD  = 1.0f - lostD * lE0;
    float gLDb = 1.0f - lostD * lostE;
    float gLR  = (1.0f - lostD * lE0 * (1.0f - fill)) * (1.0f - 0.4f * mE0 * mdip);
    float gLRb = (1.0f - lostD * lostE * (1.0f - fill)) * (1.0f - 0.4f * mE * mdip);
    float lft  = 0.22f * c * (1.0f - mE0 * mdip);
    float lftb = 0.22f * c * (1.0f - mE * mdip);
    float dLD = (gLDb - gLD) * 0.0625f, dLR = (gLRb - gLR) * 0.0625f;
    float dlf = (lftb - lft) * 0.0625f;
    float rh0 = 1.0f - (1.0f - hole0) * (1.0f - patch);
    float rh1 = 1.0f - (1.0f - hole1) * (1.0f - patch);
    float rh2 = 1.0f - (1.0f - hole2) * (1.0f - patch);
    float rh3 = 1.0f - (1.0f - hole3) * (1.0f - patch);
    /* per-band gain minus one, at the start and end of this block */
    float dg0a = (hole0 * (1.0f + jl * cn0a) - 1.0f) * BQ, dg0b = (hole0 * (1.0f + jl * cn0b) - 1.0f) * BQ;
    float dg1a = (hole1 * (1.0f + jl * cn1a) - 1.0f) * BQ, dg1b = (hole1 * (1.0f + jl * cn1b) - 1.0f) * BQ;
    float dg2a = (hole2 * (1.0f + jl * cn2a) - 1.0f) * BQ, dg2b = (hole2 * (1.0f + jl * cn2b) - 1.0f) * BQ;
    float dg3a = (hole3 * (1.0f + jl * cn3a) - 1.0f) * BQ, dg3b = (hole3 * (1.0f + jl * cn3b) - 1.0f) * BQ;
    float rg0a = (rh0 * (1.0f + jr * cn0a) - 1.0f) * BQ, rg0b = (rh0 * (1.0f + jr * cn0b) - 1.0f) * BQ;
    float rg1a = (rh1 * (1.0f + jr * cn1a) - 1.0f) * BQ, rg1b = (rh1 * (1.0f + jr * cn1b) - 1.0f) * BQ;
    float rg2a = (rh2 * (1.0f + jr * cn2a) - 1.0f) * BQ, rg2b = (rh2 * (1.0f + jr * cn2b) - 1.0f) * BQ;
    float rg3a = (rh3 * (1.0f + jr * cn3a) - 1.0f) * BQ, rg3b = (rh3 * (1.0f + jr * cn3b) - 1.0f) * BQ;
    const float IN16 = 0.0625f;
    float dd0 = (dg0b - dg0a) * IN16, dd1 = (dg1b - dg1a) * IN16;
    float dd2 = (dg2b - dg2a) * IN16, dd3 = (dg3b - dg3a) * IN16;
    float dr0 = (rg0b - rg0a) * IN16, dr1 = (rg1b - rg1a) * IN16;
    float dr2 = (rg2b - rg2a) * IN16, dr3 = (rg3b - rg3a) * IN16;

    /* the highs fading (damaged and, mostly, recovered) */
    float fcH = 800.0f + 15000.0f * (1.0f - 0.8f * d1) - 2300.0f * dx;
    float cH;
    ONEPOLE(fcH * 1.4247585e-4f, cH);
    /* TONE: 700 Hz * 20^k (capped at 9 kHz), plus a soft top at 7 kHz */
    float tHz;
    EXP2(4.3219281f * kTone, tHz);
    tHz *= 700.0f;
    float cT;
    ONEPOLE(tHz * 1.4247585e-4f, cT);
    const float CTOP = 0.63113738f;

    /* ---- the archive, this block ----------------------------------------
     * write what came in; play what went wrong (SKIP, STUCK, what's still
     * ringing) into the copy the damage works on; and the repair, if any */
    float xin[SH_FRAMES], fb[SH_FRAMES], gb[SH_FRAMES];
    #pragma UNROLL(1)
    for (i = 0; i < SH_FRAMES; i++) {
        xin[i] = 0.5f * (eff[i] + eff[i + SH_CH_B_OFFSET]);
        fb[i] = 0.0f;
    }
    float fw = 0.0f, dfw = 0.0f;
    if (mem) {
        uint32_t mrng = (mem->rngLo & 0xFFFFu) | ((mem->rngHi & 0xFFFFu) << 16);
        uint32_t w = mem->wpos & RMASK;
        #pragma UNROLL(1)
        for (i = 0; i < SH_FRAMES; i++) {
            float q = xin[i];
            if (!(q >= -AMAX && q <= AMAX))                 /* clipped at +-4; NaN -> 0 */
                q = (q > AMAX) ? AMAX : (q < -AMAX) ? -AMAX : 0.0f;
            ring[(w + (uint32_t)i) & RMASK] = q;
        }
        w = (w + SH_FRAMES) & RMASK;
        mem->wpos = w;
        if (mem->filled < RN) mem->filled += SH_FRAMES;
        /* every 23 ms: what that hop was (its note, if it heard one clearly,
         * and its level) - what the borrowing looks for */
        if ((w & 1023u) == 0u) {
            uint32_t h = ((w - 1u) >> HOPSH) & (NHOP - 1u);
            hopTab[2u * h] = (st->lockAge < 0.3f * BLOCKS_PER_S && st->envF > 0.003f)
                           ? mem->nLk : NNONE;
            hopTab[2u * h + 1u] = st->envF;
        }

        /* the event and its edges (25 ms in, 25 ms out) */
        uint32_t evType = mem->evType;
        float evT = mem->evT * TUN - 1.0f;
        if (evT < -1.0f) evT = -1.0f;
        float e0 = mem->evE;
        float eT = (evType != EV_NONE && evT > 0.0f) ? 1.0f : 0.0f;
        float e1 = e0 + ((eT > e0) ? 0.0145f : -0.0145f);
        if (e1 > 1.0f) e1 = 1.0f;
        if (e1 < 0.0f) e1 = 0.0f;
        if (eT > e0 && e1 > eT) e1 = eT;
        float de = (e1 - e0) * IN16;
        mem->evT = evT * TSC;
        mem->evE = e1;

        /* SKIP: back a moment, replaying it */
        if (evType == EV_SKIP) {
            uint32_t rd = mem->rd & RMASK;
            float e = e0;
            #pragma UNROLL(1)
            for (i = 0; i < SH_FRAMES; i++) {
                float sv = ring[(rd + (uint32_t)i) & RMASK];
                xin[i] += e * (sv - xin[i]);
                e += de;
            }
            mem->rd = (rd + SH_FRAMES) & RMASK;
            if (evT <= 0.0f && e1 <= 0.0f) mem->evType = EV_NONE;
        }

        /* the stuck moments: copied out of the archive a little each block
         * (it plays from the archive meanwhile: the same samples) */
        {
            int k;
            #pragma UNROLL(1)
            for (k = 0; k < 3; k++) {
                LhrGrain *gp = &mem->pl[k];
                if (gp->state == PL_OFF || gp->copyN >= GW) continue;
                float *sl = (float *)(uintptr_t)((uintptr_t)slot0 + (uint32_t)k * SLOT_STR);
                uint32_t cn = gp->copyN & (GW - 1u), sr = gp->src;
                int j;
                #pragma UNROLL(1)
                for (j = 0; j < 128; j++)
                    sl[cn + (uint32_t)j] = ring[(sr + cn + (uint32_t)j) & RMASK];
                gp->copyN = cn + 128u;
            }
        }
        /* the repair: looking for a passage to borrow (32 hops a block) */
        if (mem->fMode == FM_SEARCH) {
            uint32_t k = mem->sK, kEnd = k + 32u;
            if (kEnd > mem->sKMax + 1u) kEnd = mem->sKMax + 1u;
            float lv = mem->lvNow, iv, nNow = NDEC(mem->nNow);
            RECIP(lv + 1.0e-4f, iv);
            #pragma UNROLL(1)
            for (; k < kEnd; k++) {
                uint32_t h = (mem->sH0 - k) & (NHOP - 1u);
                float hn = NDEC(hopTab[2u * h]), hl = hopTab[2u * h + 1u];
                uint32_t hh = k * 0x9E3779B1u + mem->sH0 * 0x85EBCA77u + 0xb0u;
                HASH32(hh);
                float r = H_UNI(hh), sc;
                if (mem->sRand > 0.5f) sc = r;                 /* hallucinating: anything */
                else {
                    float dn = hn - nNow;
                    if (dn < 0.0f) dn = -dn;
                    if (hn < -500.0f || nNow < -500.0f) dn = 6.0f;
                    if (dn > 12.0f) dn = 12.0f;
                    float lr = (hl - lv) * iv;
                    if (lr < 0.0f) lr = -lr;
                    if (lr > 4.0f) lr = 4.0f;
                    sc = dn + 2.0f * lr + 0.7f * r;
                }
                if (hl < 0.15f * lv) sc += 50.0f;              /* never borrow silence */
                if (!(hl >= 0.0f && hl < 100.0f && hn > -2000.0f && hn < 200.0f)) sc = 1.0e9f;
                if (sc * SSC < mem->sScore) { mem->sScore = sc * SSC; mem->sBest = k; }
            }
            mem->sK = k;
            if (k > mem->sKMax) {
                if (mem->sBest <= 126u && mem->sScore < 40.0f * SSC) {
                    uint32_t h = (mem->sH0 - mem->sBest) & (NHOP - 1u);
                    /* loudness matched - against the louder of that hop and
                     * the next (the passage plays on into it), and never
                     * pushed more than +3.5 dB */
                    float hl = hopTab[2u * h + 1u], ih, fg;
                    float hl2 = hopTab[2u * ((h + 1u) & (NHOP - 1u)) + 1u];
                    if (hl2 > hl && hl2 < 100.0f) hl = hl2;
                    RECIP(hl + 1.0e-4f, ih);
                    fg = lv * ih;
                    if (fg < 0.3f) fg = 0.3f;
                    if (fg > 1.5f) fg = 1.5f;
                    mem->fG = fg;
                    mem->fN = ((mem->sH0 - mem->sBest) << HOPSH) & RMASK;
                    mem->fMode = FM_BORROW;
                } else mem->fMode = FM_GHREQ;   /* nothing like it: carry on what was there */
            }
        }
        /* a ghost: the moment just before the damage, held and fading */
        if (mem->fMode == FM_GHREQ) {
            LhrGrain *gp = &mem->pl[3];
            mem->fMode = FM_OFF;
            if (mem->filled >= GW + 64u) {
                gp->state = PL_GHOST;
                gp->src = ((mem->sH0 << HOPSH) - GW) & RMASK;
                gp->copyN = 0u; gp->ph = GPH0(3u);
                RNG_STEP(mrng); gp->o1 = mrng >> 21; RNG_STEP(mrng); gp->o2 = mrng >> 21;
                gp->g = 0.0f;
                mem->fG = 1.0f; mem->fMode = FM_GHOST;
            }
        }
        /* every grain player, one block - STUCK, what's still RINGING, and the
         * repair's ghost - in one pass, then mixed by what each is doing:
         * STUCK is crossfaded in over the live input (when it lets go it
         * doesn't stop, it rings on underneath, fading over RING) */
        {
            float rdc, rs;
            EXP2(-4.9068906f * tRing, rs);                /* 1 / (30^k s) */
            EXP2(-3.6156876e-3f * rs, rdc);              /* -60 dB over 30^k s */
            float sb[SH_FRAMES], rsum[SH_FRAMES];
            float scc = 0.0f, sdcc = 0.0f;
            int haveStuck = 0, k;
            /* several things ringing at once add up: hold the lot under 0.9
             * (a smooth gain on all of them, gliding over ~7 ms) */
            float rq0 = mem->ringSc, rq1, gsum = 0.0f;
            #pragma UNROLL(1)
            for (k = 0; k < 3; k++)
                if (mem->pl[k].state != PL_OFF) gsum += mem->pl[k].g;
            {
                float tq = 1.0f, ig;
                if (gsum > 0.9f) { RECIP(gsum, ig); tq = 0.9f * ig; }
                rq1 = rq0 + 0.05f * (tq - rq0);
            }
            float rq = rq0, drq = (rq1 - rq0) * IN16;
            mem->ringSc = rq1;
            #pragma UNROLL(1)
            for (i = 0; i < SH_FRAMES; i++) { rsum[i] = 0.0f; sb[i] = 0.0f; }
            #pragma UNROLL(1)
            for (k = 0; k < 4; k++) {
                LhrGrain *gp = &mem->pl[k];
                uint32_t stt = gp->state;
                if (stt == PL_OFF) continue;
                const float *sl = slot0;
                if (k == 3) {
                    if (stt != PL_GHOST || mem->fMode != FM_GHOST) { gp->state = PL_OFF; continue; }
                    gp->copyN = 0u;                      /* the ghost plays from the archive */
                } else {
                    if (stt == PL_GHOST) { gp->state = PL_OFF; continue; }
                    sl = (const float *)(uintptr_t)((uintptr_t)slot0 + (uint32_t)k * SLOT_STR);
                    if (stt == PL_STUCK && (haveStuck || evType != EV_STUCK)) {
                        stt = PL_RING; gp->state = PL_RING;
                        if (gp->g < 0.3f) gp->g = 0.6f;
                    }
                }
                float *ob = (stt == PL_STUCK) ? sb : gb;
                GRAIN_BLOCK(gp, sl, ob);
                if (stt == PL_STUCK) {
                    haveStuck = 1;
                    if (evT <= 0.0f) gp->g = 0.6f;          /* letting go */
                    float g = gp->g;
                    scc = e0 + (1.0f - e0) * g * rq0;
                    sdcc = (e1 + (1.0f - e1) * g * rq1 - scc) * IN16;
                    if (evT <= 0.0f && e1 <= 0.0f) { gp->state = PL_RING; mem->evType = EV_NONE; }
                } else if (stt == PL_GHOST) {
                    float fg = mem->fG;
                    #pragma UNROLL(1)
                    for (i = 0; i < SH_FRAMES; i++) fb[i] = gb[i] * fg;
                    mem->fG = fg * 0.99874766f;              /* fades over 2 s */
                } else {
                    float g0 = gp->g;
                    float g1 = g0 * ((stt == PL_RING) ? rdc : 0.85f);
                    float gg = g0, dg = (g1 - g0) * IN16;
                    #pragma UNROLL(1)
                    for (i = 0; i < SH_FRAMES; i++) { rsum[i] += gb[i] * gg; gg += dg; }
                    gp->g = g1;
                    if (g1 < 1.0e-3f) { gp->state = PL_OFF; gp->g = 0.0f; }
                }
            }
            if (!haveStuck && evType == EV_STUCK) mem->evType = EV_NONE;
            {
                float e = e0;
                #pragma UNROLL(1)
                for (i = 0; i < SH_FRAMES; i++) {
                    float v = xin[i];
                    if (haveStuck) { v = v * (1.0f - e) + sb[i] * scc; scc += sdcc; e += de; }
                    xin[i] = v + rsum[i] * rq;
                    rq += drq;
                }
            }
        }

        /* the repair, sounding: faded in and out like the damage (25 ms) */
        {
            float fT = mem->fT * TUN - 1.0f;
            if (fT < -1.0f) fT = -1.0f;
            uint32_t fm = mem->fMode;
            float f0e = mem->fE;
            float fTg = ((fm == FM_GHOST || fm == FM_BORROW) && fT > 0.0f) ? 1.0f : 0.0f;
            float f1e = f0e + ((fTg > f0e) ? 0.0145f : -0.0145f);
            if (f1e > 1.0f) f1e = 1.0f;
            if (f1e < 0.0f) f1e = 0.0f;
            if (fTg > f0e && f1e > fTg) f1e = fTg;
            if (fm == FM_BORROW) {
                uint32_t n = mem->fN & RMASK;
                float fg = mem->fG;
                #pragma UNROLL(1)
                for (i = 0; i < SH_FRAMES; i++)
                    fb[i] = ring[(n + (uint32_t)i) & RMASK] * fg;
                mem->fN = (n + SH_FRAMES) & RMASK;
            }
            fw = f0e * mem->fAmt;
            dfw = (f1e * mem->fAmt - fw) * IN16;
            if (fm == FM_OFF || fm == FM_SEARCH) { fw = 0.0f; dfw = 0.0f; }
            if ((fm == FM_GHOST || fm == FM_BORROW) && fT <= 0.0f && f1e <= 0.0f) {
                mem->fMode = FM_OFF; mem->pl[3].state = PL_OFF;
            }
            if (fm == FM_SEARCH && fT <= 0.0f) mem->fMode = FM_OFF;
            mem->fT = fT * TSC;
            mem->fE = f1e;
        }
        mem->rngLo = mrng & 0xFFFFu; mem->rngHi = mrng >> 16;
    }

    /* the grain smoothed: fresh attacks come in as a ghost of themselves.
     * Its two levels follow the incoming note (measured here, before the
     * samples run) and its gain glides across the block from the last value
     * to the new one, so it never steps, grits or buzzes */
    float jn = jit * 1.75f;
    if (jn > 1.0f) jn = 1.0f;
    float atkS = 0.02f + 0.04f * (1.0f - jn);
    float envF = st->envF, envS = st->envS;
    float smA, smB;
    SMG(envF, envS, smA);
    {
        float pk = 0.0f;
        for (i = 0; i < SH_FRAMES; i++) {
            float v = xin[i];
            if (v < 0.0f) v = -v;
            if (v > pk) pk = v;
        }
        if (pk > envF) envF = pk; else envF *= 0.9985f;
        if (pk > envS) envS += atkS * (pk - envS);
        if (envS > envF) envS = envF;
        if (envF < 1.0e-9f) envF = 0.0f;
        if (envS < 1.0e-9f) envS = 0.0f;
    }
    SMG(envF, envS, smB);
    float smG = smA, dsm = (smB - smA) * IN16;

    /* the invention's oscillator */
    float ivS = st->ivS, ivC = st->ivC, ivE = st->ivE;
    float wsn, wcs;
    SINCOS(ivF * 1.4247585e-4f, wsn, wcs);
    {
        float m = ivS * ivS + ivC * ivC;
        if (m < 0.25f || m > 4.0f) { ivS = 0.0f; ivC = 1.0f; }
        else { float g = 1.5f - 0.5f * m; ivS *= g; ivC *= g; }
    }
    float ivTgt = (ivL > 0.0f) ? 1.0f : 0.0f;
    float ivAm = ivA * st->envS;             /* never outlives the note */

    /* the crossfade, glided across the block */
    float gO = st->gO, gR = st->gR, gD = st->gD;
    float gO1 = gO + KA * (to - gO), gR1 = gR + KA * (tr - gR), gD1 = gD + KA * (td - gD);
    float dgO = (gO1 - gO) * IN16, dgR = (gR1 - gR) * IN16, dgD = (gD1 - gD) * IN16;

    /* past the old top the damage eats a lot of level: give some back
     * (up to +3.5 dB on the DAMAGED copy) */
    const float mkD = 1.0f + 0.5f * dx;

    /* ---- per sample ------------------------------------------------------ */
    float ap1 = st->ap1, ap2 = st->ap2, ap3 = st->ap3;
    float hf1 = st->hf1, hf2 = st->hf2;
    float b0l = st->b0l, b0b = st->b0b, b1l = st->b1l, b1b = st->b1b;
    float b2l = st->b2l, b2b = st->b2b, b3l = st->b3l, b3b = st->b3b;
    float pz = st->pz, pc = st->pc, f0 = st->f0;
    float pz2 = st->pz2, lastP = st->lastP, agree = st->agree;
    float lockAge = st->lockAge + 1.0f;
    if (lockAge > 1.0e6f) lockAge = 1.0e6f;
    float t1 = st->t1, t2 = st->t2, top = st->top;
    float nLk = -1000.0f;
    if (mem) nLk = NDEC(mem->nLk);
    float g0 = dg0a, g1 = dg1a, g2 = dg2a, g3 = dg3a;
    float r0 = rg0a, r1 = rg1a, r2 = rg2a, r3 = rg3a;

    /* WIDTH: MONO .. STEREO, a 17 ms crossfade (without the delay memory it
     * just switches) */
    float wdT = (tWid > 0.5f) ? 1.0f : 0.0f;
    float wd = wdT, dwd = 0.0f;
    if (mem) {
        float w0 = mem->width, w1 = wdT;
        if (w1 > w0 + 0.020833334f) w1 = w0 + 0.020833334f;
        if (w1 < w0 - 0.020833334f) w1 = w0 - 0.020833334f;
        wd = w0; dwd = (w1 - w0) * 0.0625f;
        mem->width = w1;
    }

    for (i = 0; i < SH_FRAMES; i++) {
        float a = eff[i];
        float b = eff[i + SH_CH_B_OFFSET];
        float x = 0.5f * (a + b);                 /* the input, mono */
        float xa = x + wd * (a - x);              /* ORIGINAL: mono, or as wide as it came */
        float xb = x + wd * (b - x);
        wd += dwd;
        float xd = xin[i];                        /* ...and what the archive gave back */

        /* smear: three fixed all-passes, mixed in by damage */
        float y1 = 0.6f * xd + ap1;  ap1 = xd - 0.6f * y1;
        float y2 = 0.45f * y1 + ap2; ap2 = y1 - 0.45f * y2;
        float y3 = 0.3f * y2 + ap3; ap3 = y2 - 0.3f * y3;
        float xs = xd + smear * (y3 - xd);

        /* the highs fading */
        hf1 += cH * (xs - hf1);
        hf2 += cH * (hf1 - hf2);
        float xl = hf2;

        /* the four bands */
        b0l += BF0 * b0b; { float t = xl - b0l - BQ * b0b; b0b += BF0 * t; }
        b1l += BF1 * b1b; { float t = xl - b1l - BQ * b1b; b1b += BF1 * t; }
        b2l += BF2 * b2b; { float t = xl - b2l - BQ * b2b; b2b += BF2 * t; }
        b3l += BF3 * b3b; { float t = xl - b3l - BQ * b3b; b3b += BF3 * t; }

        /* DAMAGED: lost bands, crinkle, thin stretches */
        float dmg = (xl + g0 * b0b + g1 * b1b + g2 * b2b + g3 * b3b) * gLD;
        /* RECOVERED: patched, smoothed, lifted, filled */
        float rec = (xl + lft * (xs - xl) + r0 * b0b + r1 * b1b + r2 * b2b + r3 * b3b)
                  * gLR;
        gLD += dLD; gLR += dLR; lft += dlf;
        g0 += dd0; g1 += dd1; g2 += dd2; g3 += dd3;
        r0 += dr0; r1 += dr1; r2 += dr2; r3 += dr3;
        rec *= smG;
        smG += dsm;
        /* the repair: a borrowed passage, or a ghost of what was there */
        rec += fw * (fb[i] - rec);
        fw += dfw;

        /* what note it hears: zero crossings of the recovered copy, low-passed
         * to the bass (~250 Hz, two poles); a pitch only counts once three
         * periods in a row agree within 4% */
        float pzOld = pz2;
        pz  += 0.025f * (rec - pz);              /* ~180 Hz */
        pz2 += 0.025f * (pz - pz2);
        pc += 1.0f;
        if (pzOld < 0.0f && pz2 >= 0.0f) {
            float dp = pc - lastP;
            if (dp < 0.0f) dp = -dp;
            agree = (dp < 0.05f * pc) ? agree + 1.0f : 0.0f;
            lastP = pc;
            if (agree >= 2.0f && pc > 14.0f && pc < 1100.0f) {
                /* snapped to the nearest real note (A440) */
                float ip, lg, fs;
                RECIP(pc, ip);
                LOG2(FS * ip * 2.2727273e-3f, lg);           /* /440 */
                float n = 12.0f * lg;
                int ni = (int)(n + ((n >= 0.0f) ? 0.5f : -0.5f));
                EXP2((float)ni * 0.083333333f, fs);
                f0 = 440.0f * fs;
                nLk = (float)ni;
                lockAge = 0.0f;
            }
            if (agree > 8.0f) agree = 8.0f;
            pc = 0.0f;
        }
        if (pc > 4000.0f) pc = 4000.0f;

        /* the invention: a quiet tone that was never there */
        float ns = ivS * wcs + ivC * wsn;
        ivC = ivC * wcs - ivS * wsn;
        ivS = ns;
        ivE += 1.8896447e-4f * (ivTgt - ivE);
        float ie = ivE * 1.5f;
        if (ie > 1.0f) ie = 1.0f;
        rec += ivS * ivAm * ie;

        /* the mix: TONE and a soft top on the made versions only */
        gO += dgO; gR += dgR; gD += dgD;
        float made = gR * rec + gD * dmg * mkD;
        t1 += cT * (made - t1);
        t2 += cT * (t1 - t2);
        top += CTOP * (t2 - top);
        float wa = gO * xa + top;                /* RECOVERED and DAMAGED in the middle */
        float wb = gO * xb + top;

        /* level, bypass */
        lev += 0.002f * (tLev - lev);
        float oa = wa * lev;
        float ob = wb * lev;
        oa = a + fade * (oa - a);
        ob = b + fade * (ob - b);

        /* mandatory output clamp: scrubs NaN, Inf and torn reads */
        if (!(oa > -8.0f && oa < 8.0f)) oa = 0.0f;
        if (!(ob > -8.0f && ob < 8.0f)) ob = 0.0f;
        eff[i]                  = oa;
        eff[i + SH_CH_B_OFFSET] = ob;
    }

    if (ivE < 1.0e-7f) ivE = 0.0f;            /* no denormals */

    /* ---- store everything back ------------------------------------------ */
    st->kWear = kWear; st->kTrust = kTrust; st->kRot = kRot; st->kTone = kTone;
    st->kLev = lev;
    st->ap1 = ap1; st->ap2 = ap2; st->ap3 = ap3; st->hf1 = hf1; st->hf2 = hf2;
    st->b0l = b0l; st->b0b = b0b; st->b1l = b1l; st->b1b = b1b;
    st->b2l = b2l; st->b2b = b2b; st->b3l = b3l; st->b3b = b3b;
    st->lostE = lostE; st->lostT = lostT; st->lostD = lostD;
    st->envF = envF; st->envS = envS;
    st->ivS = ivS; st->ivC = ivC; st->ivF = ivF; st->ivE = ivE;
    st->ivL = ivL; st->ivA = ivA;
    st->pz = pz; st->pc = pc; st->f0 = f0;
    st->pz2 = pz2; st->lastP = lastP; st->agree = agree; st->lockAge = lockAge;
    st->mE = mE; st->mT = mT;
    st->t1 = t1; st->t2 = t2; st->top = top;
    st->gO = gO1; st->gR = gR1; st->gD = gD1;
    st->blk = blk + 1u;
    if (mem) mem->nLk = NENC(nLk);
    st->rng = rnd;
}
