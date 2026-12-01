/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 hacha */
/* PaperLagoon's engine (lagoon.h). One compilation unit, -O2. The parts taken from AMB-1 (the command queue, random
 * numbers, the sine table, the slow modulators, the FM voice, the output stage, the tape echo and the plate) are in
 * amb_parts.c, plate.c and echo.c, under MPL-2.0 with their own notices; this file is the generator and the glue. */
#include "lagoon.h"
#include "fastmath.h"

#if defined EN_HOST || defined PLAT_HOST
#define EN_POOL
#else
#define EN_POOL __attribute__((section(".pool")))
#endif
#define BARRIER() __asm__ volatile("" ::: "memory")

#include "lg_parts.c"

#if defined PLAT_HOST && !defined __EMSCRIPTEN__                                 /* (the host only) a log for the long listens: PL_LOG=file */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
static uint32_t clock_s;                         /* (the REC section's) */
static FILE *pl_log;
static int pl_log_tried;
static FILE *log_file(void)
{
    if (!pl_log_tried) {
        const char *p = getenv("PL_LOG");
        pl_log_tried = 1;
        pl_log = p ? fopen(p, "w") : 0;
    }
    return pl_log;
}
#endif

static const en_param_t PARAMS[P_NPARAMS] = {
    {"Density", 0, 100, 45}, {"Bright", 0, 100, 40}, {"Space", 0, 100, 60}, {"Echo", 0, 100, 40},
    {"Time", 0, 100, 42}, {"Feedback", 0, 100, 68}, {"Size", 0, 100, 69}, {"Wear", 0, 100, 20},
    {"Repeat", 0, 100, 50}, {"Change", 0, 100, 50}, {"Length", 0, 100, 50}, {"Memory", 0, 100, 50},
    {"Drift", 0, 100, 50}, {"Offer", 0, 100, 50}, {"Tempo", 0, 100, 50}, {"Transpose", -12, 12, 0},
    {"Breath", 0, 100, 50}, {"Tide", 0, 100, 50}, {"Turn", 0, 100, 50}, {"Pace", 0, 100, 50},
    {"Tune", -50, 50, 0}, {"Level", 0, 100, 70}, {"Lights", 0, 2, 1}, {"Sleep", 0, 120, 0},
    {"Haze", 0, 100, 15}, {"Hiss", 0, 100, 20}, {"Dropout", 0, 100, 5}, {"Air", 0, 100, 50},
    {"Level", 0, 100, 0}, {"Stir", 0, 100, 40}, {"Spread", 0, 100, 25}, {"Wander", 0, 100, 30},
    {"Level", 0, 100, 0}, {"Stir", 0, 100, 50}, {"Wander", 0, 100, 30}, {"Weight", 0, 100, 50},
};
const en_param_t *en_param_info(int i) { return (i >= 0 && i < P_NPARAMS) ? &PARAMS[i] : &PARAMS[0]; }

enum { C_SET, C_PLAY, C_SEED, C_PANIC, C_AUDITION, C_OFFER, C_WORLD, C_HOLD, C_OCT, C_REC, C_REC_NOTE, C_DUSK };
void en_set(int p, int v) { post(C_SET, p, v); }
void en_play(int on) { post(C_PLAY, on, 0); }
void en_seed(uint32_t s) { post(C_SEED, 0, (int)(s & 0xFFFFu)); }
void en_panic(void) { post(C_PANIC, 0, 0); }
void en_audition(int role) { post(C_AUDITION, role, 0); }
void en_offer(int key, int strength) { post(C_OFFER, key, strength); }
void en_set_world(int w) { post(C_WORLD, w, 0); }
void en_set_world_now(int w) { post(C_WORLD, w, 1); }
void en_dusk(int amount) { post(C_DUSK, amount < 0 ? 0 : amount, 0); }
void en_hold(int on) { post(C_HOLD, on, 0); }
void en_octave(int o) { post(C_OCT, o + 2, 0); }
void en_rec(int on) { post(C_REC, on, 0); }
void en_rec_note(int note) { post(C_REC_NOTE, note, 0); }

/* state for the screen (UI) */
volatile uint8_t en_playing;
volatile float en_glow[EN_NVOICE];
volatile uint8_t en_voice_note[EN_NVOICE];
volatile uint32_t en_notes;
volatile float en_cycle;

static int16_t par[P_NPARAMS];
static float density, bright;                    /* 0..1 (density: as heard; dens_set: the knob's) */
static float dens_set;
static float echo_send, rev_send, pl_target = 0.8f;
static float repeat = 0.5f, change = 0.5f, length = 0.5f, memory = 0.5f;   /* SEQ: 0..1 */
static float echo_secs = 2.4f;
static float drift = 1.0f, offer_k = 1.0f, tempo = 1.0f, depth[3] = {1.0f, 1.0f, 1.0f}, pace = 1.0f, level = 1.0f;
static int transpose, music_oct, raw_note;
volatile uint8_t en_held;
volatile float en_cyc[3], en_beat_s;
volatile uint8_t en_root;
volatile int8_t en_fig_deg[EN_FIG], en_fig_dur[EN_FIG];
volatile uint8_t en_fig_len, en_fig_pos, en_fig_scale;
volatile int8_t en_mem_deg[4][EN_FIG], en_mem_dur[4][EN_FIG];
volatile uint8_t en_mem_len[4];

/* ------------------------------------------------------------ tones --- */
/* the modulator's ratios, T_COLOR's steps: whole numbers (clear, as a reed or a tine), then between (bells, metal) */
static const float RATIO[EN_NRATIO] = {0.5f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 7.0f, 1.41f, 2.76f, 3.5f, 4.24f, 5.19f};

/* one voice of a kit: the ratio (RATIO's step), the index at the strike (radians) and its fall to -60 dB (s), the
 * level's fall (s), the attack (T_SOFT's scale: 0 = 1 ms .. 100 = 3 s), to the mix, the echo, the plate; its breath
 * (0..100: air beside the tone, a rough modulation, a pitch that wanders; worn, hazy) */
typedef struct {
    uint8_t color;
    float idx, idx_t, t60;
    uint8_t soft;
    float dry, esend, rsend;
    uint8_t breath;
} voice_t;
typedef struct {
    const char *name;
    float gain;                                  /* the kit's level: short voices are quieter */
    voice_t v[EN_NROLE];                         /* R_LEAD, R_ANSWER, R_LOW */
} kit_t;
static const kit_t KITS[EN_NKIT] = {
    {"TIN HARBOR", 1.0f, {{1, 1.6f, 0.30f, 3.6f, 14, 0.9f, 0.8f, 0.7f, 0},      /* a tine, as an electric piano's */
                      {9, 0.9f, 0.90f, 5.0f, 9, 0.6f, 1.0f, 0.9f, 0},       /* glass, an inharmonic bell */
                      {1, 0.4f, 1.60f, 7.0f, 51, 0.8f, 0.3f, 0.6f, 0}}},    /* a soft low tone */
    {"WOODEN RAIN", 1.7f, {{4, 2.2f, 0.05f, 1.6f, 0, 0.9f, 0.6f, 0.5f, 0},        /* a bar of wood, struck */
                     {1, 0.5f, 1.00f, 4.5f, 9, 0.6f, 1.0f, 0.8f, 0},        /* a vibraphone's bar */
                     {2, 0.6f, 0.30f, 3.0f, 17, 0.8f, 0.3f, 0.5f, 0}}},     /* a low, hollow log */
    {"GLASS ORCHARD", 1.3f, {{3, 1.1f, 0.15f, 2.4f, 0, 0.9f, 0.5f, 0.4f, 0},      /* a celesta, near */
                       {11, 0.8f, 0.40f, 3.5f, 0, 0.6f, 0.7f, 0.6f, 0},     /* a thin glass, tapped */
                       {2, 0.6f, 0.50f, 4.5f, 4, 0.8f, 0.2f, 0.3f, 0}}},    /* a low glass, tapped: all of it struck, close */
    {"SLOW BREATH", 1.0f, {{1, 0.7f, 3.00f, 5.0f, 73, 0.8f, 0.7f, 0.8f, 30},       /* a breath, almost a flute */
                     {2, 0.5f, 4.00f, 6.0f, 82, 0.5f, 0.9f, 1.0f, 35},       /* an octave's breath, slower */
                     {0, 0.3f, 5.00f, 10.0f, 89, 0.8f, 0.3f, 0.7f, 20}}},    /* a low swell */
    {"IRON SNOW", 0.9f, {{7, 1.2f, 0.60f, 6.0f, 9, 0.7f, 0.9f, 0.9f, 0},          /* a struck plate of iron */
                   {8, 0.8f, 2.00f, 9.0f, 17, 0.5f, 1.0f, 1.0f, 0},         /* a far, wide bell */
                   {1, 0.5f, 3.00f, 9.0f, 46, 0.8f, 0.3f, 0.6f, 0}}},       /* a low hum */
    {"HAZE ARCHIVE", 1.0f, {{1, 0.9f, 6.00f, 9.0f, 85, 0.7f, 0.8f, 1.0f, 25},      /* a slow, soft chord tone */
                      {6, 0.6f, 0.40f, 4.0f, 0, 0.35f, 1.0f, 1.0f, 20},       /* a small chime, far off in it */
                      {0, 0.5f, 8.00f, 12.0f, 95, 0.7f, 0.3f, 0.8f, 20}}},   /* a low haze */
    {"DUST PIPES", 1.1f, {{1, 0.5f, 2.00f, 4.5f, 46, 0.8f, 0.7f, 0.7f, 75},     /* a pipe, more air than tone */
                     {2, 0.4f, 3.00f, 5.0f, 55, 0.5f, 1.0f, 0.9f, 85},      /* a higher one, further off */
                     {0, 0.3f, 4.00f, 8.0f, 64, 0.8f, 0.3f, 0.6f, 50}}},    /* a low breath */
    {"FOG LANTERN", 1.0f, {{10, 0.7f, 1.20f, 6.0f, 17, 0.35f, 1.0f, 1.0f, 55},  /* a lantern's bell, far */
                      {5, 0.5f, 1.50f, 7.0f, 30, 0.25f, 1.0f, 1.0f, 65},    /* a higher one, further */
                      {1, 0.4f, 2.50f, 9.0f, 46, 0.5f, 0.4f, 1.0f, 40}}},   /* a low hum, grainy: all of it far */
    {"CHALK GARDEN", 1.6f, {{2, 1.4f, 0.08f, 0.9f, 0, 0.9f, 0.5f, 0.4f, 70},    /* a dry tap, more grain than tone */
                       {4, 0.8f, 0.10f, 1.2f, 0, 0.6f, 0.8f, 0.6f, 80},     /* a higher one, scraped */
                       {1, 0.6f, 0.20f, 1.8f, 4, 0.8f, 0.3f, 0.4f, 45}}},   /* a low knock, dusty */
    {"BRASS EVENING", 0.9f, {{3, 1.4f, 9.00f, 8.0f, 40, 0.8f, 0.6f, 0.7f, 10},  /* a reed, held bright */
                        {1, 1.6f, 9.00f, 9.0f, 50, 0.5f, 0.9f, 0.9f, 10},   /* a brighter one over it */
                        {1, 1.0f, 10.0f, 10.0f, 55, 0.8f, 0.3f, 0.6f, 5}}}, /* a low reed: it keeps its colour */
};
static const char *const ROLE_NAME[EN_NROLE] = {"LEAD", "ANSWER", "LOW"};
static const char *const TONE_NAME[EN_NTONE] = {"Color", "Bright", "Decay", "Soft"};

static volatile uint8_t kit;
static float breath_k = 1.0f;                    /* Air (AGE): the kits' breath, times this */
static volatile int8_t tone[EN_NKIT][EN_NROLE][EN_NTONE];   /* the edits (en_tone_default: as KITS has them) */
volatile uint8_t en_voice_role[EN_NVOICE];
volatile uint8_t en_note_max;

const char *en_kit_name(int k) { return KITS[(unsigned)k % EN_NKIT].name; }
const char *en_role_name(int r) { return ROLE_NAME[(unsigned)r % EN_NROLE]; }
const char *en_tone_name(int f) { return TONE_NAME[(unsigned)f % EN_NTONE]; }
int en_tone_hi(int f) { return f == T_COLOR ? EN_NRATIO - 1 : 100; }
float en_ratio(int c) { return RATIO[c < 0 ? 0 : c >= EN_NRATIO ? EN_NRATIO - 1 : c]; }
int en_tone_default(int k, int r, int f)
{
    const voice_t *v = &KITS[(unsigned)k % EN_NKIT].v[(unsigned)r % EN_NROLE];
    return f == T_COLOR ? v->color : f == T_SOFT ? v->soft : 50;   /* Bright and Decay: 50, as the kit has them */
}
void en_set_kit(int k) { kit = (uint8_t)((unsigned)k % EN_NKIT); }
void en_set_tone(int k, int r, int f, int v)
{
    if (k < 0 || k >= EN_NKIT || r < 0 || r >= EN_NROLE || f < 0 || f >= EN_NTONE)
        return;
    tone[k][r][f] = (int8_t)(v < 0 ? 0 : v > en_tone_hi(f) ? en_tone_hi(f) : v);
}

/* a kit's voice, as edited: Bright and Decay scale the kit's by 1/4..4 (50: as it is); Soft is the attack */
static void voice_patch(int k, int role, fm_patch_t *pt)
{
    const voice_t *b = &KITS[k].v[role];
    const volatile int8_t *e = tone[k][role];
    pt->ratio = en_ratio(e[T_COLOR]);
    pt->idx = b->idx * fm_exp2f((float)(e[T_BRIGHT] - 50) * 0.04f);
    pt->idx_t = b->idx_t;
    pt->t60 = b->t60 * fm_exp2f((float)(e[T_DECAY] - 50) * 0.04f);
    pt->att_ms = fm_exp2f((float)e[T_SOFT] * 0.1155f);   /* 2^(100 * 0.1155) = 3000 ms */
    pt->dry = b->dry;
    pt->esend = b->esend;
    pt->rsend = b->rsend;
    pt->breath = (float)b->breath * 0.01f * breath_k;
}

int en_voice_breath(int k, int role)
{
    return (int)((float)KITS[(unsigned)k % EN_NKIT].v[(unsigned)role % EN_NROLE].breath * breath_k + 0.5f);
}

void en_voice_shape(int k, int role, float *ratio, float *att_ms, float *t60)
{
    fm_patch_t pt;
    voice_patch((int)((unsigned)k % EN_NKIT), (int)((unsigned)role % EN_NROLE), &pt);
    *ratio = pt.ratio;
    *att_ms = pt.att_ms;
    *t60 = pt.t60;
}

#define IDX_TOP 19000.0f                         /* Hz: no partial that counts over this (the band ends at 22050) */
/* a note of the kit's voice; t60x and att_min reshape it (a drone stretches any kit's voice into a swell) */
static void play_shaped(int role, int note, float vel, float pan, int32_t wait, float t60x, float att_min)
{
    fm_patch_t pt;
    int v;
    voice_patch(kit, role, &pt);
    if (!raw_note) {                             /* the music's register (OCT) and Transpose; a played note as is */
        note += transpose + 12 * music_oct;
        while (note > 98)
            note -= 12;
        while (note < 28)
            note += 12;
    }
    pt.t60 *= t60x;
    pt.att_ms = fm_maxf(pt.att_ms, att_min);
    pt.t60 *= fm_clampf(1.0f - (float)(note - 66) * 0.012f, 0.6f, 1.5f);   /* low notes ring longer */
    pt.idx *= (0.3f + 1.4f * bright) * (0.6f + 0.4f * vel);               /* Bright, and a harder strike */
    /* high notes rounder (over C5, a quarter less an octave): the same index up there is thin and hard. And never so
     * much that the partials fold back from the top of the band (the widest that counts, at the carrier plus the
     * modulator times the index and one, kept under IDX_TOP: only the high ratios' high notes, turned up bright) */
    pt.idx *= fm_clampf(1.0f - (float)(note - 72) * 0.02f, 0.6f, 1.0f);
    pt.idx = fm_minf(pt.idx, fm_maxf((IDX_TOP / mtof((float)note) - 1.0f) / pt.ratio - 1.0f, 0.1f));
    v = fm_start(&pt, note, vel * KITS[kit].gain, pan, wait);
    en_voice_note[v] = (uint8_t)note;
    en_voice_role[v] = (uint8_t)role;
    if (note > en_note_max)
        en_note_max = (uint8_t)note;
    en_notes++;
#if defined PLAT_HOST && !defined __EMSCRIPTEN__
    if (log_file())
        fprintf(pl_log, "N %.3f %d %d %.3f\n", (double)clock_s / EN_SR + (double)wait / EN_SR, role, note, (double)vel);
#endif
}

static void play(int role, int note, float vel, float pan, int32_t wait)
{
    play_shaped(role, note, vel, pan, wait, 1.0f, 0.0f);
}

/* ------------------------------------------------------------ worlds --- */
/* Places that exist nowhere (ALGORITHM). Each makes its music its own way (the algorithm: motifs, a drone, loops),
 * leans the hidden state from its own resting point, and sets the beat, the roots the music wanders among, how fast
 * the cycles turn and where the answer sounds. It never touches the knobs nor the kit. A change is heard at once:
 * the new world starts within a moment (what sounds rings out); only the state's lean glides. World 0 is the music
 * as it was before there were worlds. */
enum { ALG_MOTIF = EN_ALG_MOTIF, ALG_DRONE = EN_ALG_DRONE, ALG_LOOPS = EN_ALG_LOOPS, ALG_LETTER = EN_ALG_LETTER,
       ALG_FOUNTAIN = EN_ALG_FOUNTAIN, ALG_WIND = EN_ALG_WIND, ALG_TWO = EN_ALG_TWO };
typedef struct {
    const char *name;
    float bias[EN_NSTATE];                       /* the state's resting lean: light, bleed, fold, margin */
    float beat;                                  /* seconds */
    int8_t roots[4];                             /* the first is where it starts */
    float cycles;                                /* the cycles' lengths, times this */
    int8_t answer;                               /* the answer, this far over the lead (semitones; under, less than 0) */
    uint8_t alg;                                 /* ALG_* */
} world_t;
static const world_t WORLDS[] = {
    {"SHALLOWS OF MEMORY", {0.0f, 0.0f, 0.0f, 0.0f}, 0.80f, {65, 60, 70, 67}, 1.0f, 12, ALG_MOTIF},        /* 記憶の浅瀬 */
    {"BEHIND THE HORIZON", {-0.35f, 0.2f, 0.0f, 0.3f}, 0.95f, {58, 60, 63, 55}, 1.4f, 7, ALG_DRONE},        /* 水平線の裏側 */
    {"THE UNREAD LETTER", {0.0f, -0.2f, 0.55f, 0.6f}, 0.85f, {60, 65, 67, 62}, 1.0f, 12, ALG_LETTER},       /* 誰も読まない手紙 */
    {"THE FOUNTAIN AFTER CLOSING", {0.35f, 0.35f, 0.0f, -0.3f}, 0.68f, {67, 72, 65, 70}, 0.65f, -12, ALG_FOUNTAIN},       /* 閉園後の噴水 */
    {"WHERE LIGHT BECOMES MOSS", {0.2f, 0.4f, -0.3f, 0.1f}, 0.90f, {64, 69, 62, 67}, 2.0f, 12, ALG_LOOPS}, /* 光が苔になるところ */
    {"THE ATTIC OF LOOSE KEYS", {0.3f, -0.1f, 0.1f, 0.4f}, 0.70f, {69, 64, 71, 66}, 0.8f, 12, ALG_WIND},   /* 緩んだ鍵の屋根裏 */
    {"A STAIR AND ITS SHADOW", {-0.2f, 0.4f, -0.3f, 0.1f}, 1.00f, {60, 55, 62, 57}, 1.5f, 12, ALG_TWO},       /* 階段とその影 */
};
/* every per-world table has one entry a world: a missing one would be zeros, silently (a check per table) */
#define PER_WORLD(t) typedef char t##_per_world[sizeof t / sizeof t[0] == EN_NWORLD ? 1 : -1]
PER_WORLD(WORLDS);
#define WORLD_GLIDE_S 20.0f
static volatile uint8_t world;

/* Each world's room: where the sound is heard, not what is played. The knobs keep their meaning and their whole
 * travel (Space, Echo, Size, Time, Feedback, Wear, Hiss: each as plain as ever, more is more); the room is what they
 * act in.
 *   dry          the voices themselves: less, they stand further off
 *   space, echo  the sends, times the knobs'
 *   len          what the plate loses each time round, times Size's: less, a longer room
 *   tone         the plate's highs kept each time round (plate.c): less, a darker, softer room
 *   pre          the plate's predelay (ms, to 30): short, the walls near
 *   wash         the echoes into the plate (amb_parts.c): more, the repeats sink into the room; less, they stand apart
 *   slap         the short echo's return: more, a hard wall near by
 *   tape         the loop's highs kept each repeat (echo.c): less, the repeats darken sooner
 *   width        how far apart the tape's two heads sit in the field
 *   motion       how far they wander
 *   hiss         the hiss's colour (age.c): less, darker; as loud either way
 *   gain         the whole, so that no world is louder for its room
 * World 0's is the sound as it was before the worlds had rooms. It glides to the next world's as the music arrives
 * there (ROOM_GLIDE_S: no step, the tails of the last room ringing through it). */
typedef struct {
    float dry, space, echo, len, tone, pre, wash, slap, tape, width, motion, hiss, gain;
} room_t;
enum { ROOM_N = sizeof(room_t) / sizeof(float) };
#define ROOM_0 {1.00f, 1.00f, 1.00f, 1.00f, 0.45f, 30.0f, 0.35f, 0.30f, 0.55f, 0.70f, 0.50f, 0.40f, 1.00f}
static const room_t ROOMS[] = {
    ROOM_0,                                      /* the shallows: as it was */
    /* the horizon: far, vast, dark; the echoes sunk in it */
    {0.70f, 1.50f, 0.80f, 0.55f, 0.28f, 30.0f, 0.70f, 0.10f, 0.42f, 1.00f, 0.30f, 0.22f, 0.60f},
    /* the letter: a small still room, near; a wall close by */
    {1.10f, 0.50f, 0.70f, 1.80f, 0.60f, 5.0f, 0.15f, 0.45f, 0.60f, 0.30f, 0.20f, 0.55f, 1.30f},
    /* the fountain: stone, open to the night, bright; the walls answer */
    {1.00f, 0.90f, 0.60f, 1.20f, 0.75f, 22.0f, 0.20f, 1.00f, 0.68f, 0.90f, 0.60f, 0.70f, 1.05f},
    /* the moss: thick, damp, long; all of it blurs */
    {0.80f, 1.25f, 1.15f, 0.75f, 0.24f, 25.0f, 0.70f, 0.15f, 0.36f, 0.80f, 0.90f, 0.18f, 0.90f},
    /* the attic: wood, close, narrow, dusty; over at once */
    {1.10f, 0.55f, 0.60f, 2.20f, 0.40f, 3.0f, 0.20f, 0.80f, 0.50f, 0.25f, 0.40f, 0.60f, 1.30f},
    /* the stair: a well; the echo clear and wide, apart from the room */
    {0.95f, 0.80f, 1.60f, 0.80f, 0.62f, 30.0f, 0.08f, 0.30f, 0.70f, 1.00f, 0.15f, 0.35f, 1.10f},
};
PER_WORLD(ROOMS);
#define ROOM_GLIDE_S 5.0f
static room_t room = ROOM_0;                     /* the room now */
volatile float en_room_ms;                       /* (tests) its predelay now, ms: where the room is on its way */
static void room_step(uint32_t n, int at_once)   /* once a chunk (at_once: there, as at boot) */
{
    const float *to = (const float *)&ROOMS[world];
    float *is = (float *)&room, k = at_once ? 1.0f : fm_minf((float)n * (1.0f / (ROOM_GLIDE_S * EN_SR)), 1.0f);
    int i;
    for (i = 0; i < ROOM_N; i++)
        is[i] += k * (to[i] - is[i]);
    pl_tone = room.tone;
    pl_pre = fm_clampf(room.pre * (0.001f * EN_SR), 1.0f, (float)PRE_N);
    mix_dry = room.dry;
    mix_wash = room.wash;
    echo_width = room.width;
    mix_slap = room.slap;
    echo_tone = room.tape;
    age_hiss_tone = room.hiss;
    en_room_ms = room.pre;
}
volatile uint8_t en_alg;
static float wbias[EN_NSTATE], wcycles = 1.0f;   /* the lean and the cycles' scale, gliding to the world's */
const char *en_world_name(int w) { return WORLDS[(unsigned)w % EN_NWORLD].name; }

/* -------------------------------------------------- the hidden state --- */
/* Four quantities nobody sees (named for paper: they are never shown), each -1..1, 0 neutral. They lean the
 * generator, never the knobs (the knobs adjust, plainly; these only bend what the generator chooses, within bounds):
 *   S_LIGHT   light:  a brighter mode, a higher register, the low voice less often
 *   S_BLEED   bleed:  longer notes, the answer more often
 *   S_FOLD    fold:   wider steps, more changes, the root may wander, and an older motif folds back
 *   S_MARGIN  margin: longer rests, a slower beat, fewer notes to a motif
 * Three slow cycles of unequal length move their resting point (nothing done, the place still turns), and the
 * keys' offerings move them further: an offering falls into a reservoir, which seeps into the state over seconds
 * (one quantity bleeding a little into the next), and what it moved relaxes back over minutes. A key gives a mix
 * across the four (its register, white or black, its pitch, and chance; the register's lean turning with the long
 * cycle), so no key does one thing, nor the same thing for long. */
/* the cycles' lengths wander: each turn ends with a new length to drift toward, within its own range (the ranges
 * never overlap, so the three stay unequal; the shortest, the breath, never under 50 s) */
static const float PER_LO[3] = {50.0f, 120.0f, 300.0f}, PER_HI[3] = {100.0f, 230.0f, 600.0f};
static float per[3], per_to[3];                  /* the lengths now, and where they drift (s) */
#define PER_DRIFT_S 60.0f
volatile float en_period[3];
#define SEEP_S 9.0f                              /* the reservoir's seepage into the state */
#define FADE_S 150.0f                            /* the state's return, once moved */
volatile float en_state[EN_NSTATE];
volatile float en_offset[EN_NSTATE];
volatile uint32_t en_offers;
static float pend[EN_NSTATE], off[EN_NSTATE], st[EN_NSTATE];
static float cyc[3];                             /* the cycles' phases, in turns */
static int8_t gift_pc = -1;                      /* the last offered key's pitch class (-1 none), for a motif */
/* the splash: when the drop meets the water (as the screen has it), the offering's lean at once and large, gone in a
 * second or two (the slow seepage after it, as ever); and the sound itself stirred meanwhile: smeared (the fold),
 * darker or opener (the light), thrown into the echo (the bleed), hushed or swollen (the margin) */
#define SPLASH_WAIT_S 0.38f                      /* the drop's fall (the screen's DROP_FALL_MS) */
#define SPLASH_S 0.8f                            /* its decay */
#define SPLASH_K 3.0f                            /* how much larger than what seeps in */
static float spl_q[EN_NSTATE], spl[EN_NSTATE], spl_t, spl_e, spl_wait;   /* spl_e follows spl_t in ~15 ms (no click) */
static float gen_left;                           /* (the generator's: a splash brings its next event near) */
static float spl_echo = 1.0f, spl_gain = 1.0f, spl_wet = 1.0f;   /* the splash's on the echo's send, the whole, the
                                                  * echoes' and the plate's return (their tails swell) */
volatile float en_splash;                        /* (UI, tests) the splash now, 0..1 */

/* each pitch class's lean across LIGHT, BLEED, FOLD, MARGIN: a fixed, uneven mix */
static const int8_t PC_MIX[12][EN_NSTATE] = {
    {3, 2, -1, 2}, {-1, 3, 3, -2}, {2, -1, 1, 3}, {1, 3, 2, -1}, {3, -1, -2, 2}, {-2, 2, 1, 3},
    {1, -2, 3, 1}, {3, 1, -1, -1}, {-1, 3, -2, 2}, {2, 2, 1, -2}, {1, -1, 3, 2}, {2, 1, -2, 3},
};

static void offer(int key, int strength)         /* key 0..26 (F3..G5), strength 0..100 */
{
    int i, pc = (key + 5) % 12;
    int black = (0x54A >> pc) & 1;               /* C# D# F# G# A# */
    float m = 0.17f * offer_k * (float)strength * 0.01f, q[EN_NSTATE];
    float reg = (float)(key - 13) * (1.0f / 13.0f) * 1.4f, turn = cyc[2] * FM_TWO_PI;
    /* the register's meaning turns with the long cycle: high keys lighten for a while, then widen the margin,
     * then darken, then narrow it (and low keys the other way); nobody can count on it for long */
    q[S_LIGHT] = reg * fm_cosf(turn);
    q[S_BLEED] = 0.0f;
    q[S_FOLD] = black ? 0.8f : -0.2f;          /* black keys fold */
    q[S_MARGIN] = (black ? -0.3f : 0.4f) + reg * fm_sinf(turn);
    for (i = 0; i < EN_NSTATE; i++) {
        float d = m * (q[i] + (float)PC_MIX[pc][i] * 0.25f + 0.5f * (frand() * 2.0f - 1.0f));
        pend[i] += d;
        spl_q[i] += SPLASH_K * d;
    }
    if (spl_wait <= 0.0f)
        spl_wait = SPLASH_WAIT_S * EN_SR;
    if (strength >= 100) {
        gift_pc = (int8_t)pc;
        en_offers++;
    }
}

static void state_step(uint32_t n)
{
    static const float AMP[EN_NSTATE] = {0.45f, 0.4f, 0.35f, 0.5f};
    float seep = (float)n * (1.0f / (SEEP_S * EN_SR)), fade = (float)n * (1.0f / (FADE_S * EN_SR));
    float base[EN_NSTATE];
    int i;
    for (i = 0; i < 3; i++) {                    /* the phase runs on, whatever the length does: no jumps */
        per[i] += (per_to[i] - per[i]) * (float)n * (1.0f / (PER_DRIFT_S * EN_SR));
        cyc[i] += (float)n / (per[i] * wcycles * pace * EN_SR);
        if (cyc[i] >= 1.0f) {
            cyc[i] -= 1.0f;
            per_to[i] = PER_LO[i] + (PER_HI[i] - PER_LO[i]) * frand();
        }
        en_period[i] = per[i] * wcycles * pace;
    }
    base[S_MARGIN] = depth[0] * fm_sinf(cyc[0] * FM_TWO_PI);          /* the breath: rests long and short */
    base[S_LIGHT] = depth[1] * fm_sinf(cyc[1] * FM_TWO_PI);           /* the tide */
    base[S_BLEED] = 0.5f * (depth[1] + depth[2]) * fm_sinf((cyc[1] + cyc[2]) * FM_TWO_PI);
    base[S_FOLD] = depth[2] * fm_sinf(cyc[2] * FM_TWO_PI);            /* the long turn */
    {
        const world_t *w = &WORLDS[world];
        float g = (float)n * (1.0f / (WORLD_GLIDE_S * EN_SR));
        wcycles += (w->cycles - wcycles) * g;
        for (i = 0; i < EN_NSTATE; i++)
            wbias[i] += (w->bias[i] - wbias[i]) * g;
    }
    if (spl_wait > 0.0f && (spl_wait -= (float)n) <= 0.0f) {   /* the drop meets the water */
        float e = 0.0f;
        for (i = 0; i < EN_NSTATE; i++) {
            spl[i] = fm_clampf(spl[i] + spl_q[i], -1.5f, 1.5f);
            e += fm_fabsf(spl_q[i]);
            spl_q[i] = 0.0f;
        }
        spl_t = fm_minf(spl_t + 0.4f + 2.0f * e, 1.0f);
        if (en_playing && !en_recording && gen_left > 0.06f * EN_SR && frand() < 0.85f)
            gen_left = 0.06f * EN_SR;            /* the music answers soon */
    }
    {
        float k = fm_expf(-(float)n / (SPLASH_S * EN_SR));
        for (i = 0; i < EN_NSTATE; i++)
            spl[i] *= k;
        spl_t *= k;
        spl_e += (spl_t - spl_e) * fm_minf((float)n * (1.0f / (0.015f * EN_SR)), 1.0f);
        en_splash = spl_e;
    }
    for (i = 0; i < EN_NSTATE; i++) {
        float f = pend[i] * seep;
        pend[i] -= f;
        off[i] += 0.85f * f;
        off[(i + 1) % EN_NSTATE] += 0.15f * f;   /* a little bleeds into the next */
        off[i] -= off[i] * fade;
        off[i] = fm_clampf(off[i], -1.0f, 1.0f);
        st[i] = fm_tanhf(wbias[i] + drift * (AMP[i] * base[i] + off[i] + spl[i]));   /* soft at the ends: never pinned */
        en_state[i] = st[i];
        en_offset[i] = off[i];
    }
}

/* -------------------------------------------------- the generator --- */
/* The scales, the roots and the memory; the motifs themselves (written in, washed away) are below.
 * A rest after each pass (Density shortens it, S_MARGIN lengthens it). A new motif takes its scale from the state
 * (S_LIGHT: a darker rung of the world's ladder .. a brighter; S_FOLD: a rung up), and sometimes the pitch of the last
 * offering, changed into the scale; or, the deeper the fold, one of the last few motifs comes back (its degrees read in
 * the scale of now).
 * Each world has its own ladder (LADDER): five scales, the darkest first, a rung differing from the next by a note or
 * two, so the light turns the colour without a jolt. The ladders are what tell the worlds' harmony apart:
 *   SHALLOWS  the plain pentatonics, as the music was before there were worlds
 *   HORIZON   no third where it rests (fourths and fifths, open); the third comes only when the light is high
 *   LETTER    five notes with a semitone among them: a line in shade (a minor third, a major sixth), a line in light
 *             (a major ninth's notes)
 *   FOUNTAIN  bright figures: a major ninth's notes where it rests, a flat seventh when the light is low
 *   MOSS      six notes, one soft semitone, no tritone (the hexachords): thicker than the pentatonics
 *   ATTIC     the fifth gives way to the sharp fourth: keys that hang a little loose
 *   STAIR     seven notes, the modes: a step of the stair is a step of a scale; the third (and so the shadow's
 *             chord) minor in shade, major in light */
enum { SC_MINOR5, SC_YO, SC_MAJOR5, SC_SEVENTH, SC_LYDIAN, SC_SUS, SC_SUS_DARK, SC_HIRA, SC_MIN9, SC_KUMOI, SC_MAJ9,
       SC_LYD7, SC_MIXO5, SC_LYD9, SC_HEX_MIN, SC_HEX_OPEN, SC_HEX_MAJ, SC_LYD5, SC_LYD_NO5, SC_AEOLIAN, SC_DORIAN,
       SC_MIXO, SC_IONIAN, NSCALE };
static const int8_t SCALE[NSCALE][8] = {         /* the length first, then the steps over the root */
    {5, 0, 3, 5, 7, 10},                         /* minor pentatonic */
    {5, 0, 2, 5, 7, 9},                          /* the yo scale */
    {5, 0, 2, 4, 7, 9},                          /* major pentatonic */
    {6, 0, 2, 4, 7, 9, 11},                      /* with the seventh */
    {7, 0, 2, 4, 6, 7, 9, 11},                   /* lydian */
    {5, 0, 2, 5, 7, 10},                         /* suspended: no third, a flat seventh */
    {5, 0, 5, 7, 8, 10},                         /* its darker side: the second gives way to a flat sixth */
    {5, 0, 2, 3, 7, 8},                          /* hirajoshi: a minor third and a flat sixth, two semitones */
    {5, 0, 2, 3, 7, 10},                         /* a minor ninth's notes */
    {5, 0, 2, 3, 7, 9},                          /* kumoi: a minor third, a major sixth */
    {5, 0, 2, 4, 7, 11},                         /* a major ninth's notes */
    {5, 0, 4, 6, 7, 11},                         /* a major seventh's, with the sharp fourth */
    {5, 0, 2, 4, 7, 10},                         /* a major third and a flat seventh */
    {6, 0, 2, 4, 6, 7, 11},                      /* a major ninth's, with the sharp fourth */
    {6, 0, 2, 3, 5, 7, 10},                      /* the hexachords: minor .. */
    {6, 0, 2, 5, 7, 9, 10},                      /* .. open (no third) .. */
    {6, 0, 2, 4, 5, 7, 9},                       /* .. major (the fourth is with the seventh, above) */
    {5, 0, 2, 4, 6, 9},                          /* major pentatonic, its fifth turned to the sharp fourth */
    {6, 0, 2, 4, 6, 9, 11},                      /* and with the seventh */
    {7, 0, 2, 3, 5, 7, 8, 10},                   /* the modes: aeolian .. */
    {7, 0, 2, 3, 5, 7, 9, 10},                   /* .. dorian .. */
    {7, 0, 2, 4, 5, 7, 9, 10},                   /* .. mixolydian .. */
    {7, 0, 2, 4, 5, 7, 9, 11},                   /* .. ionian (lydian above) */
};
static const char *const SCALE_NAME[NSCALE] = {
    "MINOR PENTATONIC", "YO", "MAJOR PENTATONIC", "WITH THE SEVENTH", "LYDIAN", "SUSPENDED", "DARK SUSPENDED",
    "HIRAJOSHI", "MINOR NINTH", "KUMOI", "MAJOR NINTH", "LYDIAN SEVENTH", "MIXOLYDIAN PENTATONIC", "LYDIAN NINTH",
    "MINOR HEXACHORD", "OPEN HEXACHORD", "MAJOR HEXACHORD", "LYDIAN PENTATONIC", "LYDIAN, NO FIFTH", "AEOLIAN",
    "DORIAN", "MIXOLYDIAN", "IONIAN",
};
#define NRUNG 5
static const uint8_t LADDER[][NRUNG] = {         /* each world's, the darkest first */
    {SC_MINOR5, SC_YO, SC_MAJOR5, SC_SEVENTH, SC_LYDIAN},            /* SHALLOWS OF MEMORY */
    {SC_SUS_DARK, SC_SUS, SC_YO, SC_MAJOR5, SC_SEVENTH},             /* BEHIND THE HORIZON */
    {SC_HIRA, SC_MIN9, SC_KUMOI, SC_MAJ9, SC_LYD7},                  /* THE UNREAD LETTER */
    {SC_SUS, SC_MIXO5, SC_MAJOR5, SC_MAJ9, SC_LYD9},                 /* THE FOUNTAIN AFTER CLOSING */
    {SC_HEX_MIN, SC_HEX_OPEN, SC_HEX_MAJ, SC_SEVENTH, SC_LYDIAN},    /* WHERE LIGHT BECOMES MOSS */
    {SC_SUS, SC_YO, SC_MAJOR5, SC_LYD5, SC_LYD_NO5},                 /* THE ATTIC OF LOOSE KEYS */
    {SC_AEOLIAN, SC_DORIAN, SC_MIXO, SC_IONIAN, SC_LYDIAN},          /* A STAIR AND ITS SHADOW */
};
PER_WORLD(LADDER);
const char *en_scale_name(int s) { return SCALE_NAME[(unsigned)s % NSCALE]; }
int en_scale_len(int s) { return SCALE[(unsigned)s % NSCALE][0]; }
#define MOT_MAX 7
static int8_t mot_deg[MOT_MAX], mot_dur[MOT_MAX];
static int mot_len, mot_i, mot_reps, scale_i = SC_MAJOR5, root = 65;
static float root_due = 60.0f;                   /* seconds before the root may move (at a phrase's edge) */
/* each world's root stays this long on average (s); a fold hastens it; held: it stays */
static const float ROOT_STAY[] = {150.0f, 210.0f, 150.0f, 180.0f, 200.0f, 160.0f, 240.0f};
PER_WORLD(ROOT_STAY);
static float beat_len = 0.8f * EN_SR;            /* the world's beat (S_MARGIN: up to 15 % either way) */
static float gen_left;                           /* samples to the next event */
static uint8_t phrase_end;                       /* a phrase (a pass, a line, the fountain's rounds, a swell) ended:
                                                  * bit 0 the pulse's to take (pulse.c), bit 1 the chords', bit 2 a
                                                  * crossing's (to the next world), bit 3 the hush's */
volatile uint8_t en_scale;

static int deg_note(int d)                       /* scale degree (0 the root) to a MIDI note */
{
    int n = SCALE[scale_i][0], o = d >= 0 ? d / n : -((n - 1 - d) / n);
    return root + 12 * o + SCALE[scale_i][1 + d - n * o];
}

/* Each world's low voice and answer, where it gives them its own way (the rest: as the world's way of making music
 * has them, and as before):
 *   low   0 the root, two octaves down; 1 the music's own note (the line's first word), low
 *         (so the low voice moves with the music, and never rubs against the note it is under; the root where that
 *         note is a semitone from the root's chord, which the chords play)
 *   ans   0 the answer WORLDS[].answer semitones over the lead; else this many steps of the scale from the lead
 *         (always in the scale; a step further where that is a tritone or a semitone from the lead) */
typedef struct {
    int8_t low, ans;
} roles_t;
static const roles_t ROLES[] = {
    {0, 0},                                      /* the shallows: as ever */
    {0, 0},                                      /* the horizon: (its chord's tones: the drone's own) */
    {1, -2},                                     /* the letter: the low voice the line's first word; a word read again
                                                  * lower, as half remembered */
    {0, 0},                                      /* the fountain: (the answer an octave under: WORLDS[]) */
    {0, 0},                                      /* the moss: (a loop of its own) */
    {0, 0},                                      /* the attic: (a chime struck in another voice) */
    {0, 0},                                      /* the stair: (its shadow, on every note) */
};
PER_WORLD(ROLES);
/* A phrase's shape: its notes not all as strong, but rising to a crest and easing off after it, the last the softest,
 * as a phrase is played by hand. The strike's strength is the voice's loudness and its brightness both (play_shaped),
 * so the crest is a little brighter too. Where each world's crest falls (PHRASE_CREST, the phrase's way through, 0..1;
 * less than 0: none, as before; the attic's gusts, the fountain's height, the drone's swells and the loops have their
 * own):
 *   the shallows  past the middle, as a sentence
 *   the letter    at the first word, as a line's capital, falling after it
 *   the stair     at the far step, the walk's end (and each walk a little stronger than the last, to the longest) */
static const float PHRASE_CREST[] = {0.6f, -1.0f, 0.0f, -1.0f, -1.0f, -1.0f, 1.0f};
PER_WORLD(PHRASE_CREST);
#define CREST_LO 0.78f                           /* the first note's (the crest not at the start) */
#define CREST_HI 1.14f                           /* the crest's */
#define CREST_END 0.66f                          /* the last note's (the crest not at the end) */
static float phrase_shape(int i, int len)        /* note i of len: its strength, times (on the whole as strong as
                                                  * before: the shape over its mean) */
{
    float c = PHRASE_CREST[world], x, mean = c * 0.5f * (CREST_LO + CREST_HI) + (1.0f - c) * 0.5f * (CREST_HI + CREST_END);
    if (c < 0.0f || len < 2)
        return 1.0f;
    x = (float)i / (float)(len - 1);
    if (x <= c)
        return (c > 0.0f ? CREST_LO + (CREST_HI - CREST_LO) * x / c : CREST_HI) / mean;
    return (CREST_HI + (CREST_END - CREST_HI) * (x - c) / (1.0f - c)) / mean;
}

static int scale_has(int semis);
static int low_note(int deg)                     /* the low voice, under a note of degree deg */
{
    static const int8_t CT[3] = {0, 0, 7};       /* the root's chord (its third: the scale's) */
    int n, rel, i;
    if (!ROLES[world].low)
        return root - 24;
    n = deg_note(deg);
    rel = ((n - root) % 12 + 12) % 12;
    for (i = 0; i < 3; i++) {                    /* a semitone from the root's chord (the chords play it): the root */
        int c = i == 1 ? (scale_has(3) ? 3 : 4) : CT[i], dd = rel - c < 0 ? c - rel : rel - c;
        if (dd == 1 || dd == 11)
            return root - 24;
    }
    while (n > 47)
        n -= 12;
    while (n < 36)
        n += 12;
    return n;
}
static int answer_note(int deg, int note)        /* the answer to the lead's note (degree deg) */
{
    int a = ROLES[world].ans ? deg_note(deg + ROLES[world].ans) : note + WORLDS[world].answer;
    if (ROLES[world].ans) {                      /* (a tritone or a semitone from the lead: one step further) */
        int pc = ((a - note) % 12 + 12) % 12;
        if (pc == 6 || pc == 1 || pc == 11)
            a = deg_note(deg + ROLES[world].ans + (ROLES[world].ans < 0 ? -1 : 1));
    }
    while (a > 93)
        a -= 12;
    while (a < 48)
        a += 12;
    return a;
}

static int pc_degree(int pc)                     /* a pitch class to the nearest degree of the scale, low octave */
{
    int n = SCALE[scale_i][0], i, best = 0, bd = 99, rel = ((pc - root) % 12 + 12) % 12;
    for (i = 0; i < n; i++) {
        int dd = SCALE[scale_i][1 + i] - rel;
        dd = dd < 0 ? -dd : dd;
        dd = dd > 6 ? 12 - dd : dd;
        if (dd < bd) {
            bd = dd;
            best = i;
        }
    }
    return best;
}

#define MEM 4                                    /* motifs remembered, to fold back */
static struct {
    int8_t deg[MOT_MAX], dur[MOT_MAX];
    uint8_t len;
} mem[MEM];
static int mem_n, mem_w;
volatile uint32_t en_recalls;

static void motif_keep(void)                     /* the motif ending, into the memory */
{
    int i;
    for (i = 0; i < mot_len; i++) {
        mem[mem_w].deg[i] = mot_deg[i];
        mem[mem_w].dur[i] = mot_dur[i];
    }
    mem[mem_w].len = (uint8_t)mot_len;
    for (i = 0; i < mot_len && i < EN_FIG; i++) {   /* for the screen */
        en_mem_deg[mem_w][i] = mot_deg[i];
        en_mem_dur[mem_w][i] = mot_dur[i];
    }
    en_mem_len[mem_w] = (uint8_t)mot_len;
    mem_w = (mem_w + 1) % MEM;
    if (mem_n < MEM)
        mem_n++;
}

static uint8_t fig_vary_pending;
static int reps_new(void)                        /* passes of a motif: Repeat 50: 2..4 */
{
    int r = (int)(repeat * 4.0f) + irand(3);
    return r < 1 ? 1 : r;
}

static void fig_motif(void)                      /* the motif, for the screen */
{
    int i;
    for (i = 0; i < mot_len && i < EN_FIG; i++) {
        en_fig_deg[i] = mot_deg[i];
        en_fig_dur[i] = mot_dur[i];
    }
    en_fig_len = (uint8_t)mot_len;
    en_fig_scale = (uint8_t)SCALE[scale_i][0];
}

static int margin_cut(void)                      /* notes a motif loses to the margin */
{
    return st[S_MARGIN] > 0.2f && frand() < st[S_MARGIN] ? 1 + irand(2) : 0;
}

static void scale_pick(void)                     /* the scale from the state: a rung of the world's ladder, S_LIGHT
                                                  * darker .. brighter */
{
    float x = 2.0f + 2.4f * st[S_LIGHT] + (st[S_FOLD] > 0.4f ? 0.7f : 0.0f) + 0.6f * (frand() - 0.5f);
    scale_i = LADDER[world][x < 0.0f ? 0 : x > (float)(NRUNG - 1) ? NRUNG - 1 : (int)(x + 0.5f)];
    en_scale = (uint8_t)scale_i;
}

static int scale_has(int semis)                  /* a step over the root, in the scale of now */
{
    int i;
    for (i = 1; i <= SCALE[scale_i][0]; i++)
        if (SCALE[scale_i][i] == semis)
            return 1;
    return 0;
}

static void root_wander(void)                    /* (at a phrase's edge) the root moves, when it is due: to another
                                                  * of the world's */
{
    int r;
    if (root_due > 0.0f || en_held)
        return;
    do
        r = WORLDS[world].roots[irand(4)];
    while (r == root);
    root = r;
    root_due = ROOT_STAY[world] * (0.6f + 0.8f * frand());
}

static void root_tick(uint32_t n)                /* (control) its time runs, faster in a fold */
{
    if (!en_held && en_playing)
        root_due -= (float)n * (1.0f / EN_SR) * (1.0f + 0.8f * fm_maxf(st[S_FOLD], 0.0f));
}

/* -------------------------------------------------------- the drone --- */
/* ALG_DRONE: chords that swell and fall back, a low tone under every second or third, now and then one note of a
 * melody above. Any kit's voices, stretched (a slow attack, a long fall). The state leans it: light the register,
 * bleed the overlap (swells come sooner), margin the space between, fold how often the chord moves; an offering's
 * pitch joins the next chord. */
static int drone_deg, drone_k, drone_chord;     /* drone_chord: the chord's lowest degree (for ARP) */

static void drone_event(void)
{
    static const int8_t STEP[4] = {2, -2, 3, -1};
    int n = SCALE[scale_i][0], base = n + (int)((float)n * 0.3f * st[S_LIGHT]), i, tones;
    drone_chord = base + drone_deg;
    float gap;
    if (drone_k % (2 + irand(2)) == 0)           /* the low tone: the root, or the chord's own */
        play_shaped(R_LOW, deg_note(drone_deg % n) - 24, 0.55f, 0.0f, 0, 2.5f, 1500.0f);
    tones = 2 + (frand() < 0.3f + 0.3f * st[S_BLEED]);
    for (i = 0; i < tones; i++) {                /* the chord: from its degree, every other step of the scale */
        int d = base + drone_deg + 2 * irand(3), note;
        if (i == 0 && gift_pc >= 0) {            /* the offering, in the chord */
            d = pc_degree(gift_pc) + n;
            gift_pc = -1;
        }
        en_fig_deg[i] = (int8_t)d;               /* for the screen */
        en_fig_dur[i] = 4;
        note = deg_note(d);
        while (note > 84)
            note -= 12;
        play_shaped(i ? R_ANSWER : R_LEAD, note, 0.45f + 0.15f * frand(), 0.7f * (frand() * 2.0f - 1.0f),
                    irand((int)(1.5f * EN_SR)), 3.0f, 900.0f);
    }
    en_fig_len = (uint8_t)tones;
    en_fig_pos = 0;
    en_fig_scale = (uint8_t)n;
    if (frand() < 0.18f + 0.2f * fm_maxf(st[S_FOLD], 0.0f)) {   /* one note of a melody, plain */
        int note = deg_note(base + n + irand(n));
        while (note > 89)
            note -= 12;
        play(R_LEAD, note, 0.4f, 0.4f * (frand() * 2.0f - 1.0f), (int32_t)(beat_len * (2.0f + 3.0f * frand())));
    }
    if (!en_held && frand() < (0.25f + 0.3f * fm_maxf(st[S_FOLD], 0.0f)) * 2.0f * change) {   /* the chord moves */
        drone_deg += STEP[irand(4)];
        drone_deg = drone_deg < 0 ? 0 : drone_deg > n ? n : drone_deg;
    }
    if ((drone_k % 4 == 3 || root_due <= 0.0f) && !en_held) {   /* now and then, a new colour; the root when due */
        scale_pick();
        root_wander();
    }
    drone_k++;
    phrase_end = 15;
    gap = (6.0f + 8.0f * frand()) * (1.0f + 0.6f * st[S_MARGIN]) * (1.0f - 0.3f * st[S_BLEED]) * (1.6f - density) *
          (0.5f + length);                       /* Length: the swells' length */
    gen_left += beat_len * gap;
}

/* -------------------------------------------------------------- loops --- */
/* ALG_LOOPS: four loops of unequal length, each a note or two, sounding as their lengths come round; they drift in
 * and out of step (as tape loops do). The state leans them: the margin stretches the lengths, bleed lengthens the
 * notes, light lifts the register, fold now and then moves a note or wakes a loop's second one; an offering's pitch
 * becomes the next loop's second note. Their positions (UI) show on the screen. */
#define NLOOP 4
static const float LOOP_S[NLOOP] = {6.1f, 7.7f, 9.4f, 12.9f};
static const uint8_t LOOP_ROLE[NLOOP] = {R_LEAD, R_ANSWER, R_LEAD, R_LOW};
static struct {
    float left, len;                             /* samples to its next sound, its length now */
    int8_t deg[2];
    uint8_t two, i;                              /* two notes (alternating), the next */
} loop[NLOOP];
volatile float en_loop_ph[NLOOP];

static float loop_len(int i)
{
    return LOOP_S[i] * (1.0f + 0.35f * st[S_MARGIN]) * (1.3f - 0.6f * density) * (0.5f + length) * EN_SR;
}

static void loops_begin(void)
{
    static const int8_t DEG[NLOOP] = {0, 2, 5, 0};   /* (of six notes: the root, the third, the sixth or seventh) */
    int i, n = SCALE[scale_i][0];
    for (i = 0; i < NLOOP; i++) {
        loop[i].len = loop_len(i);
        loop[i].left = (float)EN_SR * (0.3f + 1.2f * (float)i);   /* they come in one by one */
        loop[i].deg[0] = (int8_t)(DEG[i] + (i < 3 ? n : 0));
        loop[i].deg[1] = (int8_t)(loop[i].deg[0] + 1 + irand(2));
        loop[i].two = 0;
        loop[i].i = 0;
    }
}

static void loops_tick(uint32_t n)               /* (control) the loops run on; their places for the screen */
{
    int i;
    for (i = 0; i < NLOOP; i++) {
        loop[i].left -= (float)n;
        en_loop_ph[i] = fm_clampf(1.0f - loop[i].left / loop[i].len, 0.0f, 1.0f);
    }
}

static void loops_event(void)
{
    int i, n = SCALE[scale_i][0];
    float next = 1e9f, lift = (float)(int)((float)n * 0.3f * st[S_LIGHT]);
    for (i = 0; i < NLOOP; i++) {
        int note;
        if (loop[i].left >= 1.0f)
            continue;
        note = deg_note(loop[i].deg[loop[i].two ? loop[i].i : 0] + (i < 3 ? (int)lift : 0));
        if (i == 3)
            note -= 12;
        while (note > 89)
            note -= 12;
        play_shaped(LOOP_ROLE[i], note, i == 3 ? 0.5f : 0.4f + 0.15f * frand(), -0.6f + 0.4f * (float)i, 0,
                    1.0f + 0.8f * fm_maxf(st[S_BLEED], 0.0f), 0.0f);
        loop[i].i ^= 1;
        if (gift_pc >= 0 && i < 3) {             /* the offering: this loop's second note */
            loop[i].deg[1] = (int8_t)(pc_degree(gift_pc) + n);
            loop[i].two = 1;
            gift_pc = -1;
        } else if (frand() < (0.04f + 0.12f * fm_maxf(st[S_FOLD], 0.0f)) * 2.0f * change) {   /* a note moves, or a second wakes */
            if (irand(2))
                loop[i].deg[irand(2)] += (int8_t)(irand(2) ? 1 : -1);
            else
                loop[i].two ^= 1;
        }
        loop[i].len = loop_len(i);
        loop[i].left += loop[i].len;
        if (loop[i].left < 1.0f)                 /* (long behind: start its round afresh) */
            loop[i].left = loop[i].len * (0.2f + 0.8f * frand());
    }
    for (i = 0; i < NLOOP; i++) {
        next = fm_minf(next, loop[i].left);
        en_fig_deg[i] = loop[i].deg[0];          /* for the screen: each loop's note, its length (s) */
        en_fig_dur[i] = (int8_t)(loop[i].len * (1.0f / EN_SR) + 0.5f);
    }
    en_fig_len = NLOOP;
    en_fig_scale = (uint8_t)n;
    gen_left = fm_maxf(next, 1.0f);
    if (!en_held && (root_due <= 0.0f || frand() < 0.03f)) {   /* rarely, the colour turns under them; the root
                                                               * when due */
        scale_pick();
        root_wander();
    }
}

/* ------------------------------------------------------------ a letter --- */
/* ALG_LETTER: single points, far apart. A few pitches (the letter's words: LET_W of them, spread over two octaves and
 * more) and lines made of them: each point alone, a leap from the last, at uneven distances (no grid: a beat or a few,
 * and a fraction); a long silence after each line. A line may be read again (Repeat), a word exchanged for another
 * (Change), lines are longer or shorter (Length), an older line comes back (Memory, and the fold). In the margin some
 * points stay unread: written, not sounded. Light lifts the words, bleed lets them ring (and the answer now and then
 * reads one again, much later); an offering becomes a word, and the next line begins with it. The line is the motif's
 * arrays (mot_*: degrees, distances in beats), so the memory, REC and ARP read it as they read a motif. */
#define LET_W 5
static int8_t let_word[LET_W];

static int letter_word_new(int n)                /* a word: anywhere from under the middle to well over it */
{
    return n / 2 + (int)((float)n * 0.4f * st[S_LIGHT]) + irand(2 * n + 1);
}

static void letter_words(void)                   /* a new vocabulary (a world begins) */
{
    int i, n = SCALE[scale_i][0];
    for (i = 0; i < LET_W; i++)
        let_word[i] = (int8_t)letter_word_new(n);
}

static void letter_line(void)
{
    int i, n = SCALE[scale_i][0], w = -1, prev = -99;
    scale_pick();
    root_wander();
    n = SCALE[scale_i][0];
    if (mot_len)
        motif_keep();
    if (frand() < 0.6f * change + 0.3f * fm_maxf(st[S_FOLD], 0.0f))   /* a word exchanged */
        let_word[irand(LET_W)] = (int8_t)letter_word_new(n);
    if (gift_pc >= 0) {                          /* the offering, a word; the line begins with it */
        w = irand(LET_W);
        let_word[w] = (int8_t)(pc_degree(gift_pc) + n * (1 + irand(2)));
        gift_pc = -1;
    } else if (mem_n >= 2 && frand() < 0.24f * memory + 0.6f * fm_maxf(st[S_FOLD], 0.0f)) {   /* an older line */
        int m = (mem_w - 2 - irand(mem_n - 1) + 2 * MEM) % MEM;
        mot_len = mem[m].len < 2 ? 2 : mem[m].len;
        for (i = 0; i < mot_len; i++) {
            mot_deg[i] = mem[m].deg[i];
            mot_dur[i] = mem[m].dur[i] < 1 ? 1 : mem[m].dur[i];
        }
        mot_reps = 1;
        mot_i = 0;
        en_recalls++;
        fig_motif();
        return;
    }
    mot_len = 2 + (int)(length * 4.0f) + irand(2) - margin_cut();   /* Length 50: 4..5 */
    mot_len = mot_len < 2 ? 2 : mot_len > MOT_MAX ? MOT_MAX : mot_len;
    for (i = 0; i < mot_len; i++) {
        int k, t;
        if (i > 0 || w < 0)                      /* a word, not the last one, and a leap from it if one can */
            for (t = 0; t < 4; t++) {
                k = irand(LET_W);
                w = let_word[k] != prev ? k : w;
                if (let_word[k] - prev >= 2 || prev - let_word[k] >= 2)
                    break;
            }
        if (w < 0)
            w = 0;
        mot_deg[i] = let_word[w];
        prev = let_word[w];
        mot_dur[i] = (int8_t)(1 + irand(3) + (st[S_BLEED] > 0.3f && frand() < st[S_BLEED]));
    }
    mot_reps = 1 + (frand() < repeat) + (frand() < 0.4f * repeat);   /* read once, or again */
    mot_i = 0;
    fig_motif();
}

static void letter_event(void)
{
    if (mot_i < mot_len) {
        int note = deg_note(mot_deg[mot_i]);
        float far = (float)mot_dur[mot_i] + 0.6f * frand() - 0.2f;   /* off any grid */
        while (note > 89)
            note -= 12;
        if (mot_i == 0 || frand() >= 0.35f * fm_maxf(st[S_MARGIN], 0.0f)) {   /* (the margin: unread) */
            float vel = (0.35f + 0.3f * frand()) * phrase_shape(mot_i, mot_len);
            if (mot_i == 0 && frand() < 0.3f - 0.2f * st[S_LIGHT])   /* under a line's first word: the root, low */
                play_shaped(R_LOW, low_note(mot_deg[mot_i]), 0.4f, 0.0f, 0, 1.6f, 0.0f);
            play_shaped(R_LEAD, note, vel, 0.8f * (frand() * 2.0f - 1.0f), 0, 1.4f + 0.8f * fm_maxf(st[S_BLEED], 0.0f),
                        0.0f);
            if (frand() < 0.06f + 0.15f * density + 0.15f * fm_maxf(st[S_BLEED], 0.0f)) {   /* read again, later */
                int ans = answer_note(mot_deg[mot_i], note);
                play_shaped(R_ANSWER, ans, vel * 0.45f, 0.8f * (frand() * 2.0f - 1.0f),
                            (int32_t)(beat_len * (1.5f + 2.0f * frand())), 1.2f, 0.0f);
            }
        }
        gen_left += beat_len * fm_maxf(far, 0.5f);
        en_fig_pos = (uint8_t)mot_i;
        mot_i++;
        return;
    }
    phrase_end = 15;
    {   /* the line is over: a long silence, then it is read again or the next is written */
        float lean = fm_maxf(0.5f + 0.9f * st[S_MARGIN], 0.0f);
        gen_left += beat_len * (4.0f + (1.0f - density) * 10.0f * (0.5f + lean) + 4.0f * frand());
        beat_len = WORLDS[world].beat * tempo * EN_SR * (1.0f + 0.15f * st[S_MARGIN]);
    }
    mot_i = 0;
    if (--mot_reps <= 0 && !en_held)
        letter_line();
}

/* ------------------------------------------------------------ a fountain --- */
/* ALG_FOUNTAIN: one figure, round and round, quick and soft, the eighths never stopping: it rises to a height and
 * falls back, keeping its shape while no round is quite the last. After some rounds (Repeat) it may change a little
 * (Change: its height, its foot, a note longer or shorter, where it starts); Length: 3..7 notes; an older figure comes
 * back (Memory, the fold). The margin and a low Density leave notes out (and a round holds its breath), light lifts
 * it, fold lifts its height, bleed lets the notes ring; the low voice under it every few rounds, the answer at its
 * height now and then. An offering becomes its height. The figure is the motif's arrays (mot_*), as the letter's. */
static int fnt_k, fnt_changes;

static void fountain_build(int foot, int peak, int len)   /* up from the foot to the height, and back toward it */
{
    int i, up = (len + 1) / 2, down = len - up;
    len = len < 3 ? 3 : len > MOT_MAX ? MOT_MAX : len;
    up = (len + 1) / 2;
    down = len - up;
    if (peak < foot + 2)
        peak = foot + 2;
    for (i = 0; i < up; i++)
        mot_deg[i] = (int8_t)(up > 1 ? foot + (peak - foot) * i / (up - 1) : peak);
    for (i = 0; i < down; i++)                   /* (not all the way down: the next round starts there) */
        mot_deg[up + i] = (int8_t)(peak - (peak - foot) * (i + 1) / (down + 1));
    for (i = 0; i < len; i++)
        mot_dur[i] = 1;
    mot_len = len;
}

static int fountain_len(void) { return 3 + (int)(length * 4.0f + 0.5f) - (frand() < 0.5f ? irand(2) : 0); }

static void fountain_new(void)
{
    int n = SCALE[scale_i][0], foot = n / 2 + (int)((float)n * 0.4f * st[S_LIGHT]);
    fountain_build(foot, foot + 3 + irand(2) + (st[S_FOLD] > 0.3f ? 2 : 0), fountain_len());
    mot_reps = 2 + (int)(repeat * 6.0f) + irand(3);
    mot_i = 0;
    fig_motif();
}

static void fountain_vary(void)
{
    int n = SCALE[scale_i][0], foot = mot_deg[0], peak = foot, len = mot_len, i;
    for (i = 0; i < mot_len; i++) {
        foot = mot_deg[i] < foot ? mot_deg[i] : foot;
        peak = mot_deg[i] > peak ? mot_deg[i] : peak;
    }
    motif_keep();
    if (gift_pc >= 0) {                          /* the offering: its height */
        peak = pc_degree(gift_pc) + n;
        while (peak < foot + 2)
            peak += n;
        gift_pc = -1;
    } else if (mem_n >= 2 && frand() < 0.2f * memory + 0.4f * fm_maxf(st[S_FOLD], 0.0f)) {   /* an older figure */
        int m = (mem_w - 2 - irand(mem_n - 1) + 2 * MEM) % MEM;
        if (mem[m].len >= 3) {
            mot_len = mem[m].len;
            for (i = 0; i < mot_len; i++) {
                mot_deg[i] = mem[m].deg[i];
                mot_dur[i] = 1;
            }
            en_recalls++;
            return;
        }
    } else {
        /* its height wanders, but leans back to where the light would have it (no climb to the ceiling) */
        int home = n / 2 + (int)((float)n * 0.4f * st[S_LIGHT]);
        int dir = foot > home + 1 ? -1 : foot < home - 1 ? 1 : irand(2) ? 1 : -1;
        switch (irand(4)) {
        case 0: peak += peak - foot > n + 1 ? -1 : peak - foot < 3 ? 1 : irand(2) ? 1 : -1; break;
        case 1: foot += dir; peak += dir; break;
        case 2: len = fountain_len(); break;
        default: {                               /* it starts elsewhere in the same round */
            int8_t t[MOT_MAX];
            int r = 1 + irand(mot_len - 1);
            for (i = 0; i < mot_len; i++)
                t[i] = mot_deg[(i + r) % mot_len];
            for (i = 0; i < mot_len; i++)
                mot_deg[i] = t[i];
            return;
        }
        }
    }
    foot = foot < 0 ? 0 : foot > 2 * n ? 2 * n : foot;
    peak = peak > 3 * n ? 3 * n : peak;
    fountain_build(foot, peak, len);
}

static void fountain_event(void)
{
    int note, i, top = 0;
    float sparse = fm_maxf(0.6f - density, 0.0f);   /* Density under 60: notes left out, rounds apart */
    float drop = fm_clampf(0.04f + 0.4f * fm_maxf(st[S_MARGIN], 0.0f) + 0.6f * sparse, 0.0f, 0.6f);
    if (mot_len < 3)                             /* (a phrase too short, or none: a figure of its own) */
        fountain_new();
    if (mot_i >= mot_len)
        mot_i = 0;
    for (i = 1; i < mot_len; i++)
        top = mot_deg[i] > mot_deg[top] ? i : top;
    if (mot_i == 0 && fnt_k % (3 + irand(2)) == 0)   /* the low voice, every few rounds */
        play_shaped(R_LOW, root - 24 + (irand(3) ? 0 : 7), 0.4f, 0.0f, 0, 1.2f, 0.0f);
    note = deg_note(mot_deg[mot_i]);
    while (note > 89)
        note -= 12;
    if (mot_i == 0 || frand() >= drop) {
        float vel = 0.22f + 0.1f * frand() + (mot_i == top ? 0.08f : 0.0f);
        play_shaped(R_LEAD, note, vel, -0.5f + (float)mot_i / (float)mot_len, irand(400),
                    0.35f + 0.4f * fm_maxf(st[S_BLEED], 0.0f), 0.0f);
        if (mot_i == top && frand() < 0.1f + 0.3f * density) {   /* the answer at its height */
            int ans = answer_note(mot_deg[mot_i], note);
            play_shaped(R_ANSWER, ans, vel * 0.5f, 0.6f * (frand() * 2.0f - 1.0f), (int32_t)(beat_len * 0.25f), 0.6f,
                        0.0f);
        }
    }
    gen_left += beat_len * 0.5f;
    en_fig_pos = (uint8_t)mot_i;
    if (++mot_i < mot_len)
        return;
    mot_i = 0;                                   /* a round is over */
    fnt_k++;
    if (frand() < 0.03f + 0.12f * fm_maxf(st[S_MARGIN], 0.0f) + 0.8f * sparse)   /* it holds its breath */
        gen_left += beat_len * (float)(1 + irand(3));
    beat_len = WORLDS[world].beat * tempo * EN_SR * (1.0f + 0.1f * st[S_MARGIN]);
    if (--mot_reps > 0 || en_held)
        return;
    phrase_end = 15;
    mot_reps = 2 + (int)(repeat * 6.0f) + irand(3);
    if (gift_pc >= 0 || frand() < 0.9f * change + 0.3f * fm_maxf(st[S_FOLD], 0.0f)) {
        fountain_vary();
        if (++fnt_changes % 6 == 0 || root_due <= 0.0f) {   /* now and then, a new colour; the root when due */
            scale_pick();
            root_wander();
        }
        fig_motif();
    }
}

/* ------------------------------------------------------------- motifs --- */
/* ALG_MOTIF (SHALLOWS OF MEMORY): a motif written in and washed away. Its notes come one or two a pass (the passes keep
 * the motif's time, the notes not yet written silent), until it is whole; it is heard whole a few times; then it fades
 * from memory, a note or two a pass, until nothing is left, and after a silence another is written. Repeat: passes
 * before each note comes or goes, and how long it stays whole; Change: a note moved while it is whole; Length: its
 * notes (3..7); Memory and the fold: an older motif written again. Light lifts it, bleed lets it ring, the margin
 * washes it away faster (and lengthens the silences), the fold writes it out of order. An offering is written in next
 * (whole or fading, it puts a note back). The low voice under a pass now and then, the answer while it is whole. */
enum { SB_GROW, SB_WHOLE, SB_EBB, SB_GONE };
static uint8_t sb_mask, sb_order[MOT_MAX], sb_phase, sb_hold;
volatile uint8_t en_sb_mask, en_sb_phase;
volatile uint32_t en_sb_gone;

static int sb_count(void)
{
    int i, c = 0;
    for (i = 0; i < mot_len; i++)
        c += sb_mask >> i & 1u;
    return c;
}

static void motif_ui(void)
{
    en_sb_mask = sb_mask;
    en_sb_phase = sb_phase;
}

static void motif_write(void)                  /* a note written in: the offering's, or the next in its order */
{
    int i, p = -1, n = SCALE[scale_i][0];
    for (i = 0; i < mot_len && p < 0; i++)
        if (!(sb_mask >> sb_order[i] & 1u))
            p = sb_order[i];
    if (gift_pc >= 0) {
        if (p < 0)                               /* whole: it takes a place */
            p = irand(mot_len);
        mot_deg[p] = (int8_t)(pc_degree(gift_pc) + n * (1 + irand(2)));
        gift_pc = -1;
        fig_motif();
    }
    if (p >= 0)
        sb_mask |= (uint8_t)(1u << p);
    motif_ui();
}

static void motif_erase(void)                  /* a note fades, or two (more often in the margin) */
{
    int k = 1 + (frand() < 0.3f + 0.6f * fm_maxf(st[S_MARGIN], 0.0f)), t;
    while (k-- > 0 && sb_mask)
        for (t = 0; t < 16; t++) {
            int p = irand(mot_len);
            if (sb_mask >> p & 1u) {
                sb_mask &= (uint8_t)~(1u << p);
                break;
            }
        }
    motif_ui();
}

static void motif_new(void)
{
    static const int8_t DUR[5] = {1, 1, 2, 2, 3};
    int i, n, d, lo, hi, leap = st[S_FOLD] > 0.3f ? 3 : 2;
    scale_pick();
    root_wander();
    n = SCALE[scale_i][0];
    lo = n / 3;
    hi = 2 * n + 1;
    if (mot_len)
        motif_keep();
    if (mem_n >= 2 && frand() < 0.24f * memory + 0.5f * fm_maxf(st[S_FOLD], 0.0f)) {   /* an older figure, again */
        int m = (mem_w - 2 - irand(mem_n - 1) + 2 * MEM) % MEM;
        mot_len = mem[m].len < 3 ? 3 : mem[m].len;
        for (i = 0; i < mot_len; i++) {
            mot_deg[i] = mem[m].deg[i];
            mot_dur[i] = mem[m].dur[i] < 1 ? 1 : mem[m].dur[i];
        }
        en_recalls++;
    } else {
        mot_len = 2 + (int)(length * 4.0f) + irand(2) - margin_cut();   /* Length 50: 4..5 */
        mot_len = mot_len < 3 ? 3 : mot_len > MOT_MAX ? MOT_MAX : mot_len;
        d = (int)((float)n * (0.7f + 0.35f * st[S_LIGHT])) + irand(n / 2 + 1);
        for (i = 0; i < mot_len; i++) {          /* mostly steps, now and then a leap */
            int k = irand(5);
            d = d < lo ? lo : d > hi ? hi : d;
            mot_deg[i] = (int8_t)d;
            if (st[S_BLEED] > 0.2f && frand() < st[S_BLEED])
                k = k < 4 ? k + 1 : 4;
            mot_dur[i] = DUR[k];
            d += (irand(2) ? 1 : -1) * (frand() < 0.2f ? leap : 1);
        }
    }
    for (i = 0; i < mot_len; i++)                /* the order it is written in: from the start, a little loosely; */
        sb_order[i] = (uint8_t)i;                /* in a fold, anyhow */
    for (i = 0; i < mot_len; i++) {
        int j = st[S_FOLD] > 0.2f && frand() < 0.3f + st[S_FOLD] ? irand(mot_len) : i + (i + 1 < mot_len && frand() < 0.3f);
        uint8_t t = sb_order[i];
        sb_order[i] = sb_order[j];
        sb_order[j] = t;
    }
    sb_mask = 0;
    sb_phase = SB_GROW;
    sb_hold = 1;
    mot_i = 0;
    fig_motif();
    motif_write();                             /* the first notes, at once: two */
    motif_write();
}

static void motif_event(void)
{
    if (!sb_mask && sb_phase == SB_GROW)
        motif_write();
    if (mot_i < mot_len) {
        if (sb_mask >> mot_i & 1u) {
            int note = deg_note(mot_deg[mot_i]), c = sb_count();
            float vel = (0.3f + 0.25f * (float)c / (float)mot_len) * (0.85f + 0.3f * frand());
            vel *= phrase_shape(mot_i, mot_len);
            while (note > 89)
                note -= 12;
            if (mot_i == 0 && frand() < (sb_phase == SB_WHOLE ? 0.6f : 0.2f) - 0.15f * st[S_LIGHT])
                play_shaped(R_LOW, root - 24 + (irand(3) ? 0 : 7), 0.42f, 0.0f, 0, 1.3f, 0.0f);
            play_shaped(R_LEAD, note, vel, -0.6f + 1.2f * (float)mot_i / (float)(mot_len - 1), irand(1200),
                        1.0f + 0.7f * fm_maxf(st[S_BLEED], 0.0f), 0.0f);
            if (sb_phase == SB_WHOLE && frand() < 0.06f + 0.2f * density + 0.1f * fm_maxf(st[S_BLEED], 0.0f)) {
                int ans = answer_note(mot_deg[mot_i], note);
                play_shaped(R_ANSWER, ans, vel * 0.45f, 0.6f * (frand() * 2.0f - 1.0f),
                            (int32_t)(beat_len * (1.0f + frand())), 1.1f, 0.0f);
            }
        }
        gen_left += beat_len * (float)mot_dur[mot_i];
        en_fig_pos = (uint8_t)mot_i;
        mot_i++;
        return;
    }
    phrase_end = 15;                             /* a pass is over: a breath, then the next */
    {
        float lean = fm_maxf(0.5f + 0.9f * st[S_MARGIN], 0.0f);
        gen_left += beat_len * (1.5f + (1.0f - density) * 4.0f * (0.5f + lean) + 1.5f * frand());
        beat_len = WORLDS[world].beat * tempo * EN_SR * (1.0f + 0.12f * st[S_MARGIN]);
    }
    mot_i = 0;
    if (gift_pc >= 0 && sb_phase != SB_GROW)     /* an offering: a note put back */
        motif_write();
    if (en_held || --sb_hold > 0)
        return;
    sb_hold = (uint8_t)(1 + (frand() < 0.5f * repeat));
    switch (sb_phase) {
    case SB_GROW:
        motif_write();
        if (frand() < 0.35f + 0.3f * fm_maxf(st[S_BLEED], 0.0f))   /* or two */
            motif_write();
        if (sb_count() >= mot_len) {
            sb_phase = SB_WHOLE;
            sb_hold = (uint8_t)(1 + (int)(repeat * 3.0f) + irand(2));
        }
        break;
    case SB_WHOLE:
        if (frand() < 0.6f * change + 0.3f * fm_maxf(st[S_FOLD], 0.0f)) {   /* a note moved, once, before the water */
            int i = irand(mot_len), d = mot_deg[i] + (irand(2) ? 1 : -1);
            mot_deg[i] = (int8_t)(d < 0 ? 0 : d);
            fig_motif();
        }
        sb_phase = SB_EBB;
        motif_erase();
        break;
    case SB_EBB:
        motif_erase();
        if (!sb_mask) {                          /* gone: a silence, then another is written */
            float lean = fm_maxf(0.5f + 0.9f * st[S_MARGIN], 0.0f);
            sb_phase = SB_GONE;
            en_sb_gone++;
            gen_left += beat_len * (3.0f + (1.0f - density) * 8.0f * (0.5f + lean) + 3.0f * frand());
            motif_new();
        }
        break;
    default:
        motif_new();
        break;
    }
    motif_ui();
}

/* ------------------------------------------------------------ the wind --- */
/* ALG_WIND: a few chimes in a hall (WND_N of them, close together, high), struck in gusts: a gust strikes some of them
 * quickly, neighbours knocking neighbours, rising and dying away; between gusts, a stillness of some seconds. No beat:
 * the gaps are the wind's. A spell of gusts (Repeat), then a longer calm; a chime is changed for another between spells
 * (Change); Length: the strikes in a gust; Memory and the fold: an older set of chimes hangs again. Light lifts them,
 * bleed lets them ring, the margin stills the hall longer, the fold makes the gusts wilder. An offering hangs a chime
 * (and the splash brings a gust). The chimes are the motif's arrays (mot_*: their degrees), for the screen and ARP. */
#define WND_N 5
static int wnd_left, wnd_at, wnd_spell, wnd_n;
static float wnd_force;

static void wind_chimes(void)                    /* a new set: close together, from the middle up */
{
    int i, n = SCALE[scale_i][0], d = n + (int)((float)n * 0.4f * st[S_LIGHT]) + irand(n / 2 + 1);
    if (mot_len)
        motif_keep();
    if (mem_n >= 2 && frand() < 0.2f * memory + 0.4f * fm_maxf(st[S_FOLD], 0.0f)) {
        int m = (mem_w - 2 - irand(mem_n - 1) + 2 * MEM) % MEM;
        if (mem[m].len >= 3) {
            mot_len = mem[m].len > WND_N ? WND_N : mem[m].len;
            for (i = 0; i < mot_len; i++) {
                mot_deg[i] = mem[m].deg[i];
                mot_dur[i] = 1;
            }
            en_recalls++;
            fig_motif();
            return;
        }
    }
    mot_len = WND_N;
    for (i = 0; i < WND_N; i++) {                /* ascending, a step or two apart */
        mot_deg[i] = (int8_t)d;
        mot_dur[i] = 1;
        d += 1 + (frand() < 0.35f);
    }
    fig_motif();
}

static void wind_gust(void)
{
    wnd_n = 2 + (int)(length * 6.0f * (0.5f + frand())) + (st[S_FOLD] > 0.3f ? irand(3) : 0);
    wnd_n = wnd_n > 10 ? 10 : wnd_n;
    wnd_left = wnd_n;
    wnd_at = irand(mot_len);
    wnd_force = 0.6f + 0.4f * frand() + 0.3f * fm_maxf(st[S_FOLD], 0.0f);
}

static void wind_event(void)
{
    if (mot_len < 3)
        wind_chimes();
    if (wnd_left > 0) {                          /* a strike: this chime, then a neighbour (now and then further) */
        int i = wnd_n - wnd_left, note = deg_note(mot_deg[wnd_at]);
        float arc = fm_sinf(FM_PI * ((float)i + 0.5f) / (float)wnd_n);   /* rising and dying away */
        float vel = (0.26f + 0.42f * arc) * wnd_force * (0.8f + 0.4f * frand());
        while (note > 93)
            note -= 12;
        if (i == 0 && wnd_force > 0.9f && frand() < 0.35f - 0.2f * st[S_LIGHT])   /* a deep one, under a strong gust */
            play_shaped(R_LOW, root - 12 + (irand(2) ? 0 : 7), 0.32f, 0.0f, 0, 1.6f, 0.0f);
        play_shaped(frand() < 0.25f ? R_ANSWER : R_LEAD, note, vel, -0.7f + 1.4f * (float)wnd_at / (float)(mot_len - 1),
                    irand(800), 0.9f + 0.8f * fm_maxf(st[S_BLEED], 0.0f), 0.0f);
        en_fig_pos = (uint8_t)wnd_at;
        mot_i = wnd_at + 1;
        wnd_at += frand() < 0.75f ? (irand(2) ? 1 : -1) : irand(mot_len);
        wnd_at = wnd_at < 0 ? 1 : wnd_at >= mot_len ? mot_len - 2 : wnd_at;
        wnd_left--;
        gen_left += EN_SR * (0.07f + 0.5f * (1.0f - arc) * (0.3f + frand()) * (0.8f + 0.4f / wnd_force));
        return;
    }
    phrase_end = 15;                             /* the gust has passed: the stillness */
    {
        float lean = fm_maxf(0.5f + 0.9f * st[S_MARGIN], 0.0f);
        gen_left += beat_len * (2.0f + (1.0f - density) * 6.0f * (0.5f + lean) + 4.0f * frand());
        beat_len = WORLDS[world].beat * tempo * EN_SR * (1.0f + 0.15f * st[S_MARGIN]);
    }
    if (gift_pc >= 0) {                          /* an offering: a chime hung where it fits */
        int n = SCALE[scale_i][0], d = pc_degree(gift_pc), lo = mot_deg[0], k = irand(mot_len);
        while (d < lo - 1)
            d += n;
        mot_deg[k] = (int8_t)d;
        gift_pc = -1;
        fig_motif();
    }
    if (--wnd_spell <= 0 && !en_held) {          /* the spell is over: a longer calm; a chime changed, or a new set */
        wnd_spell = 2 + (int)(repeat * 5.0f) + irand(3);
        gen_left += beat_len * (4.0f + 6.0f * fm_maxf(st[S_MARGIN], 0.0f) + 4.0f * frand());
        if (frand() < 0.25f + 0.3f * fm_maxf(st[S_FOLD], 0.0f) || root_due <= 0.0f) {
            scale_pick();
            root_wander();
            wind_chimes();
        } else if (frand() < 0.8f * change) {
            int n = SCALE[scale_i][0], k = irand(mot_len), d = mot_deg[k] + (irand(2) ? 1 : -1) * (1 + irand(2));
            mot_deg[k] = (int8_t)(d < n / 2 ? n / 2 : d);
            fig_motif();
        }
    }
    wind_gust();
}

/* ------------------------------------------------------------ two lines --- */
/* ALG_TWO: two voices, slowly. One walks by steps away from a centre and back (a phrase a step longer each time:
 * one note, two, three ..), the other always sounds with it the nearest tone of the root's chord, under it (or, after
 * a change, over it; in a fold it alternates; a semitone is too near: then the next). Each note long, a rest between phrases, a long one after the longest;
 * then the walk turns the other way, or the centre moves (Change), or an older centre comes back (Memory). Repeat: the
 * walks before the centre may move; Length: the longest phrase (2..6). Light lifts the centre, bleed lets the notes
 * ring, the margin lengthens the rests. An offering becomes the next centre. The phrase is the motif's arrays (mot_*). */
static int two_c, two_dir = -1, two_k, two_kmax, two_walks, two_over;
volatile uint8_t en_two_over;

static int two_chord_tone(int note, int over)    /* the root's chord tone nearest the note, under (or over): never
                                                  * the note itself, nor a semitone from it (the modes have semitones:
                                                  * a step and its shadow would grind) */
{
    int third = scale_has(3) ? 3 : 4, i, best = note + (over ? 12 : -12);
    for (i = -24; i <= 24; i++) {
        int t = note + i, rel = ((t - root) % 12 + 12) % 12;
        if ((rel == 0 || rel == third || rel == 7) && (over ? t > note + 1 : t < note - 1) &&
            (over ? t < best : t > best))
            best = t;
    }
    return best;
}

static void two_phrase(void)                     /* the next phrase: k+1 notes by step from the centre */
{
    int i;
    if (mot_len)
        motif_keep();
    mot_len = two_k + 1;
    for (i = 0; i < mot_len; i++) {
        mot_deg[i] = (int8_t)(two_c + two_dir * i);
        mot_dur[i] = (int8_t)(2 + (i == mot_len - 1) + (st[S_BLEED] > 0.3f && frand() < st[S_BLEED]));
    }
    mot_i = 0;
    fig_motif();
}

static void two_begin(void)
{
    int n = SCALE[scale_i][0];
    two_c = n + (int)((float)n * 0.4f * st[S_LIGHT]) + irand(3) - 1;
    two_k = 0;
    two_kmax = 2 + (int)(length * 4.0f);
    two_walks = 1 + (int)(repeat * 3.0f);
    two_phrase();
}

static void two_event(void)
{
    if (mot_len < 1)
        two_begin();
    if (mot_i < mot_len) {
        int note = deg_note(mot_deg[mot_i]), over = two_over ^ (st[S_FOLD] > 0.4f ? (mot_i & 1) : 0), t;
        float walk = PHRASE_CREST[world] < 0.0f ? 1.0f : 0.85f + 0.3f * (float)two_k / (float)(two_kmax > 0 ? two_kmax : 1);
        float vel = (0.3f + 0.12f * frand()) * phrase_shape(mot_i, mot_len) * walk;
        while (note > 86)
            note -= 12;
        while (note < 55)
            note += 12;
        t = two_chord_tone(note, over);
        en_two_over = (uint8_t)over;
        if (mot_i == 0 && two_k == 0)            /* the root, low and long, under each walk */
            play_shaped(R_LOW, low_note(mot_deg[0]), 0.38f, 0.0f, 0, 2.2f, 0.0f);
        play_shaped(R_LEAD, note, vel, -0.25f, irand(600), 1.3f + 0.6f * fm_maxf(st[S_BLEED], 0.0f), 0.0f);
        play_shaped(R_ANSWER, t, vel * 0.8f, 0.25f, irand(600), 1.3f + 0.6f * fm_maxf(st[S_BLEED], 0.0f), 0.0f);
        gen_left += beat_len * (float)mot_dur[mot_i];
        en_fig_pos = (uint8_t)mot_i;
        mot_i++;
        return;
    }
    phrase_end = 15;                             /* a phrase over: a rest; the next a step longer */
    {
        float lean = fm_maxf(0.5f + 0.9f * st[S_MARGIN], 0.0f);
        gen_left += beat_len * (1.5f + (1.0f - density) * 3.0f * (0.5f + lean) + frand());
        beat_len = WORLDS[world].beat * tempo * EN_SR * (1.0f + 0.15f * st[S_MARGIN]);
    }
    if (++two_k <= two_kmax) {
        two_phrase();
        return;
    }
    gen_left += beat_len * (3.0f + 4.0f * fm_maxf(st[S_MARGIN], 0.0f) + 2.0f * frand());   /* the longest: a long rest */
    two_k = 0;
    two_dir = -two_dir;                          /* the walk turns the other way */
    if (gift_pc >= 0) {                          /* an offering: the next centre */
        int n = SCALE[scale_i][0];
        two_c = pc_degree(gift_pc) + n;
        gift_pc = -1;
    } else if (!en_held && --two_walks <= 0) {
        int n = SCALE[scale_i][0];
        two_walks = 1 + (int)(repeat * 3.0f);
        if (mem_n >= 2 && frand() < 0.2f * memory + 0.3f * fm_maxf(st[S_FOLD], 0.0f)) {   /* an older centre */
            int m = (mem_w - 2 - irand(mem_n - 1) + 2 * MEM) % MEM;
            two_c = mem[m].deg[0];
            en_recalls++;
        } else if (frand() < 0.4f + 0.6f * change) {
            two_c += irand(2) ? 1 + irand(2) : -(1 + irand(2));
            if (frand() < 0.5f * change)
                two_over ^= 1;
        }
        scale_pick();
        root_wander();
        two_kmax = 2 + (int)(length * 4.0f);
        two_c = two_c < n / 2 ? n / 2 : two_c > 2 * n ? 2 * n : two_c;
    }
    two_phrase();
}

/* ------------------------------------------------------- the dispatcher --- */
static void gen_event(void)
{
    switch (WORLDS[world].alg) {
    case ALG_DRONE: drone_event(); break;
    case ALG_LOOPS: loops_event(); break;
    case ALG_LETTER: letter_event(); break;
    case ALG_FOUNTAIN: fountain_event(); break;
    case ALG_WIND: wind_event(); break;
    case ALG_TWO: two_event(); break;
    default: motif_event(); break;
    }
    if (gen_left < 1.0f)                         /* every way on: the next event never before the next sample */
        gen_left = 1.0f;
}

static void pulse_begin(void);
volatile uint8_t en_here;                        /* (UI) the world the music is in */
static void world_begin(void)                    /* a new world, at once: its root, its beat, its algorithm */
{
    const world_t *w = &WORLDS[world];
    en_here = world;
    root = w->roots[0];
    root_due = ROOT_STAY[world] * (0.5f + 0.5f * frand());
    beat_len = w->beat * tempo * EN_SR;
    en_alg = w->alg;
    scale_pick();
    switch (w->alg) {
    case ALG_DRONE:
        drone_deg = 0;
        drone_k = 0;
        break;
    case ALG_LOOPS: loops_begin(); break;
    case ALG_LETTER:
        mot_len = 0;
        letter_words();
        letter_line();
        break;
    case ALG_FOUNTAIN:
        mot_len = 0;
        fnt_k = 0;
        fountain_new();
        break;
    case ALG_WIND:
        mot_len = 0;
        wind_chimes();
        wnd_spell = 2 + (int)(repeat * 5.0f);
        wind_gust();
        break;
    case ALG_TWO:
        mot_len = 0;
        two_dir = -1;
        two_over = 0;
        two_begin();
        break;
    default:
        mot_len = 0;
        motif_new();
        break;
    }
    en_arp_len = 0;                              /* the chords: the new world's walk */
    pulse_begin();
    gen_left = 0.3f * EN_SR;
}

/* --------------------------------------------------------- the edges --- */
/* Nothing begins or ends at once (but a rest: PLAY stops the music there, the echoes and the plate ringing on).
 *   a crossing  another world chosen while it plays: the music finishes its phrase in the world it is in (at most
 *               CROSS_S; the loops have no phrases: CROSS_LOOPS_S), the chords and the pulse fading meanwhile (a bar),
 *               then a breath (half a beat to one), then the new world, opening
 *   opening     as it starts to play, and after a crossing: sparse at first (Density times OPEN_FROM), full in
 *               OPEN_S (a crossing's: OPEN_CROSS_S); the chords and the pulse come in some bars later, over some more
 *   dusk        (sleep's last minute, the app's): sparser, quieter, a little slower */
#define CROSS_S 8.0f
#define CROSS_LOOPS_S 4.0f
#define OPEN_FROM 0.25f
#define OPEN_S 25.0f
#define OPEN_CROSS_S 14.0f
static uint8_t world_to;                         /* where a crossing goes (world: none) */
static float cross_left;                         /* samples left before it goes anyway */
static float open_k = 1.0f, open_rate;           /* opening: 0..1, per sample */
static float acc = 1.0f, acc_to = 1.0f, acc_rate, acc_wait;   /* the chords' and the pulse's share, 0..1 */
static float dusk, dusk_to;                      /* 0..1 */
static float tempo_set = 1.0f;
/* the hush: in a long rest of the music (a phrase over, more than three beats to the next), the chords and the pulse
 * keep its silence, as far as the world keeps silences (the letter wholly), fading over two beats, back as the music
 * comes back (one beat) */
static const float HUSH[] = {0.5f, 0.6f, 1.0f, 0.5f, 0.5f, 0.8f, 0.6f};
PER_WORLD(HUSH);
static uint8_t in_rest;
static float hush = 1.0f;
volatile uint8_t en_crossing;                    /* (UI) a crossing under way */

static void opening(float secs, float acc_wait_beats, float acc_beats)
{
    open_k = 0.0f;
    open_rate = 1.0f / (secs * EN_SR);
    acc = 0.0f;
    acc_to = 1.0f;
    acc_wait = acc_wait_beats * beat_len;
    acc_rate = 1.0f / (acc_beats * beat_len);
}

static void cross_to(int w, int now)             /* (C_WORLD; now: no crossing, as at boot) */
{
    if (w == world) {                            /* back to where it is: the crossing called off */
        world_to = world;
        en_crossing = 0;
        acc_to = 1.0f;
        return;
    }
    world_to = (uint8_t)w;
    if (!en_playing || now) {                    /* resting (or at boot): nothing to finish */
        world = world_to;
        world_begin();
        en_crossing = 0;
        if (now)
            room_step(0, 1);                     /* (at boot: in its room already) */
        return;
    }
    if (en_crossing)
        return;                                  /* (already going: only further) */
    en_crossing = 1;
    phrase_end &= (uint8_t)~4u;
    cross_left = (WORLDS[world].alg == ALG_LOOPS ? CROSS_LOOPS_S : CROSS_S) * EN_SR;
    acc_to = 0.0f;                               /* the chords and the pulse fade over a bar */
    acc_wait = 0.0f;
    acc_rate = 1.0f / (4.0f * beat_len);
}

static void arrive(void)                         /* the crossing ends: a breath, then the new world, opening */
{
    world = world_to;
    en_crossing = 0;
    world_begin();
    gen_left = beat_len * (0.5f + 0.5f * frand());
    opening(OPEN_CROSS_S, 0.0f, 6.0f);
    open_k = 0.3f;
}

static void edges_step(uint32_t n)               /* once a chunk */
{
    float d;
    open_k = fm_minf(open_k + open_rate * (float)n, 1.0f);
    if (acc_wait > 0.0f)
        acc_wait -= (float)n;
    else if (acc < acc_to)
        acc = fm_minf(acc + acc_rate * (float)n, acc_to);
    else if (acc > acc_to)
        acc = fm_maxf(acc - acc_rate * (float)n, acc_to);
    dusk += (dusk_to - dusk) * fm_minf((float)n * (1.0f / (2.0f * EN_SR)), 1.0f);
    if (in_rest)
        hush = fm_maxf(hush - (float)n / (2.0f * beat_len), 1.0f - HUSH[world]);
    else
        hush = fm_minf(hush + (float)n / beat_len, 1.0f);
    d = dusk;
    density = dens_set * (OPEN_FROM + (1.0f - OPEN_FROM) * open_k) * (1.0f - 0.6f * d);
    tempo = tempo_set * (1.0f + 0.12f * d);
}

/* ---------------------------------------------------------------- ARP --- */
/* Broken chords under the music (ARP's first page, CHORDS): soft, in the low voice's colour (the kit's third), over the chord the music stands
 * on (the motif's note, the drone's chord, the first loop's note), from an octave under. Each world walks its tones its
 * own way (SHALLOWS up and down; HORIZON falling, slow; LETTER scattered, far apart; FOUNTAIN rising and falling back
 * part way; MOSS a pendulum about the middle). The knobs only lean it; the music sets the rest:
 *   Level   all of it (0: none; 50 as made)
 *   Stir    the notes' grain (quarters .. sixteenths, as the world leans it); still rings long, astir is short
 *   Spread  how wide (about 1 .. 3 octaves): light reaches higher, a fold draws it in, the margin thins it
 *   Wander  how far the walk and its grain move with the music: at a phrase's end (more in a fold, less held, more
 *           with SEQ's Change) it may start elsewhere, turn over, skip, turn back elsewhere, take a finer or a
 *           coarser grain for a while, or rest. 0: the world's walk, at Stir's and Spread's own
 * Not every note sounds: fewer when sparse (Density), fewer in the margin. */
static const float ARP_STEP[4] = {1.0f, 0.5f, 1.0f / 3.0f, 0.25f};
static const float ARP_LEAN[] = {0.0f, -1.0f, -0.7f, 0.4f, 0.0f, -0.5f, -0.8f};   /* each world's grain, coarser or finer */
PER_WORLD(ARP_LEAN);
enum { WALK_UPDOWN, WALK_FALL, WALK_SCATTER, WALK_FOUNTAIN, WALK_PENDULUM };
#define ARP_SEQ 48
static float arp_left, arp_level, arp_busy = 0.4f, arp_spread = 0.25f, arp_wander = 0.3f, arp_gate = 0.5f;
static int arp_i, arp_div = 1, arp_dev, arp_rest;
static uint8_t arp_rot, arp_flip, arp_skip, arp_turn = 2;   /* Wander: the start, upside down, every other, where it
                                                         * turns back (in quarters of the way) */
static uint8_t arp_seq[ARP_SEQ];
volatile uint8_t en_arp_beat, en_arp_pos, en_arp_len, en_arp_top, en_arp_div;
volatile uint8_t en_arp_seq[ARP_SEQ];

static int arp_walk(uint8_t *q, int m)           /* the world's walk over tones 0..m, as Wander has turned it */
{
    int len = 0, k, t, c, a;
    switch (world) {
    case 1:                                      /* falling */
        for (k = m; k >= 0; k--)
            q[len++] = (uint8_t)k;
        break;
    case 2:                                      /* scattered: a stride across the tones */
        t = m / 2 + 1;
        while (t > 1 && (m + 1) % t == 0)
            t++;
        for (k = 0; k <= m; k++)
            q[len++] = (uint8_t)(k * t % (m + 1));
        break;
    case 3:                                      /* the fountain: up, back part way, up again, down */
        t = m * arp_turn / 4;
        for (k = 0; k <= m; k++)
            q[len++] = (uint8_t)k;
        for (k = m - 1; k > t; k--)
            q[len++] = (uint8_t)k;
        for (k = t; k < m; k++)
            q[len++] = (uint8_t)k;
        for (k = m - 1; k > 0; k--)
            q[len++] = (uint8_t)k;
        break;
    case 5:                                      /* the wind: gusts, three tones a sway, up and back down */
        for (k = 0; k + 2 <= m; k += 2) {
            q[len++] = (uint8_t)k;
            q[len++] = (uint8_t)(k + 2);
            q[len++] = (uint8_t)(k + 1);
        }
        for (k = m; k > 0; k -= 2)
            q[len++] = (uint8_t)k;
        break;
    case 6:                                      /* two lines: a step, and the tone two over it */
        for (k = 0; k + 2 <= m; k++) {
            q[len++] = (uint8_t)k;
            q[len++] = (uint8_t)(k + 2);
        }
        break;
    case 4:                                      /* a pendulum about the middle (or where it turns) */
        c = (m * arp_turn + 2) / 4;
        a = c < m - c ? c : m - c;
        a = a < 1 ? 1 : a;
        for (k = 0; k < a; k++)
            q[len++] = (uint8_t)(c + k);
        for (k = a; k > -a; k--)
            q[len++] = (uint8_t)(c + k);
        for (k = -a; k < 0; k++)
            q[len++] = (uint8_t)(c + k);
        break;
    default:                                     /* up and down */
        for (k = 0; k <= m; k++)
            q[len++] = (uint8_t)k;
        for (k = m - 1; k > 0; k--)
            q[len++] = (uint8_t)k;
        break;
    }
    if (arp_skip && len > 4) {                   /* every other */
        for (k = 0; 2 * k < len; k++)
            q[k] = q[2 * k];
        len = k;
    }
    if (arp_flip)
        for (k = 0; k < len; k++)
            q[k] = (uint8_t)(m - q[k]);
    return len;
}

static int voice_free(void)                      /* two voices free, or near silent: the chords never cut what
                                                  * sounds, and leave the music one */
{
    int i, k = 0;
    for (i = 0; i < NFM; i++)
        if (!fmv[i].on || fmv[i].amp < 0.02f)
            k++;
    return k >= 2;
}

static void arp_phrase(void);
static void arp_pass(void)                       /* a pass begins: its width, its walk (the loops have no phrases:
                                                  * there each pass is one) */
{
    float lean = arp_wander * (0.8f * st[S_LIGHT] - 0.6f * fm_maxf(st[S_FOLD], 0.0f) - 0.5f * fm_maxf(st[S_MARGIN], 0.0f));
    float oct = fm_clampf(1.0f + 2.0f * arp_spread + lean, 0.6f, 3.0f);
    int n = SCALE[scale_i][0], m = (int)((float)n * oct * 0.5f + 0.5f), len, k;
    uint8_t q[ARP_SEQ * 2];
    if (WORLDS[world].alg == ALG_LOOPS && en_arp_len)
        arp_phrase();
    m = m < 2 ? 2 : m > 20 ? 20 : m;
    while ((len = arp_walk(q, m)) > ARP_SEQ)     /* (narrower, to fit) */
        m--;
    for (k = 0; k < len; k++)                    /* turned to its start */
        arp_seq[k] = en_arp_seq[k] = q[(k + arp_rot) % len];
    en_arp_len = (uint8_t)len;
    en_arp_top = (uint8_t)m;
    arp_i = 0;
}

static void arp_phrase(void)                     /* a phrase ended: the walk and its grain may move (Wander) */
{
    float fold = fm_maxf(st[S_FOLD], 0.0f), margin = fm_maxf(st[S_MARGIN], 0.0f);
    if (arp_wander < 0.01f) {                    /* still: the world's own */
        arp_rot = arp_flip = arp_skip = 0;
        arp_turn = 2;
        arp_dev = 0;
        return;
    }
    if (en_held)
        return;
    if (frand() < 0.4f)                          /* a borrowed grain wears off */
        arp_dev = 0;
    if (frand() < arp_wander * (0.35f + 0.5f * fold) * (0.5f + change)) {
        int t = (int)(frand() * 8.0f);
        if (t < 3)
            arp_rot = (uint8_t)(arp_rot + 1 + (int)(frand() * 3.0f));
        else if (t < 5)
            arp_flip ^= 1u;
        else if (t < 7)
            arp_skip ^= 1u;
        else
            arp_turn = (uint8_t)(1 + (int)(frand() * 2.999f));
    }
    if (frand() < arp_wander * (0.3f + 0.4f * fold) * (0.5f + change))   /* finer in a fold, coarser in the margin */
        arp_dev = margin > 0.2f ? -1 : fold > 0.2f ? 1 : frand() < 0.5f ? -1 : 1;
    if (frand() < 0.5f * arp_wander * (0.5f + margin))
        arp_rest = 2 + (int)(frand() * 4.0f);    /* a breath: some steps' silence */
}

static void arp_event(void)
{
    int n = SCALE[scale_i][0], cd, note, j, d;
    float skip = fm_clampf(0.1f + 0.5f * (1.0f - density) + 0.3f * fm_maxf(st[S_MARGIN], 0.0f), 0.0f, 0.85f);
    float step, c;
    if (phrase_end & 2u) {
        phrase_end &= (uint8_t)~2u;
        arp_phrase();
    }
    c = 3.0f * arp_busy + ARP_LEAN[world];       /* the grain: Stir, as the world leans it */
    d = (int)(c + 0.5f) + arp_dev;
    arp_div = d < 0 ? 0 : d > 3 ? 3 : d;
    en_arp_div = (uint8_t)arp_div;
    step = beat_len * ARP_STEP[arp_div];
    arp_left += step;
    if (arp_left < 1.0f)
        arp_left = step;
    /* each note rings as the grain is coarse; bleed lengthens it */
    arp_gate = (0.18f + 1.4f * ARP_STEP[arp_div] * (1.2f - arp_busy)) * (1.0f + 0.5f * fm_maxf(st[S_BLEED], 0.0f));
    if (WORLDS[world].alg == ALG_DRONE)
        cd = drone_chord;
    else if (WORLDS[world].alg == ALG_LOOPS)
        cd = loop[0].deg[0];
    else
        cd = mot_len ? mot_deg[(mot_i + mot_len - 1) % mot_len] : n;
    if (++arp_i >= en_arp_len || !en_arp_len)
        arp_pass();
    j = arp_seq[arp_i];
    en_arp_pos = (uint8_t)arp_i;
    if (arp_rest) {
        arp_rest--;
        return;
    }
    if (frand() < skip || !voice_free())
        return;
    note = deg_note(cd - n + 2 * j);
    while (note > 88)
        note -= 12;
    play_shaped(R_LOW, note, (0.16f + 0.08f * frand()) * arp_level * acc * hush, arp_i & 1 ? 0.35f : -0.35f, 0, arp_gate, 0.0f);
    en_arp_beat++;
}

#define ARP_CHORDS (arp_level > 0.0f)          /* they sound, as far as their levels let them */
#define ARP_PULSE (pu_level > 0.0f)
/* (BLOPY) pulse.c is not used: the music has no beat of its own here */

/* ---------------------------------------------------------------- REC --- */
/* A phrase played in (REC held: the keys sound, the generator waits): let go, it becomes the music's own. Its notes
 * are read into the scale (the nearest degree), its gaps into beats (1..4); the motif plays it, then changes it as it
 * would its own; the drone takes its first note into the chord, the loops its first notes. One note: an offering. */
#define REC_MAX MOT_MAX
static uint8_t rec_note[REC_MAX], rec_n;
static uint32_t rec_t[REC_MAX], clock_s;
volatile uint8_t en_recording;
volatile uint32_t en_taken;

static int note_degree(int note)                 /* a MIDI note to a degree of the scale (0 the root) */
{
    int n = SCALE[scale_i][0], rel = note - root, o = rel >= 0 ? rel / 12 : -((11 - rel) / 12);
    return pc_degree(note % 12) + n * o;
}

static void rec_take(void)
{
    int i, n = SCALE[scale_i][0];
    if (rec_n == 0)
        return;
    if (rec_n == 1) {                            /* one note: an offering of its pitch */
        gift_pc = (int8_t)(rec_note[0] % 12);
        return;
    }
    en_taken++;
    switch (WORLDS[world].alg) {
    case ALG_DRONE:
        drone_deg = note_degree(rec_note[0]) - n;
        drone_deg = drone_deg < 0 ? 0 : drone_deg > n ? n : drone_deg;
        break;
    case ALG_LOOPS:
        for (i = 0; i < 3 && i < rec_n; i++)
            loop[i].deg[0] = (int8_t)note_degree(rec_note[i]);
        break;
    default:
        if (mot_len)
            motif_keep();
        mot_len = rec_n;
        {   /* the phrase's shape kept, moved by whole octaves into the motifs' register (degrees 1 .. 2n) */
            int lo = 99, hi = -99, sh = 0;
            for (i = 0; i < rec_n; i++) {
                int d = note_degree(rec_note[i]);
                lo = d < lo ? d : lo;
                hi = d > hi ? d : hi;
            }
            while (lo + sh < 1)
                sh += n;
            while (hi + sh > 2 * n + 2 && lo + sh - n >= 1)
                sh -= n;
            for (i = 0; i < rec_n; i++)
                mot_deg[i] = (int8_t)(note_degree(rec_note[i]) + sh);
        }
        for (i = 0; i < rec_n; i++) {
            int b;
            b = i + 1 < rec_n ? (int)((float)(rec_t[i + 1] - rec_t[i]) / beat_len + 0.5f) : 2;
            mot_dur[i] = (int8_t)(b < 1 ? 1 : b > 4 ? 4 : b);
        }
        mot_reps = reps_new() + 1;
        mot_i = 0;
        fig_motif();
        if (WORLDS[world].alg == ALG_MOTIF) {    /* the motifs: written whole, at once */
            sb_mask = (uint8_t)((1u << mot_len) - 1u);
            sb_phase = SB_WHOLE;
            sb_hold = 2;
            motif_ui();
        }
        break;
    }
    gen_left = beat_len;                         /* a breath, then it plays */
}

/* ------------------------------------------------------------ parameters --- */
static void apply(int p, int v)
{
    if (p < 0 || p >= P_NPARAMS)
        return;
    v = v < PARAMS[p].lo ? PARAMS[p].lo : v > PARAMS[p].hi ? PARAMS[p].hi : v;
    par[p] = (int16_t)v;
    switch (p) {
    case P_DENSITY: dens_set = (float)v * 0.01f; break;
    case P_BRIGHT: bright = (float)v * 0.01f; break;
    case P_SPACE: rev_send = 0.15f + (float)(v * v) * 0.0001f; break;   /* the plate's send */
    case P_ECHO: echo_send = (float)(v * v) * 0.0001f; break;
    case P_TIME:                                 /* the tape's loop: 0.3 .. 5.3 s; the tape glides there */
        echo_secs = 0.3f + 0.05f * (float)v;
        echo_time(echo_secs);
        break;
    case P_FEEDBACK: echo_fb = 0.2f + 0.0072f * (float)v; break;      /* 0.2 .. 0.92 */
    case P_SIZE: pl_target = 0.5f + 0.0047f * (float)v; break;        /* the plate's decay */
    case P_WEAR:                                 /* the tape's age: wow, flutter, dark; and the whole sound blurred */
        echo_wear = (float)v * 0.01f;
        age_blur = 0.6f * echo_wear;
        break;
    case P_HAZE: age_haze = (float)v * 0.01f; break;                  /* the age, over the whole mix (age.c) */
    case P_HISS: age_hiss = (float)v * 0.01f; break;
    case P_DROPOUT: age_drop = (float)v * 0.01f; break;
    case P_AIR: breath_k = (float)v * 0.02f; break;                /* the kits' air (breath), times 0 .. 2 (50: as is) */
    case P_CH_LEVEL: arp_level = (float)v * 0.02f; break;           /* the chords: 0 none, 50 as made, 100 twice */
    case P_CH_BUSY: arp_busy = (float)v * 0.01f; break;               /* the chords' grain (and so their length) */
    case P_CH_SPREAD: arp_spread = (float)v * 0.01f; break;           /* their width: about 1 .. 3 octaves */
    case P_CH_WANDER: arp_wander = (float)v * 0.01f; break;
    case P_PU_LEVEL: pu_level = (float)v * 0.02f; break;            /* the pulse (pulse.c) */
    case P_PU_BUSY: pu_busy = (float)(v - 50) * 0.02f; break;
    case P_PU_WANDER: pu_wander = (float)v * 0.01f; break;
    case P_PU_WEIGHT: pu_weight = (float)v * 0.01f; break;
    case P_REPEAT: repeat = (float)v * 0.01f; break;
    case P_CHANGE: change = (float)v * 0.01f; break;
    case P_LENGTH: length = (float)v * 0.01f; break;
    case P_MEMORY: memory = (float)v * 0.01f; break;
    case P_DRIFT: drift = (float)v * 0.02f; break;                  /* the cycles' and offerings' sway: 0 .. 2 */
    case P_OFFER: offer_k = (float)v * 0.02f; break;
    case P_TEMPO: tempo_set = fm_exp2f((float)(50 - v) * (1.0f / 60.0f)); break;   /* the beat: x1.8 .. x0.56 */
    case P_TRANSPOSE: transpose = v; break;
    case P_BREATH: depth[0] = (float)v * 0.02f; break;
    case P_TIDE: depth[1] = (float)v * 0.02f; break;
    case P_TURN: depth[2] = (float)v * 0.02f; break;
    case P_PACE: pace = fm_exp2f((float)(50 - v) * (1.0f / 40.0f)); break;    /* the cycles' lengths: x2.4 .. x0.42 */
    case P_TUNE: fm_tune = (float)v * 0.01f; break;                 /* cents, as semitones */
    case P_LEVEL: level = fm_exp2f((float)(v - 70) * 0.05f); break; /* 0.3 dB a step, 70 as it was */
    }
}

static void drain(void)
{
    while (q_r != q_w) {
        uint32_t c = q[q_r % QN], a = c >> 16 & 0xFFu;
        int b = (int)(int16_t)(c & 0xFFFFu), i;
        BARRIER();
        q_r++;
        switch (c >> 24) {
        case C_SET: apply((int)a, b); break;
        case C_PLAY:
            if (a && !en_playing) {
                gen_left = 0.5f * EN_SR;
                opening(OPEN_S, 12.0f, 8.0f);   /* the chords and the pulse three bars on, over two */
            }
            en_playing = (uint8_t)(a != 0);
            if (!en_playing && en_crossing) {    /* a rest: the crossing ends where it is going */
                world = world_to;
                en_crossing = 0;
                world_begin();
                acc = acc_to = 1.0f;
            }
            break;
        case C_SEED:
            rng ^= (uint32_t)b * 2654435761u;
            if (!rng)
                rng = 1;
            break;
        case C_PANIC:
            for (i = 0; i < NFM; i++)
                fmv[i].on = 0;
            break;
        case C_WORLD:
            if (a < EN_NWORLD && (a != world_to || (b && en_crossing)))
                cross_to((int)a, b);
            break;
        case C_HOLD: en_held = (uint8_t)(a != 0); break;
        case C_DUSK: dusk_to = (float)(a > 100 ? 100 : a) * 0.01f; break;
        case C_OCT: music_oct = (int)a - 2; break;
        case C_REC:
            if (a && !en_recording) {
                en_recording = 1;
                rec_n = 0;
            } else if (!a && en_recording) {
                en_recording = 0;
                rec_take();
            }
            break;
        case C_REC_NOTE:
            if (en_recording && a < 128) {
                raw_note = 1;
                play(R_LEAD, (int)a, 0.6f, 0.0f, 0);
                raw_note = 0;
                if (rec_n < REC_MAX) {           /* kept in the music's own frame: what the music adds, taken off */
                    int m = (int)a - transpose - 12 * music_oct;
                    rec_note[rec_n] = (uint8_t)(m < 0 ? 0 : m > 127 ? 127 : m);
                    rec_t[rec_n++] = clock_s;
                }
            }
            break;
        case C_OFFER:
            if (a < 27)
                offer((int)a, b);
            break;
        case C_AUDITION:                         /* a note where the voice usually sounds */
            if (a < EN_NROLE)
                play((int)a, a == R_LOW ? root - 24 : a == R_ANSWER ? root + 19 : root + 7, 0.7f, 0.0f, 0);
            break;
        }
    }
}

void en_init(void)
{
    int i;
    sine_init();
    plate_init();
    echo_init();
    age_init();
    mods_init();
    q_r = q_w = 0;
    for (i = 0; i < NFM; i++)
        fmv[i].on = 0;
    for (i = 0; i < P_NPARAMS; i++)
        apply(i, PARAMS[i].def);
    for (i = 0; i < EN_NKIT * EN_NROLE * EN_NTONE; i++)
        tone[i / (EN_NROLE * EN_NTONE)][i / EN_NTONE % EN_NROLE][i % EN_NTONE] =
            (int8_t)en_tone_default(i / (EN_NROLE * EN_NTONE), i / EN_NTONE % EN_NROLE, i % EN_NTONE);
    kit = 0;
    pl_decay = pl_target;
    for (i = 0; i < EN_NSTATE; i++)
        pend[i] = off[i] = st[i] = 0.0f;
    cyc[0] = cyc[1] = cyc[2] = 0.0f;
    per[0] = per_to[0] = 71.0f;                  /* the first turns: as before */
    per[1] = per_to[1] = 163.0f;
    per[2] = per_to[2] = 409.0f;
    gift_pc = -1;
    mem_n = mem_w = 0;
    mot_len = 0;
    world = world_to = 0;
    en_crossing = 0;
    en_alg = ALG_MOTIF;
    wcycles = 1.0f;
    for (i = 0; i < EN_NSTATE; i++)
        wbias[i] = 0.0f;
    root = WORLDS[0].roots[0];
    root_due = 60.0f;
    motif_new();
    pulse_begin();
    gen_left = 1.5f * EN_SR;
    en_playing = 1;                              /* it plays from the start */
    dusk = dusk_to = 0.0f;
    opening(OPEN_S, 12.0f, 8.0f);               /* .. opening, as whenever it begins */
}

/* ------------------------------------------------------------ the render --- */
static void control(uint32_t n)                  /* once a chunk: the slow things */
{
    int i;
    mods_step(n);
    room_step(n, 0);
    echo_control(n, room.motion, modv, en_playing);   /* (and echo_wear: P_WEAR) */
    plate_tick(fm_maxf(1.0f - (1.0f - pl_target) * room.len, 0.2f));   /* (Size, in the world's room) */
    if (spl_e > 0.001f) {                        /* the splash stirs the sound itself */
        float d = drift > 1.0f ? 1.0f : drift;
        age_spl_blur = d * spl_e * (0.35f + 0.8f * fm_fabsf(spl[S_FOLD]));
        age_spl_haze = d * fm_clampf(-0.7f * spl[S_LIGHT], -0.5f, 0.6f) * fm_minf(spl_e * 1.5f, 1.0f);
        spl_echo = 1.0f + d * spl_e * (0.6f + 2.5f * fm_maxf(spl[S_BLEED], 0.0f));
        spl_gain = 1.0f - d * fm_clampf(0.5f * spl[S_MARGIN], -0.2f, 0.4f) * fm_minf(spl_e * 1.5f, 1.0f);
        spl_wet = 1.0f + d * spl_e * (1.2f + 1.5f * fm_maxf(spl[S_BLEED], 0.0f));
    } else {
        age_spl_blur = age_spl_haze = 0.0f;
        spl_echo = spl_gain = spl_wet = 1.0f;
    }
    age_control(n, en_playing);
    edges_step(n);
    root_tick(n);
    pulse_ui();
    state_step(n);
    en_cycle = cyc[0];
    en_cyc[0] = cyc[0];
    en_cyc[1] = cyc[1];
    en_cyc[2] = cyc[2];
    en_beat_s = beat_len * (1.0f / EN_SR);
    en_root = (uint8_t)root;
    if (WORLDS[world].alg == ALG_LOOPS && en_playing)
        loops_tick(n);
    for (i = 0; i < EN_NVOICE && i < NFM; i++)
        en_glow[i] = fmv[i].on && fmv[i].wait <= 0 ? fm_minf(fmv[i].amp / fm_maxf(fmv[i].peak, 0.01f), 1.0f) : 0.0f;
}

/* (BLOPY) The music only: the generator's events on their samples and the slow control, for the N samples the engine is about
 * to render. The notes it plays go to the engine's voices (lg_out), with their delay (WAIT) counted from the start of these
 * N samples. */
void en_run(uint32_t n)
{
    drain();
    lg_off = 0;
    while (n) {
        uint32_t k = n > BLK ? BLK : n;
        if (en_playing && !en_recording) {       /* the generator's next event lands on its sample (paused while
                                                  * a phrase is played in: REC) */
            if (gen_left <= 0.0f) {
                gen_event();
                in_rest = (phrase_end & 8u) && gen_left > 3.0f * beat_len;
                phrase_end &= (uint8_t)~8u;
            }
            if (en_crossing && ((phrase_end & 4u) || cross_left <= 0.0f))
                arrive();
            if (ARP_CHORDS && arp_left <= 0.0f)
                arp_event();
            if ((float)k > gen_left)
                k = (uint32_t)gen_left + 1u;
            if (ARP_CHORDS && (float)k > arp_left)
                k = (uint32_t)arp_left + 1u;
            gen_left -= (float)k;
            cross_left -= (float)k;
            arp_left -= (float)k;
        }
        clock_s += k;
        control(k);
        lg_off += k;
        n -= k;
    }
}
