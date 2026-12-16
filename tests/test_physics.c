/* test_physics.c -- conservation, condensation and persistence. */
#include "genesis.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond, ...)                                                                           \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(cond)) {                                                                             \
            failures++;                                                                            \
            printf("  FAIL %s:%d  ", __FILE__, __LINE__);                                          \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while (0)

static SeedParams params(double attr)
{
    SeedParams p;
    p.energy_density = 1.0;
    p.frequency_diversity = 0.55;
    p.attraction_coupling = attr;
    p.thermal_gradient = 0.6;
    return p;
}

static void stats(const World *w, double *hmean, double *hstd, double *land)
{
    double m = 0.0, v = 0.0;
    int above = 0;
    for (int i = 0; i < NCELL; i++) m += w->cell[i].latent;
    m /= NCELL;
    for (int i = 0; i < NCELL; i++) {
        double d = w->cell[i].latent - m;
        v += d * d;
        if (w->cell[i].latent > w->sea_level) above++;
    }
    v /= NCELL;
    *hmean = m;
    *hstd = sqrt(v);
    *land = (double)above / NCELL;
}

/* coefficient of variation of the wave energy field */
static double wave_cv(const World *w)
{
    double mean = 0.0, var = 0.0;
    for (int i = 0; i < NCELL; i++) {
        const Cell *c = &w->cell[i];
        mean += c->re * c->re + c->im * c->im;
    }
    mean /= NCELL;
    for (int i = 0; i < NCELL; i++) {
        const Cell *c = &w->cell[i];
        double e = (c->re * c->re + c->im * c->im) - mean;
        var += e * e;
    }
    var /= NCELL;
    return mean > 1e-15 ? sqrt(var) / mean : 0.0;
}

static void test_conservation(void)
{
    printf("test_conservation\n");
    static World w;
    for (int mode = 0; mode < 2; mode++) {
        SeedParams p = params(mode ? 0.0 : 0.75);
        int preset = mode ? PRESET_PURE_WAVE : PRESET_QUANTUM;
        world_create(&w, 4242, preset, &p);
        double e0 = world_total_energy(&w);
        CHECK(fabs(e0 - w.e0) < 1e-9 * e0, "hatch budget mismatch %g vs %g", e0, w.e0);
        for (int e = 0; e < 3000; e++) {
            world_step(&w);
            if ((e % 250) == 0) {
                double err = world_budget_error(&w);
                CHECK(fabs(err) < 1e-9, "preset %d epoch %d budget error %.3e", preset, e, err);
            }
        }
        double err = world_budget_error(&w);
        CHECK(fabs(err) < 1e-9, "preset %d final budget error %.3e", preset, err);
        /* the star and space must actually be exchanging something */
        CHECK(w.e_in > 0.0 && w.e_out > 0.0, "no external exchange booked");
        CHECK(fabs(w.params.attraction_coupling - (mode ? 0.0 : 0.75)) < 1e-12,
              "attraction coupling mutated");
    }
}

static void test_condensation(void)
{
    printf("test_condensation\n");
    static World a, b;
    SeedParams pq = params(0.85);
    SeedParams pp = params(0.0);
    world_create(&a, 99, PRESET_QUANTUM, &pq);
    world_create(&b, 99, PRESET_PURE_WAVE, &pp);

    double cvq = 0.0, cvp = 0.0;
    for (int e = 0; e < 900; e++) {
        world_step(&a);
        world_step(&b);
        if (e == 899) {
            cvq = wave_cv(&a);
            cvp = wave_cv(&b);
        }
    }
    CHECK(cvq > cvp * 1.5, "quantum clustering %.3f should exceed pure wave %.3f", cvq, cvp);

    world_evolve(&a, 3000);
    world_evolve(&b, 3000);
    double mq, sq, lq, mp, sp, lp;
    stats(&a, &mq, &sq, &lq);
    stats(&b, &mp, &sp, &lp);
    CHECK(sq > 0.05, "quantum terrain did not form (std %.4f)", sq);
    CHECK(sp > 0.05, "pure wave terrain did not form (std %.4f)", sp);
    CHECK(sq > sp, "attraction should build taller structure (%.3f vs %.3f)", sq, sp);
    CHECK(lq > 0.15 && lq < 0.95, "quantum land fraction implausible: %.3f", lq);
    CHECK(lp > 0.15 && lp < 0.95, "pure wave land fraction implausible: %.3f", lp);
    /* distinct worlds, same seed */
    CHECK(fabs(mq - mp) > 1e-6, "presets produced identical terrain");
}

static void test_hydrology(void)
{
    printf("test_hydrology\n");
    static World w;
    SeedParams p = params(0.75);
    world_create(&w, 7, PRESET_QUANTUM, &p);
    double w0 = 0.0, v0 = 0.0;
    for (int i = 0; i < NCELL; i++) {
        w0 += w.cell[i].water;
        v0 += w.cell[i].vapor;
    }
    world_evolve(&w, 5000);
    double w1 = 0.0, v1 = 0.0;
    for (int i = 0; i < NCELL; i++) {
        w1 += w.cell[i].water;
        v1 += w.cell[i].vapor;
    }
    CHECK(w1 > 0.35 * w0, "surface water drained away (%.1f of %.1f)", w1, w0);
    CHECK(v1 > 0.0, "atmosphere dried out");
    CHECK(fabs(world_budget_error(&w)) < 1e-9, "hydrology broke conservation");
}

static void test_persistence(void)
{
    printf("test_persistence\n");
    static World w, r;
    SeedParams p = params(0.75);
    world_create(&w, 31337, PRESET_QUANTUM, &p);
    world_evolve(&w, 400);
    const char *path = "/tmp/genesis_test_world.bin";
    CHECK(world_save(&w, path) == 0, "save failed");
    CHECK(world_load(&r, path) == 0, "load failed");
    CHECK(r.epoch == w.epoch, "epoch not restored");
    CHECK(r.seed == w.seed, "seed not restored");
    CHECK(fabs(r.e_total - w.e_total) < 1e-6 * w.e_total, "energy not restored");
    CHECK(fabs(r.avatar.x - w.avatar.x) < 1e-12, "avatar not restored");
    /* a restored world must continue along the same trajectory */
    world_evolve(&w, 50);
    world_evolve(&r, 50);
    CHECK(w.epoch == r.epoch, "epochs diverged after restore");
    CHECK(fabs(w.e_total - r.e_total) < 1e-6 * w.e_total, "trajectory diverged after restore");
    remove(path);
}

static void test_determinism(void)
{
    printf("test_determinism\n");
    static World a, b;
    SeedParams p = params(0.75);
    world_create(&a, 1234, PRESET_QUANTUM, &p);
    world_create(&b, 1234, PRESET_QUANTUM, &p);
    world_evolve(&a, 300);
    world_evolve(&b, 300);
    CHECK(a.e_total == b.e_total, "same seed diverged");
    CHECK(a.cell[NCELL / 2].latent == b.cell[NCELL / 2].latent, "same seed terrain diverged");

    static World c;
    world_create(&c, 1235, PRESET_QUANTUM, &p);
    world_evolve(&c, 300);
    CHECK(c.cell[NCELL / 2].latent != a.cell[NCELL / 2].latent, "different seeds matched");
}

int main(void)
{
    printf("== physics suite\n");
    test_conservation();
    test_condensation();
    test_hydrology();
    test_persistence();
    test_determinism();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
