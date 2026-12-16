/* genesis.h -- Multi-Seed Self-Forming World Engine (C11 core)
 *
 * The world is a field of complex energy amplitudes (A * e^(i*theta)) plus the
 * thermal, latent, vapour, surface-water, acoustic and biological reservoirs
 * that energy is exchanged with. Every update is written as a balanced
 * transfer between two reservoirs, so the total budget is conserved by
 * construction. No map, tile script or prefab is ever loaded.
 */
#ifndef GENESIS_H
#define GENESIS_H

#include <stddef.h>
#include <stdint.h>

#define GW 64
#define GH 48
#define NCELL (GW * GH)
#define MAX_ORGS 384
#define GENOME_LEN 6
#define SENSE_W 16
#define SENSE_H 12
#define HEAR_BANDS 16
#define WORLD_MAGIC "GENW"
#define WORLD_VERSION 3

/* physics law presets */
enum {
    PRESET_QUANTUM = 0,   /* cohesive clustering: long range phase attraction */
    PRESET_PURE_WAVE = 1, /* no attraction: local resonance + conservation only */
    PRESET_CUSTOM = 2
};

typedef struct {
    double energy_density;      /* wave energy per cell at hatch */
    double frequency_diversity; /* 0 = single mode, 1 = broad spectrum */
    double attraction_coupling; /* 0 = none, 1 = strong */
    double thermal_gradient;    /* primordial pole-to-pole heat bias */
} SeedParams;

typedef struct {
    double re, im;      /* wave amplitude */
    double temp;        /* thermal energy */
    double latent;      /* structural / mineral energy (=> terrain height) */
    double vapor;       /* atmospheric moisture energy */
    double water;       /* surface water energy */
    double hardness;    /* derived material property 0..1 */
    double mineral;     /* derived material property 0..1 */
} Cell;

typedef struct {
    int alive;
    uint32_t id;
    uint32_t parent;
    int x, y;
    double energy;   /* biomass energy (part of the world budget) */
    double age;
    double lifespan;
    double damage;
    double genome[GENOME_LEN];
    double voice_hz;
    uint32_t calls;
} Organism;

typedef struct {
    double x, y;        /* continuous cell coordinates */
    double heading;     /* radians */
    double energy;
    double carried;     /* lifted material energy */
    double carried_hardness;
    double prev_lum[SENSE_W * SENSE_H];
    double prev_bands[HEAR_BANDS];
    double prev_band_sum;
    int have_prev;
    uint32_t moves, inspects, lifts, uses, vocalizes, rests;
} Avatar;

typedef struct {
    uint32_t version;
    uint32_t seed;
    int preset;
    SeedParams params;
    uint64_t epoch;
    double sun_phase;
    double sea_level;
    double e0; /* budget at hatch, for the conservation audit */
    Cell cell[NCELL];
    double sound[NCELL];
    Organism org[MAX_ORGS];
    int norg;
    uint32_t next_org_id;
    Avatar avatar;
    unsigned char occ[NCELL]; /* local population density, rebuilt each epoch */
    uint64_t rng;
    /* derived diagnostics */
    double e_wave, e_thermal, e_latent, e_vapor, e_water, e_sound, e_bio,
        e_avatar, e_total;
    /* external exchange with the star and with space, tracked so that the
       conservation invariant is total == e0 + e_in - e_out */
    double e_in, e_out;
    double e_in_c, e_out_c; /* Kahan compensation for the external counters */
} World;

/* ---- math / rng ------------------------------------------------------- */
uint64_t rng_next(uint64_t *s);
double rng_double(uint64_t *s);
double rng_range(uint64_t *s, double lo, double hi);
double clampd(double v, double lo, double hi);

/* ---- world ----------------------------------------------------------- */
int world_create(World *w, uint32_t seed, int preset, const SeedParams *p);
void world_hatch(World *w);
void world_step(World *w);
void world_evolve(World *w, uint64_t epochs);
void world_metrics(World *w);
double world_total_energy(const World *w);
double world_budget_error(const World *w);
void world_exchange(World *w, double in, double out);

/* ---- life ------------------------------------------------------------ */
void life_step(World *w);
int life_population(const World *w);
int life_niches(const World *w);

/* ---- senses ---------------------------------------------------------- */
typedef struct {
    double luminance[SENSE_W * SENSE_H];
    double depth[SENSE_W * SENSE_H];
    double edges[SENSE_W * SENSE_H];
    double motion[SENSE_W * SENSE_H];
    double bands[HEAR_BANDS];
    double cadence;
    double resistance, roughness, thermal_warmth, effort_load;
    double body_energy, carried, heading, x, y, water_depth;
    int organisms_visible;
} Senses;

void world_senses(World *w, Senses *s);

/* ---- actions --------------------------------------------------------- */
typedef struct {
    char choice[32];
    double a, b;
    char text[256];
} Action;

int world_act(World *w, const Action *act, char *out, size_t outsz);

/* ---- io -------------------------------------------------------------- */
int world_save(const World *w, const char *path);
int world_load(World *w, const char *path);
double rss_mb(void);

/* tiny JSON writer */
typedef struct {
    char *buf;
    size_t cap, len;
    int truncated;
} Json;

void json_init(Json *j, char *buf, size_t cap);
void json_raw(Json *j, const char *s);
void json_str(Json *j, const char *s);
void json_num(Json *j, double v);
void json_int(Json *j, long long v);
void json_key(Json *j, const char *k);

void world_json(const World *w, char *buf, size_t cap);
void senses_json(const Senses *s, char *buf, size_t cap);

#endif /* GENESIS_H */
