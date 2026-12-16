/* test_life.c -- abiogenesis, ecology and adaptation. */
#include "genesis.h"

#include <math.h>
#include <stdio.h>

static int failures = 0, checks = 0;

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

static SeedParams params(double attr, double energy, double thermal)
{
    SeedParams p;
    p.energy_density = energy;
    p.frequency_diversity = 0.55;
    p.attraction_coupling = attr;
    p.thermal_gradient = thermal;
    return p;
}

static void test_abiogenesis(void)
{
    printf("test_abiogenesis\n");
    static World w;
    SeedParams p = params(0.75, 1.0, 0.6);
    world_create(&w, 5, PRESET_QUANTUM, &p);
    CHECK(life_population(&w) == 0, "world hatched with organisms already alive");
    int first = -1;
    for (int e = 1; e <= 1200; e++) {
        world_step(&w);
        if (first < 0 && life_population(&w) > 0) first = e;
    }
    CHECK(first > 0, "no organism ever condensed out of the energy field");
    CHECK(first < 400, "abiogenesis took %d epochs, expected spontaneous emergence", first);
    CHECK(life_population(&w) > 10, "population never took hold (%d)", life_population(&w));
    CHECK(fabs(world_budget_error(&w)) < 1e-9, "life broke conservation");
}

static void test_ecology(void)
{
    printf("test_ecology\n");
    static World w;
    SeedParams p = params(0.75, 1.0, 0.6);
    world_create(&w, 21, PRESET_QUANTUM, &p);
    world_evolve(&w, 3000);

    int pop = life_population(&w);
    CHECK(pop > 20, "ecology collapsed (population %d)", pop);
    CHECK(life_niches(&w) >= 2, "only %d ecological niche(s) occupied", life_niches(&w));

    double esum = 0.0, dsum = 0.0;
    double gmin[GENOME_LEN], gmax[GENOME_LEN];
    for (int k = 0; k < GENOME_LEN; k++) {
        gmin[k] = 2.0;
        gmax[k] = -1.0;
    }
    int n = 0;
    for (int i = 0; i < w.norg; i++) {
        const Organism *o = &w.org[i];
        if (!o->alive) continue;
        n++;
        esum += o->energy;
        dsum += o->damage;
        for (int k = 0; k < GENOME_LEN; k++) {
            if (o->genome[k] < gmin[k]) gmin[k] = o->genome[k];
            if (o->genome[k] > gmax[k]) gmax[k] = o->genome[k];
        }
    }
    CHECK(n == pop, "population counter %d disagrees with pool %d", pop, n);
    /* survivors are viable: they hold far more than the energy that seeded them */
    CHECK(esum / pop > 1.0, "survivors are starving (mean energy %.3f)", esum / pop);
    CHECK(dsum / pop < 0.85, "survivors are badly damaged (%.3f)", dsum / pop);
    /* the genome pool keeps variation: not a clonal monoculture */
    double spread = 0.0;
    for (int k = 0; k < GENOME_LEN; k++) spread += gmax[k] - gmin[k];
    CHECK(spread > 0.5, "genome pool collapsed to a single strategy (spread %.3f)", spread);
    /* biomass is a real reservoir inside the budget */
    CHECK(w.e_bio > 1.0, "biomass not accounted in the energy budget");
    CHECK(fabs(world_budget_error(&w)) < 1e-9, "ecology broke conservation");
}

static void test_negative_control(void)
{
    printf("test_negative_control\n");
    static World w;
    /* an almost empty seed is nearly sterile: the star still warms it, but
       with almost no primordial energy or water it cannot carry a biosphere */
    SeedParams p = params(0.75, 0.02, 0.0);
    world_create(&w, 3, PRESET_QUANTUM, &p);
    world_evolve(&w, 600);
    CHECK(life_population(&w) < 25, "a barren seed carried a biosphere (%d organisms)",
          life_population(&w));
    CHECK(w.e_bio < 25.0, "barren seed accumulated biomass (%f)", w.e_bio);
    CHECK(fabs(world_budget_error(&w)) < 1e-9, "empty world broke conservation");
}

static void test_life_in_both_presets(void)
{
    printf("test_life_in_both_presets\n");
    static World w;
    for (int mode = 0; mode < 2; mode++) {
        SeedParams p = params(mode ? 0.0 : 0.75, 1.0, 0.6);
        world_create(&w, 77 + mode, mode ? PRESET_PURE_WAVE : PRESET_QUANTUM, &p);
        world_evolve(&w, 2500);
        CHECK(life_population(&w) > 10, "preset %d produced no biosphere (%d)",
              mode ? PRESET_PURE_WAVE : PRESET_QUANTUM, life_population(&w));
        CHECK(life_niches(&w) >= 1, "preset %d produced no niches", mode);
        CHECK(fabs(world_budget_error(&w)) < 1e-9, "preset %d broke conservation", mode);
    }
}

int main(void)
{
    printf("== life suite\n");
    test_abiogenesis();
    test_ecology();
    test_negative_control();
    test_life_in_both_presets();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
