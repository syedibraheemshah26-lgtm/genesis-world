/* genesis_life.c -- algorithmic organisms, abiogenesis and ecology.
 *
 * Nothing here is scripted: a protocell condenses wherever free energy is
 * abundant enough, its genome is random, and from then on differential
 * survival does the rest. Genomes encode homeostatic drives, not behaviours:
 *
 *   0 harvest     preference for wave energy vs thermal energy
 *   1 thermal     preferred temperature (thermal niche)
 *   2 repair      structural maintenance budget
 *   3 sense       sensing radius for resource gradients
 *   4 motility    willingness to pay the locomotion cost
 *   5 vocal       investment in harmonic signalling
 */
#include "genesis.h"

#include <math.h>
#include <string.h>

static inline void move_energy(double *src, double *dst, double amt)
{
    if (amt <= 0.0 || *src <= 0.0) return;
    if (amt > *src) amt = *src;
    *src -= amt;
    *dst += amt;
}


#define ABIO_COST 0.50
#define ABIO_SAMPLES 64
#define REPRO_AT 1.20
#ifndef CROWD_COST
#define CROWD_COST 0.08
#endif
#ifndef HEAT_HARVEST
#define HEAT_HARVEST 0.12
#endif
#ifndef WAVE_HARVEST
#define WAVE_HARVEST 0.16
#endif
#ifndef REPRO_CROWD
#define REPRO_CROWD 4
#endif
#define MUT_RATE 0.30
#define MUT_STEP 0.09

static inline int idx(int x, int y) { return y * GW + x; }

static inline double wave_e(const Cell *c) { return c->re * c->re + c->im * c->im; }

static inline double free_energy(const Cell *c)
{
    return 0.60 * wave_e(c) + 0.40 * c->temp + 0.20 * c->water;
}

static void harvest_wave(Cell *c, double *dst, double amt)
{
    double W = wave_e(c);
    if (W <= 1e-12 || amt <= 0.0) return;
    if (amt > 0.50 * W) amt = 0.50 * W;
    double f = sqrt((W - amt) / W);
    c->re *= f;
    c->im *= f;
    *dst += amt;
}

static void die(World *w, Organism *o)
{
    int i = idx(o->x, o->y);
    Cell *c = &w->cell[i];
    if (w->occ[i] > 0) w->occ[i]--;
    /* the body returns to the world: half mineral, half heat */
    c->latent += 0.55 * o->energy;
    c->temp += 0.45 * o->energy;
    o->energy = 0.0;
    o->alive = 0;
}

static int spawn(World *w, int x, int y, double energy, uint32_t parent)
{
    if (w->norg >= MAX_ORGS) {
        /* reuse a dead slot before giving up */
        int slot = -1;
        for (int i = 0; i < w->norg; i++)
            if (!w->org[i].alive) { slot = i; break; }
        if (slot < 0) return -1;
        Organism *o = &w->org[slot];
        memset(o, 0, sizeof *o);
        o->alive = 1;
        o->id = w->next_org_id++;
        o->parent = parent;
        o->x = x;
        o->y = y;
        o->energy = energy;
        return slot;
    }
    Organism *o = &w->org[w->norg];
    memset(o, 0, sizeof *o);
    o->alive = 1;
    o->id = w->next_org_id++;
    o->parent = parent;
    o->x = x;
    o->y = y;
    o->energy = energy;
    return w->norg++;
}

static void abiogenesis(World *w)
{
    int alive = life_population(w);
    if (alive >= MAX_ORGS) return;
    for (int s = 0; s < ABIO_SAMPLES; s++) {
        int i = (int)(rng_next(&w->rng) % NCELL);
        Cell *c = &w->cell[i];
        double fe = free_energy(c);
        double excess = fe - 1.15 * ABIO_COST;
        if (excess <= 0.0) continue;
        double p = 0.05 * excess;
        if (p > 0.5) p = 0.5;
        if (rng_double(&w->rng) > p) continue;
        if (alive >= MAX_ORGS) return;
        /* build the protocell out of the local free energy */
        double from_wave = 0.0, from_heat = 0.0;
        harvest_wave(c, &from_wave, 0.60 * ABIO_COST);
        move_energy(&c->temp, &from_heat, 0.40 * ABIO_COST);
        double got = from_wave + from_heat;
        if (got < 0.30 * ABIO_COST) {
            /* not enough free energy condensed: give it back to the world */
            c->temp += 0.5 * got;
            c->latent += 0.5 * got;
            continue;
        }
        int slot = spawn(w, i % GW, i / GW, got, 0);
        if (slot < 0) return;
        Organism *o = &w->org[slot];
        for (int g = 0; g < GENOME_LEN; g++) o->genome[g] = rng_double(&w->rng);
        o->age = 0.0;
        o->damage = 0.0;
        o->lifespan = 260.0 + 900.0 * o->genome[2];
        o->voice_hz = 90.0 + 620.0 * o->genome[5];
        alive++;
    }
}

/* local occupancy, rebuilt once per epoch: gives reproduction a real
   crowding pressure so the biosphere settles below the array limit */
static int crowd_at(const World *w, const Organism *o)
{
    int n = 0;
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            int nx = o->x + dx, ny = o->y + dy;
            if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
            n += w->occ[idx(nx, ny)];
        }
    }
    return n;
}

static void organism_step(World *w, Organism *o, int *alive)
{
    int i = idx(o->x, o->y);
    Cell *c = &w->cell[i];
    const double *g = o->genome;

    /* --- harvest ------------------------------------------------------- */
    double W = wave_e(c);
    double want_wave = WAVE_HARVEST * g[0] * (0.5 + g[3]) * W / (1.0 + W);
    harvest_wave(c, &o->energy, want_wave);
    /* ambient heat exchange is available to every body regardless of
       specialisation, so a wave specialist cannot starve in a warm basin */
    double want_heat = (0.05 + 0.07 * (1.0 - g[0])) * c->temp / (1.0 + c->temp);
    if (want_heat > 0.0) {
        if (want_heat > c->temp) want_heat = c->temp;
        c->temp -= want_heat;
        o->energy += want_heat;
    }

    /* --- thermal homeostasis ------------------------------------------- */
    double pref = g[1] * 2.6;
    double dev = fabs(c->temp - pref) / (0.55 + pref);
    o->damage += 0.035 * dev - 0.05 * g[2];
    o->damage = clampd(o->damage, 0.0, 1.0);

    /* --- metabolism ----------------------------------------------------
       local crowding raises the cost of living: the negative feedback that
       keeps a biosphere below its array limit instead of stripping the field */
    double crowd = (double)crowd_at(w, o);
    double cost = (0.014 + 0.008 * g[4] + 0.006 * g[3] + 0.012 * o->damage) *
                  (1.0 + 0.4 * g[2]) * (1.0 + CROWD_COST * crowd);
    if (o->energy <= cost) {
        die(w, o);
        (*alive)--;
        return;
    }
    o->energy -= cost;
    c->temp += 0.80 * cost;
    c->latent += 0.20 * cost;

    /* --- locomotion: follow the resource gradient ---------------------- */
    if (g[4] > 0.08 && rng_double(&w->rng) < 0.25 + 0.75 * g[4]) {
        int reach = 1 + (int)(g[3] * 3.0);
        int bx = o->x, by = o->y;
        double best = free_energy(c);
        for (int dy = -reach; dy <= reach; dy += reach > 1 ? reach : 1) {
            for (int dx = -reach; dx <= reach; dx += reach > 1 ? reach : 1) {
                int nx = o->x + dx, ny = o->y + dy;
                if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
                if (dx == 0 && dy == 0) continue;
                double fe = free_energy(&w->cell[idx(nx, ny)]);
                if (fe > best * 1.02) { best = fe; bx = nx; by = ny; }
            }
        }
        if (bx != o->x || by != o->y) {
            Cell *t = &w->cell[idx(bx, by)];
            double move_cost = 0.012 * (0.25 + t->hardness) * (1.0 + 0.5 * g[4]);
            if (o->energy > move_cost + 0.05) {
                o->energy -= move_cost;
                t->temp += 0.6 * move_cost;
                c->temp += 0.4 * move_cost;
                if (w->occ[i] > 0) w->occ[i]--;
                if (w->occ[idx(bx, by)] < 255) w->occ[idx(bx, by)]++;
                o->x = bx;
                o->y = by;
                c = t;
                i = idx(bx, by);
            }
        }
    }

    /* --- harmonic vocalisation ---------------------------------------- */
    if (g[5] > 0.25 && o->energy > 0.35 && rng_double(&w->rng) < 0.03 * g[5]) {
        double call = 0.02 * o->energy;
        double deposited = 0.0;
        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                int nx = o->x + dx, ny = o->y + dy;
                if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
                double wgt = (dx == 0 && dy == 0) ? 0.28 : 0.09;
                w->sound[idx(nx, ny)] += call * wgt;
                deposited += call * wgt;
            }
        }
        if (deposited > o->energy) deposited = o->energy;
        o->energy -= deposited;
        o->calls++;
    }

    /* --- reproduction -------------------------------------------------- */
    if (o->energy > REPRO_AT && o->damage < 0.75 && *alive < MAX_ORGS &&
        crowd_at(w, o) < REPRO_CROWD) {
        double half = 0.5 * o->energy;
        o->energy -= half;
        int slot = spawn(w, o->x, o->y, half, o->id);
        if (slot >= 0) {
            (*alive)++;
            if (w->occ[i] < 255) w->occ[i]++;
            Organism *ch = &w->org[slot];
            for (int k = 0; k < GENOME_LEN; k++) {
                double v = o->genome[k];
                if (rng_double(&w->rng) < MUT_RATE)
                    v += rng_range(&w->rng, -MUT_STEP, MUT_STEP);
                ch->genome[k] = clampd(v, 0.0, 1.0);
            }
            ch->age = 0.0;
            ch->damage = 0.0;
            ch->lifespan = 260.0 + 900.0 * ch->genome[2];
            ch->voice_hz = 90.0 + 620.0 * ch->genome[5];
        }
    }

    /* --- senescence ----------------------------------------------------- */
    o->age += 1.0;
    if (o->age > o->lifespan) {
        die(w, o);
        (*alive)--;
    }
}

void life_step(World *w)
{
    int alive;
    abiogenesis(w);
    alive = life_population(w);
    memset(w->occ, 0, sizeof w->occ);
    for (int i = 0; i < w->norg; i++) {
        if (!w->org[i].alive) continue;
        int cell = idx(w->org[i].x, w->org[i].y);
        if (w->occ[cell] < 255) w->occ[cell]++;
    }
    for (int i = 0; i < w->norg; i++) {
        Organism *o = &w->org[i];
        if (!o->alive) continue;
        if (o->x < 0 || o->y < 0 || o->x >= GW || o->y >= GH) {
            die(w, o);
            alive--;
            continue;
        }
        organism_step(w, o, &alive);
    }
    /* compact the pool so slot reuse stays cheap */
    if (w->norg >= MAX_ORGS) {
        int w2 = 0;
        for (int i = 0; i < w->norg; i++)
            if (w->org[i].alive) w->org[w2++] = w->org[i];
        w->norg = w2;
    }
}

int life_population(const World *w)
{
    int n = 0;
    for (int i = 0; i < w->norg; i++)
        if (w->org[i].alive) n++;
    return n;
}

int life_niches(const World *w)
{
    int bins[8];
    memset(bins, 0, sizeof bins);
    for (int i = 0; i < w->norg; i++) {
        const Organism *o = &w->org[i];
        if (!o->alive) continue;
        int b = (int)(o->genome[1] * 3.999) + 4 * (int)(o->genome[0] * 1.999);
        if (b < 0) b = 0;
        if (b > 7) b = 7;
        bins[b]++;
    }
    int n = 0;
    for (int i = 0; i < 8; i++)
        if (bins[i] >= 3) n++;
    return n;
}
