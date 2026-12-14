/* sim.c - a simulated pedal for one Stomphacks kernel (GerbilHamsterRecords, MIT)
 *
 * Runs your kernel the way the MS Plus firmware does, on the PC, before it goes
 * anywhere near a pedal: init (state zeroed, guard written, knob defaults),
 * 16-frame blocks of float32 at 44.1 kHz, knob moves, the bypass ramp, and a
 * chain-edit re-init that keeps the user's knobs.
 *
 *   sim defaults.txt render in.f32 out.f32 script.txt   mono float32 in,
 *        stereo float32 out; script lines "<seconds> <Knob> <0..max>",
 *        "<seconds> bypass <0|1>", "<seconds> init"
 *   sim defaults.txt preview   the browser live-preview hazard: 200,000 calls
 *        on garbage state/coefficients; the kernel must write exact silence
 *   sim defaults.txt fuzz      3 million blocks of slammed knobs, hot input and
 *        corrupted state; output must stay finite and recover
 *   SIMDBG=<word>,<word>...    prints those state words every 0.5 s (render)
 *   MEMSCAN=<bytes>            after a render, reads that much of the delay memory
 *        back as floats, the way the next effect in the slot might, and counts
 *        NaN/Inf and anything bigger than 8. The pedal doesn't clear the memory
 *        between effects, and stock delays and reverbs read it as audio without
 *        checking, so an effect should leave none of either (both 0).
 *   SIMFILL=<value>            what unwritten memory reads as (default 5.0)
 *
 * Delay memory: instance[3] gets a descriptor for a block of "SDRAM" mapped at
 * 0xC0000000 (705,600 bytes by default; SDSIZE=<bytes> to change it, NOSDRAM=1
 * for none), the way the pedal hands a slot its delay memory. Unwritten memory reads back
 * LOUD (5.0), so an effect that reads before it writes shows up at once.
 * Linux only (it maps that address).
 *
 * Build: gcc -O2 -std=gnu99 -ffp-contract=off -I<dir with sh_params.h> \
 *            -o sim sim.c your_kernel.c -lm
 * It can't prove timing or the TI compiler's code - the pipeline's REPORT.md and
 * a careful first install do that - but it catches the math. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "sh_params.h"
#include <sys/mman.h>
static void *inst[4], *ctxv[16];
static uint32_t ddesc[3];
static void sdram_setup(void) {
    if (getenv("NOSDRAM")) { inst[3] = NULL; return; }
    size_t sz = getenv("SDSIZE") ? (size_t)atol(getenv("SDSIZE")) : 705600;
    void *m = mmap((void *)0xC0000000ul, 1u << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (m != (void *)0xC0000000ul) { fprintf(stderr, "mmap at 0xC0000000 failed\n"); exit(2); }
    float fillv = getenv("SIMFILL") ? (float)atof(getenv("SIMFILL")) : 5.0f;
    float *f = (float *)m; for (size_t k = 0; k < (1u << 18); k++) f[k] = fillv;   /* unwritten memory is LOUD, so any stray read shows */
    ddesc[0] = 0xC0000000u; ddesc[1] = 0xC0000000u + (uint32_t)sz; ddesc[2] = (uint32_t)sz;
    inst[3] = ddesc;
}

static float coef[16];
static uint32_t state[64];          /* 256 bytes: the pedal grants >= 192 */
static float bus[32];
static int nparams; static int pslot[12], pmax[12], pvol[12]; static float pdef[12]; static char pname[12][16];

static float knob_to_coef(int k, float v) {     /* v in clicks 0..max */
    if (pvol[k]) return v <= 80 ? v / 80.0f : 1.0f + (v - 80) / 40.0f;
    return v / pmax[k];
}
static void do_init(void) {
    memset(state, 0, SH_STATE_BYTES);
#ifdef SH_STATE_GUARD
    state[SH_STATE_GUARD_WORD] = SH_STATE_GUARD;
#endif
    for (int k = 0; k < nparams; k++) coef[pslot[k]] = pdef[k];
}
static int find(const char *n) { for (int k = 0; k < nparams; k++) if (!strcasecmp(n, pname[k])) return k; return -1; }

int main(int argc, char **argv) {
    FILE *df = fopen(argv[1], "r");
    while (nparams < 12 && fscanf(df, "%d %f %d %d %15s", &pslot[nparams], &pdef[nparams], &pmax[nparams], &pvol[nparams], pname[nparams]) == 5) nparams++;
    fclose(df);
    inst[1] = coef; inst[2] = state; ctxv[1] = bus; sdram_setup();
    const char *mode = argv[2];
    if (!strcmp(mode, "render")) {
        /* sim defaults.txt render in.f32 out.f32 script.txt
         * script lines: <seconds> <param> <clicks>  |  <seconds> bypass <0/1>
         *               | <seconds> init                 (sorted by time) */
        FILE *fi = fopen(argv[3], "rb"), *fo = fopen(argv[4], "wb");
        FILE *fs = argc > 5 ? fopen(argv[5], "r") : NULL;
        do_init(); coef[SH_COEFF_BYPASS] = 1.0f; coef[1] = 0.0f;
        float in[16]; long blk = 0; float ft = 1.0f;
        char line[256]; double nt = -1; char nm[32]; float nv = 0;
        int have = 0;
        #define NEXT() do { have = 0; while (fs && fgets(line, sizeof line, fs)) { if (line[0]=='#'||line[0]=='\n') continue; nv = 0; if (sscanf(line, "%lf %31s %f", &nt, nm, &nv) >= 2) { have = 1; break; } } } while (0)
        NEXT();
        long nan = 0; float peak = 0;
        while (fread(in, 4, 16, fi) == 16) {
            double t = blk * 16.0 / 44100.0;
            while (have && nt <= t) {
                if (!strcmp(nm, "bypass")) ft = nv;
                else if (!strcmp(nm, "init")) { /* chain-edit re-init: state zeroed, the user's knob values re-applied by init's edit calls */ float keep[16]; memcpy(keep, coef, sizeof keep); do_init(); memcpy(coef, keep, sizeof keep); }
                else { int k = find(nm); if (k >= 0) coef[pslot[k]] = knob_to_coef(k, nv); else fprintf(stderr, "?param %s\n", nm); }
                NEXT();
            }
            /* host bypass ramp: linear, ~10 ms */
            float f0 = coef[SH_COEFF_BYPASS];
            float step = 16.0f / 441.0f;
            if (f0 < ft) { f0 += step; if (f0 > ft) f0 = ft; }
            else if (f0 > ft) { f0 -= step; if (f0 < ft) f0 = ft; }
            coef[SH_COEFF_BYPASS] = f0; coef[1] = 1.0f - f0;
            for (int i = 0; i < 16; i++) { bus[i] = in[i]; bus[i + 16] = in[i]; }
            SH_AUDIO_FN(inst, ctxv);
            if (getenv("SIMDBG") && blk % 1378 == 0) {
                fprintf(stderr, "%6.2fs", t);
                const char *p = getenv("SIMDBG"); int w;
                while (sscanf(p, "%d", &w) == 1) { float v; memcpy(&v, &state[w], 4); fprintf(stderr, "  [%d]=%.4g", w, v); while (*p && *p != ',') p++; if (*p) p++; else break; }
                fprintf(stderr, "\n");
            }
            float o[32];
            for (int i = 0; i < 16; i++) { o[2*i] = bus[i]; o[2*i+1] = bus[i+16];
                for (int c = 0; c < 2; c++) { float v = o[2*i+c]; if (!isfinite(v)) nan++; if (fabsf(v) > peak) peak = fabsf(v); } }
            fwrite(o, 4, 32, fo);
            blk++;
        }
        fclose(fo);
        printf("blocks %ld  nan %ld  peak %.4f\n", blk, nan, peak);
        if (getenv("MEMSCAN") && inst[3]) {
            /* what it leaves in the delay memory, read the way the next effect
             * in the slot might read it: as floats */
            long n = atol(getenv("MEMSCAN")) / 4, bad = 0, huge = 0; float mx = 0;
            const uint32_t *wd = (const uint32_t *)0xC0000000ul;
            for (long k = 0; k < n; k++) {
                float v; memcpy(&v, &wd[k], 4);
                if (!isfinite(v)) bad++; else { if (fabsf(v) > 8.0f) huge++; if (fabsf(v) > mx) mx = fabsf(v); }
            }
            printf("memory scan, %ld words: NaN/Inf %ld  bigger than 8: %ld  largest %.4g\n", n, bad, huge, mx);
        }
        return nan ? 3 : 0;
    }
    if (!strcmp(mode, "preview")) {
        /* the browser live-preview hazard: the audio function runs on an
         * instance whose init has not run. Garbage everywhere; the kernel must
         * write exact silence. Then: init ran but coefficients are garbage. */
        srand(1234);
        long bad = 0, runs = 0;
        for (int trial = 0; trial < 200000; trial++) {
            for (int w = 0; w < 64; w++) state[w] = (uint32_t)rand() * 2654435761u ^ (uint32_t)rand();
            for (int c = 0; c < 16; c++) { uint32_t u = (uint32_t)rand() * 2246822519u ^ (uint32_t)rand(); memcpy(&coef[c], &u, 4); }
            int guard_ok = trial % 2;
            if (guard_ok) {
                state[SH_STATE_GUARD_WORD] = SH_STATE_GUARD;
                /* make at least one coefficient invalid */
                int c = 5 + rand() % (nparams);
                float badv[] = { NAN, INFINITY, -1.0f, 2.0f, 1e30f };
                coef[c] = badv[rand() % 5];
                if (trial % 10 == 1) coef[0] = NAN;
            } else if (state[SH_STATE_GUARD_WORD] == SH_STATE_GUARD) state[SH_STATE_GUARD_WORD] ^= 1;
            for (int i = 0; i < 32; i++) bus[i] = (float)(rand() % 2001 - 1000) / 1000.0f;
            SH_AUDIO_FN(inst, ctxv);
            runs++;
            for (int i = 0; i < 32; i++) if (bus[i] != 0.0f) { bad++; break; }
        }
        printf("preview: %ld runs, %ld wrote anything but silence\n", runs, bad);
        return bad ? 3 : 0;
    }
    if (!strcmp(mode, "fuzz")) {
        /* init ran, coefficients valid but slammed around every block, input
         * extreme, state partly corrupted now and then: output must stay
         * finite and inside the clamp, and the effect must recover. */
        srand(99);
        do_init(); coef[0] = 1.0f; coef[1] = 0.0f;
        long nan = 0, over = 0; float peak = 0;
        for (long blk = 0; blk < 3000000; blk++) {
            if (blk % 7 == 0) for (int k = 0; k < nparams; k++) coef[pslot[k]] = knob_to_coef(k, (float)(rand() % (pmax[k] + 1)));
            if (blk % 50000 == 17) { int w = rand() % (SH_STATE_BYTES / 4); uint32_t u = 0x7fc00000u; if (rand() & 1) u = 0x7f800000u; state[w] = (rand() & 2) ? u : (uint32_t)rand(); }
            if (blk % 100003 == 5) do_init();
            if (blk % 3 == 0) coef[0] = (float)(rand() % 1001) / 1000.0f;
            int kind = (blk / 20000) % 4;
            for (int i = 0; i < 32; i++) {
                float v;
                if (kind == 0) v = (float)(rand() % 2001 - 1000) / 1000.0f * 3.0f;   /* hot noise */
                else if (kind == 1) v = 0.0f;                                         /* silence */
                else if (kind == 2) v = (i & 1) ? 7.9f : -7.9f;                       /* worst-case */
                else v = 0.7f * sinf((blk * 16 + i % 16) * 0.05f);
                bus[i] = v;
            }
            SH_AUDIO_FN(inst, ctxv);
            for (int i = 0; i < 32; i++) { if (!isfinite(bus[i])) nan++; if (fabsf(bus[i]) >= 8.0f) over++; if (fabsf(bus[i]) > peak) peak = fabsf(bus[i]); }
        }
        /* recovery: corrupt the filters with NaN, then feed a clean signal */
        state[8] = 0x7fc00000u; state[15] = 0x7f800000u;
        for (int k = 0; k < nparams; k++) coef[pslot[k]] = pdef[k];
        coef[0] = 1.0f;
        float tail = 0;
        for (int blk = 0; blk < 4000; blk++) {
            for (int i = 0; i < 16; i++) { bus[i] = bus[i+16] = 0.3f * sinf((blk*16+i) * 0.06f); }
            SH_AUDIO_FN(inst, ctxv);
            if (blk > 3000) for (int i = 0; i < 16; i++) tail += fabsf(bus[i]);
        }
        printf("fuzz: nan %ld  at-clamp %ld  peak %.3f  recovered-level %.3f\n", nan, over, peak, tail / (999 * 16));
        return (nan || tail < 0.01f) ? 3 : 0;
    }
    return 1;
}
