/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Charles Vestal
 * Changes Copyright (C) 2026 hacha */
/* Parts of AMB-1's engine (charlesvestal/fm1-amb, app/dsp/amb.c, MPL-2.0), taken for PaperLagoon: the command
 * queue's post(), the random numbers, the sine table, the slow random modulators, the two-operator FM voice (AMB-1's
 * bell, its settings now given by the caller rather than read from AMB-1's parameters and loops) and the output
 * stage (the voices' sends through the echo and the plate, AMB-1's render_chunk() mix). PaperLagoon gave the voice a
 * breath (fm_patch_t.breath: air through it, a rough modulation, a wandering pitch), and made no two notes the same
 * (fm_start: the modulator a little off its ratio and anywhere in its turn, the pitch and the index a little off),
 * and made three of the mix's shares given (mix_dry, mix_wash, mix_slap: a world's room, lagoon.c) where they were
 * fixed.
 * #included by lagoon.c (one -O2 unit), after fastmath.h, EN_SR, EN_POOL and BARRIER(); it #includes plate.c and
 * echo.c itself (and, PaperLagoon, age.c: the age over the whole mix, before the soft clip). */

/* ------------------------------------------------------------ commands --- */
#define QN 64u
static uint32_t q[QN];
static volatile uint32_t q_w, q_r;
static void post(uint32_t c, int a, int b)
{
    uint32_t w = q_w;
    if (w - q_r >= QN)
        return;                                   /* full: dropped (never, at the UI's rate) */
    q[w % QN] = c << 24 | ((uint32_t)a & 0xFFu) << 16 | ((uint32_t)b & 0xFFFFu);
    BARRIER();
    q_w = w + 1;
}

/* ------------------------------------------------------- random, pitch --- */
static uint32_t rng = 0x9E3779B9u;
static uint32_t rnd(void)                       /* Marsaglia's xorshift (Xorshift RNGs, 2003): shifts 13, 17, 5 */
{
    uint32_t x = rng;
    x = x ^ (x << 13);
    x = x ^ (x >> 17);
    rng = x ^ (x << 5);
    return rng;
}
static float frand(void) { return (float)(rnd() >> 8) * (1.0f / 16777216.0f); }
static int irand(int n) { return n > 0 ? (int)((rnd() >> 8) % (uint32_t)n) : 0; }
static float mtof(float n) { return 440.0f * fm_exp2f((n - 69.0f) * (1.0f / 12.0f)); }

/* a sine table: 1024 points a turn, plus one */
#define SN 1024
static float sint[SN + 1];
static inline float sine(float ph)              /* ph in turns, any value >= 0 */
{
    float x = (ph - (float)(int)ph) * (float)SN;
    int i = (int)x;
    float f = x - (float)i;
    return sint[i] + (sint[i + 1] - sint[i]) * f;
}
static void sine_init(void)
{
    int i;
    for (i = 0; i <= SN; i++)
        sint[i] = fm_sinf((float)i * (FM_TWO_PI / (float)SN));
}


/* ======================================================================= BLOPY ===
 * The voices, the echo, the plate and the age of PaperLagoon are not here: the sound is BLOPY's (its voices, its sounds, its
 * effects). What is left of PaperLagoon is the music: the worlds, the hidden state, the scales, the offerings, the memory.
 * A note the music plays is handed to BLOPY's engine (lg_out); the rest of what the music used to set in the voices and
 * the effects goes to these stand-ins and is dropped. */
#define NFM 8
#define BLK 32u                                   /* (the engine's chunk) */
#define PRE_N 1
typedef struct {
    float ratio, idx, idx_t, t60, att_ms, dry, esend, rsend, breath;
} fm_patch_t;
typedef struct {
    float amp, peak;
    int32_t wait;
    uint8_t on, note;
} fmv_t;
static fmv_t fmv[NFM];                            /* (voices' glow: none) */
static float modv[8];
static float pl_tone, pl_pre, pl_decay, mix_dry, mix_wash, mix_slap, echo_width, echo_tone, echo_fb, echo_wear;
static float age_hiss_tone, age_blur, age_haze, age_hiss, age_drop, age_spl_blur, age_spl_haze, fm_tune;
static float pu_level, pu_busy, pu_wander, pu_weight, pu_left;
static uint32_t lg_off;                           /* the samples of this call already gone (a note's delay is from its start) */
static void pulse_begin(void) {}
static void pulse_ui(void) {}
static void pulse_event(void) {}
static void pulse_render(uint32_t k) { (void)k; }
static void mods_init(void) {}
static void mods_step(uint32_t n) { (void)n; }
static void plate_init(void) {}
static void plate_tick(float x) { (void)x; }
static void echo_init(void) {}
static void echo_time(float s) { (void)s; }
static void mix_clear(uint32_t k) { (void)k; }
static void echo_control(uint32_t n, float motion, float *mv, int playing) { (void)n; (void)motion; (void)mv; (void)playing; }
static void age_control(uint32_t n, int playing) { (void)n; (void)playing; }
static void age_init(void) {}
extern void lg_out(int note, float vel, int32_t wait, float dur_s, int role);   /* in engine.c */
static int fm_start(const fm_patch_t *pt, int note, float vel, float pan, int32_t wait)
{
    (void)pan;
    lg_out(note, vel, wait + (int32_t)lg_off, fm_clampf(pt->t60 * 0.5f, 0.25f, 6.0f), 0);
    return 0;
}
