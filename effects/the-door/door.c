/* effects/door/door.c - GerbilHamsterRecords THE DOOR
 *
 * Hearing the band from outside the club. Stomp it and the door swings shut:
 * the highs go, the bass still comes through the wall, the door buzzes in
 * its frame on the big low notes, and a thin hiss of the room gets out
 * through the gap underneath. Stomp it again and the door's flung open.
 *   DOOR     how thick the door is: where the muffle starts, 120 Hz .. 3.8 kHz
 *   CLOSE    how long it takes to swing shut: 10 ms (a slam) .. 2.5 s
 *   THUMP    how much bass comes through the wall: +0 .. +12 dB around 100 Hz
 *   LEVEL    output (stock VOL curve, 80 = unity)
 *   HINGE    how loose the door is in its frame: 0 solid .. 100 it buzzes on
 *            every low note
 *   LEAK     the gap under the door: 0 sealed .. 100 a thin hiss of the room
 *   HUSH     the noise gate: where it closes, 0 off .. 100 at -24 dBFS
 *   ON/OFF   LATCH / UNLATCH (the firmware's footswitch mode): at UNLATCH the
 *            door's shut only while you hold the switch
 *
 * v0.20: the HUSH knob, and less low boost. With the door shut, the noise
 * between notes is all that's left, and the make-up boost lifted its low end
 * (heard on the pedal, 13 Dec 2026). HUSH pulls it down between notes (60
 * sits just above a cheap synth's noise); the make-up is now +3.5 dB at most and
 * THUMP starts at 20.
 *
 * Made to go after BOUNCER (v0.30), which is the squeeze you leave on, but it
 * works after anything: a synth, THE LAST HUMAN RECORDING, a drum machine.
 *
 * How the switch works: the MS-50G+ skips an effect completely while it's
 * off, so the door can only swing while the effect is on. The firmware's
 * on/off crossfade (coeff[SH_COEFF_BYPASS]) is mixed exactly, as the docs
 * say, so switching is click-free. When it starts coming on (crossfade near
 * 0) the door is reset to open, and from there it swings shut over CLOSE:
 * the muffle slides in from 9 kHz down to DOOR. Switching off is the
 * firmware's crossfade back to the straight signal: the door's flung open.
 *
 * The muffle is four one-pole low-passes in a row (24 dB/octave, a soft,
 * round knee, like a wall), with the corner set so DOOR is the -3 dB point.
 * A muffled band sounds quieter than it measures, so a little is given
 * back as the door gets thicker (up to +3.5 dB).
 *
 * The HINGE: the bass (35 .. 110 Hz) pushes the door, and once it pushes past
 * the play in the hinge the door hits its frame. That contact (a dead zone
 * on the bass) is what buzzes: its corners, plus a scrape of noise while
 * it moves against the frame, ring a 2.2 kHz panel resonance. The buzz is on our side of
 * the door, so it isn't muffled. Quiet playing never reaches it.
 *
 * Mono like the others: both outputs get the same while it's on; in bypass
 * each side keeps its own.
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
    float kDoor, kClose, kThump, kHinge, kLeak;  /* smoothed knobs */
    float lev;                         /* output glide */
    float door;                        /* 0 open .. 1 shut */
    float dk;                          /* the muffle's coefficient, glided */
    float p1, p2, p3, p4;              /* the muffle: four one-poles */
    float lpL;                         /* THUMP shelf */
    float b1, b2;                      /* HINGE: the bass that pushes the door */
    float lpC;                         /* HINGE: the contact's low part (taken away) */
    float lpD;                         /* HINGE: under 35 Hz, ignored (rumble isn't a note) */
    float rLo, rBd;                    /* HINGE: the panel resonance (state variable) */
    float hL, hH;                      /* LEAK: the gap's band */
    uint32_t seed;                     /* HINGE: the noise */
    float alive;                       /* 1 once started; 0 right after init */
    float fPrev;                       /* the crossfade last block: falling = switching off */
    float env;                         /* HUSH: the level detector */
    float grE;                         /* HUSH: how far it's pulling down (dB) */
    float gH;                          /* HUSH: the gain right now */
    float kHush;                       /* HUSH: the knob, smoothed */
} DoorState;   /* 28 words = 112 bytes; the init guard lives past it */

typedef char door_state_size_check[(sizeof(DoorState) == SH_STATE_BYTES) ? 1 : -1];

void SH_AUDIO_FN(void **instance, void **ctx)
{
    const float *coef = (const float *)instance[1];
    float *eff        = (float *)ctx[1];
    DoorState *st     = (DoorState *)instance[2];
    int i;

    /* ---- mandatory guard prologue -------------------------------------- */
    unsigned ok = 1;
#ifdef SH_STATE_GUARD
    if (((const uint32_t *)instance[2])[SH_STATE_GUARD_WORD] != SH_STATE_GUARD)
        ok = 0;
#endif
    float fade   = coef[SH_COEFF_BYPASS];
    float tDoor  = coef[SH_PARAM_DOOR];
    float tClose = coef[SH_PARAM_CLOSE];
    float tThump = coef[SH_PARAM_THUMP];
    float tLev   = coef[SH_PARAM_LEVEL];
    float tHinge = coef[SH_PARAM_HINGE];
    float tLeak  = coef[SH_PARAM_LEAK];
    float tHush  = coef[SH_PARAM_HUSH];
    if (!(fade   >= 0.0f && fade   <= 1.0f))   ok = 0;
    if (!(tDoor  >= 0.0f && tDoor  <= 1.001f)) ok = 0;
    if (!(tClose >= 0.0f && tClose <= 1.001f)) ok = 0;
    if (!(tThump >= 0.0f && tThump <= 1.001f)) ok = 0;
    if (!(tLev   >= 0.0f && tLev   <= 1.6f))   ok = 0;
    if (!(tHinge >= 0.0f && tHinge <= 1.001f)) ok = 0;
    if (!(tLeak  >= 0.0f && tLeak  <= 1.001f)) ok = 0;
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
        float chk = st->kDoor + st->kClose + st->kThump + st->kHinge + st->kLeak
                  + st->lev + st->door + st->dk + st->p1 + st->p2 + st->p3 + st->p4
                  + st->lpL + st->b1 + st->b2 + st->lpC + st->rLo + st->rBd
                  + st->hL + st->hH + st->lpD + st->env + st->grE + st->gH + st->kHush;
        if (!(chk > -1.0e6f && chk < 1.0e6f)) st->alive = 0.0f;
        if (!(st->door >= 0.0f && st->door <= 1.0f)) st->alive = 0.0f;
        if (!(st->dk > 0.0f && st->dk <= 1.0f)) st->alive = 0.0f;
        if (!(st->lev >= 0.0f && st->lev <= 1.6f)) st->alive = 0.0f;
        if (!(st->fPrev >= 0.0f && st->fPrev <= 1.0f)) st->alive = 0.0f;
        if (!(st->env >= 0.0f && st->env <= 64.0f)) st->alive = 0.0f;
        if (!(st->grE >= 0.0f && st->grE <= 40.0f)) st->alive = 0.0f;
        if (!(st->gH >= 0.0f && st->gH <= 1.0f)) st->alive = 0.0f;
    }
    if (st->alive != 1.0f) {
        st->alive = 1.0f;
        st->kDoor = tDoor; st->kClose = tClose; st->kThump = tThump;
        st->kHinge = tHinge; st->kLeak = tLeak;
        st->lev = tLev;
        st->door = fade > 0.5f ? 1.0f : 0.0f;   /* a chain edit with the door shut keeps it shut */
        st->dk = 1.0f;
        st->p1 = 0.0f; st->p2 = 0.0f; st->p3 = 0.0f; st->p4 = 0.0f;
        st->lpL = 0.0f; st->b1 = 0.0f; st->b2 = 0.0f; st->lpC = 0.0f;
        st->rLo = 0.0f; st->rBd = 0.0f; st->hL = 0.0f; st->hH = 0.0f;
        st->seed = 0x2545F491u;
        st->fPrev = fade; st->env = 0.0f; st->grE = 0.0f;
        st->gH = 1.0f; st->kHush = tHush; st->lpD = 0.0f;
    }

    /* ---- control rate ---------------------------------------------------- */
    const float KA = 0.05f;
    float kDoor  = st->kDoor  + KA * (tDoor  - st->kDoor);
    float kClose = st->kClose + KA * (tClose - st->kClose);
    float kThump = st->kThump + KA * (tThump - st->kThump);
    float kHinge = st->kHinge + KA * (tHinge - st->kHinge);
    float kLeak  = st->kLeak  + KA * (tLeak  - st->kLeak);
    float kHush  = st->kHush  + KA * (tHush  - st->kHush);

    /* the door: open as the effect starts coming on, then it swings shut
     * over CLOSE (10 ms .. 2.56 s). Switching off, it opens with the
     * firmware's crossfade, so it's open (or nearly) the next time. */
    float door = st->door;
    if (fade < 0.02f) door = 0.0f;
    else if (fade < st->fPrev) { if (door > fade) door = fade; }
    else {
        float closeS, step;
        EXP2(8.0f * kClose, closeS);
        closeS *= 0.01f;
        RECIP(closeS, step);
        door += step * BLOCK_S;
        if (door > 1.0f) door = 1.0f;
    }
    float m = door * door * (3.0f - 2.0f * door);

    /* the muffle: DOOR is the -3 dB point, 120 Hz .. 3.8 kHz; four one-poles
     * each at 2.3x that (four in a row are -3 dB at 0.435 of their corner).
     * It slides in from 9 kHz (open) as the door swings. */
    float lShut = 6.9068906f + 4.9848931f * kDoor + 1.2016338f;   /* log2(120) .. log2(3800), + log2(2.3) */
    float lc = 13.135709f + m * (lShut - 13.135709f);             /* log2(9000) */
    float fc;
    EXP2(lc, fc);
    float dkT;
    ONEPOLE(fc * 1.4247585e-4f, dkT);      /* 2 pi / 44100 */
    float dk = st->dk + 0.3f * (dkT - st->dk);
    /* a thick door sounds quieter than it measures: up to +3.5 dB back */
    float give = 1.0f + 0.5f * m * (1.0f - kDoor);

    /* THUMP: +0 .. +12 dB shelf around 100 Hz, only with the door shut */
    float gL;
    EXP2(12.0f * kThump * m * OCT_PER_DB, gL);
    const float cL = 0.014147f;            /* 1 - exp(-2 pi 100 / 44100) */

    /* HINGE: the play in the hinge (how hard the bass has to push), and how
     * loud the buzz is; only with the door shut */
    float gap;
    EXP2(-5.6f * kHinge, gap);
    gap *= 0.1f;                           /* 0.1 (solid) .. 0.002 (falling off) */
    float hAmt = kHinge * m * 2.5f;
    const float cB = 0.015550f;            /* 1 - exp(-2 pi 110 / 44100) */
    const float cD = 0.004974f;            /* 1 - exp(-2 pi 35 / 44100) */
    const float cC = 0.081934f;            /* 1 - exp(-2 pi 600 / 44100) */
    const float fR = 0.31216530f;          /* 2 sin(pi 2200 / 44100) */
    const float qR = 0.45f;                /* panel damping */

    /* LEAK: the gap's band, 2 .. 7 kHz, -30 .. 0 dB, and nothing at 0 */
    float gK;
    EXP2((30.0f * kLeak - 30.0f) * OCT_PER_DB, gK);
    {
        float on = kLeak * 20.0f;
        if (on > 1.0f) on = 1.0f;
        gK *= on * m;
    }
    const float cKl = 0.247949f;           /* 1 - exp(-2 pi 2000 / 44100) */
    const float cKh = 0.631137f;           /* 1 - exp(-2 pi 7000 / 44100) */

    /* HUSH: the loudest sample in this block (it's already here), against
     * the last level decaying (~9 ms); below HUSH (-84 + 60 dB x the knob,
     * so 60 = -48 dBFS) an expander, 2.5:1, up to 40 dB, pulls the noise
     * between notes down. Opens in 2.5 ms, closes over 150 ms. HUSH 0 is off. */
    float env = st->env;
    {
        float pk = 0.0f;
        for (i = 0; i < SH_FRAMES; i++) {
            float v = 0.5f * (eff[i] + eff[i + SH_CH_B_OFFSET]);
            if (v < 0.0f) v = -v;
            if (v > pk) pk = v;
        }
        env *= 0.96f;
        if (pk > env) env = pk;
    }
    float grE = st->grE;
    {
        float eT = 0.0f;
        if (tHush > 0.005f) {
            float lvl;
            LOG2(env + 1.0e-9f, lvl);
            lvl *= 6.0205999f;
            eT = 2.5f * (-84.0f + 60.0f * kHush - lvl);
            if (eT < 0.0f) eT = 0.0f;
            if (eT > 40.0f) eT = 40.0f;
        }
        float aEo, aEc;
        ONEPOLE(BLOCK_S * 400.0f, aEo);
        ONEPOLE(BLOCK_S * 6.6666667f, aEc);
        grE += (eT < grE ? aEo : aEc) * (eT - grE);
    }
    float gHT;
    EXP2(-grE * OCT_PER_DB, gHT);
    float gH = st->gH;
    float dgH = (gHT - gH) * 0.0625f;      /* slid across the 16 samples */

    float wet = fade, keep = 1.0f - fade;

    /* ---- per sample ------------------------------------------------------ */
    float lev = st->lev;
    float p1 = st->p1, p2 = st->p2, p3 = st->p3, p4 = st->p4;
    float lpL = st->lpL, b1 = st->b1, b2 = st->b2, lpC = st->lpC, lpD = st->lpD;
    float rLo = st->rLo, rBd = st->rBd, hL = st->hL, hH = st->hH;
    uint32_t seed = st->seed;
    for (i = 0; i < SH_FRAMES; i++) {
        float a = eff[i];
        float b = eff[i + SH_CH_B_OFFSET];
        float x = 0.5f * (a + b);

        /* the muffle, sliding in as the door swings */
        p1 += dk * (x  - p1);
        p2 += dk * (p1 - p2);
        p3 += dk * (p2 - p3);
        p4 += dk * (p3 - p4);
        float y = x + m * (p4 * give - x);

        /* THUMP: the bass through the wall */
        lpL += cL * (y - lpL);
        y += (gL - 1.0f) * lpL;

        /* HINGE: the bass pushes, past the play the door hits the frame */
        b1 += cB * (x  - b1);
        b2 += cB * (b1 - b2);
        lpD += cD * (b2 - lpD);
        float pu = b2 - lpD;               /* the push: 35 .. 110 Hz, the big low notes */
        float lim = pu > gap ? gap : (pu < -gap ? -gap : pu);
        float c = pu - lim;                /* the contact: zero inside the play */
        if (c > 0.03f) c = 0.03f;          /* the frame stops it: a hot synth can't */
        if (c < -0.03f) c = -0.03f;        /* make the buzz run away */
        lpC += cC * (c - lpC);
        float mv = c - lpC;                /* the door moving against the frame */
        float am = mv < 0.0f ? -mv : mv;
        seed = seed * 1664525u + 1013904223u;
        fbits nz; nz.u = (seed >> 9) | 0x40000000u;   /* 2.0 .. 4.0 */
        float n = nz.f - 3.0f;                         /* -1 .. 1 */
        float e = 4.0f * mv + 2.0f * am * n;   /* the knock, and a scrape while it moves */
        float rHi = e - rLo - qR * rBd;
        rBd += fR * rHi;
        rLo += fR * rBd;
        y += hAmt * rBd;

        /* LEAK: a thin band of the room through the gap */
        hL += cKl * (x - hL);
        hH += cKh * ((x - hL) - hH);
        y += gK * hH;

        /* HUSH, level, and the soft ceiling: rounds off anything past 0.7 toward 1.0 */
        gH += dgH;
        lev += 0.002f * (tLev - lev);
        float o = y * gH * lev;
        float ao = o < 0.0f ? -o : o;
        if (ao > 0.7f) {
            float u = (ao - 0.7f) * 3.3333333f, r;
            RECIP(1.0f + u, r);
            float cc = 0.7f + 0.3f * u * r;
            o = o < 0.0f ? -cc : cc;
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
    if (!(p1 > -8.0f && p1 < 8.0f)) p1 = 0.0f;
    if (!(p2 > -8.0f && p2 < 8.0f)) p2 = 0.0f;
    if (!(p3 > -8.0f && p3 < 8.0f)) p3 = 0.0f;
    if (!(p4 > -8.0f && p4 < 8.0f)) p4 = 0.0f;
    if (!(lpL > -8.0f && lpL < 8.0f)) lpL = 0.0f;
    if (!(b1 > -8.0f && b1 < 8.0f)) b1 = 0.0f;
    if (!(b2 > -8.0f && b2 < 8.0f)) b2 = 0.0f;
    if (!(lpC > -8.0f && lpC < 8.0f)) lpC = 0.0f;
    if (!(lpD > -8.0f && lpD < 8.0f)) lpD = 0.0f;
    if (!(rLo > -8.0f && rLo < 8.0f)) rLo = 0.0f;
    if (!(rBd > -8.0f && rBd < 8.0f)) rBd = 0.0f;
    if (!(hL > -8.0f && hL < 8.0f)) hL = 0.0f;
    if (!(hH > -8.0f && hH < 8.0f)) hH = 0.0f;
    if (!(dk > 0.0f && dk <= 1.0f)) dk = 1.0f;
    if (!(env >= 0.0f && env < 64.0f)) env = 0.0f;
    if (!(gH >= 0.0f && gH <= 1.0f)) gH = 1.0f;

    /* ---- store ----------------------------------------------------------- */
    st->kDoor = kDoor; st->kClose = kClose; st->kThump = kThump;
    st->kHinge = kHinge; st->kLeak = kLeak;
    st->lev = lev; st->door = door; st->dk = dk; st->fPrev = fade;
    st->p1 = p1; st->p2 = p2; st->p3 = p3; st->p4 = p4;
    st->lpL = lpL; st->b1 = b1; st->b2 = b2; st->lpC = lpC; st->lpD = lpD;
    st->rLo = rLo; st->rBd = rBd; st->hL = hL; st->hH = hH;
    st->seed = seed;
    st->env = env; st->grE = grE; st->gH = gH; st->kHush = kHush;
}
