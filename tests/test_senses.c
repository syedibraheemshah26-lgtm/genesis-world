/* test_senses.c -- receptors, occlusion and action consequences. */
#include "genesis.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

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

static void act(World *w, const char *choice, double a, double b, int expect_ok)
{
    Action ac;
    char msg[512];
    memset(&ac, 0, sizeof ac);
    snprintf(ac.choice, sizeof ac.choice, "%s", choice);
    ac.a = a;
    ac.b = b;
    int ok = world_act(w, &ac, msg, sizeof msg);
    if (expect_ok >= 0)
        CHECK(ok == expect_ok, "action %s returned %d (%s)", choice, ok, msg);
}

static void test_grid_shapes(void)
{
    printf("test_grid_shapes\n");
    static World w;
    SeedParams p = {1.0, 0.55, 0.75, 0.6};
    world_create(&w, 8, PRESET_QUANTUM, &p);
    world_evolve(&w, 600);

    Senses s;
    world_senses(&w, &s);
    int bad = 0;
    for (int i = 0; i < SENSE_W * SENSE_H; i++) {
        if (s.luminance[i] < 0.0 || s.luminance[i] > 1.0) bad++;
        if (s.depth[i] < 0.0 || s.depth[i] > 1.0) bad++;
        if (s.edges[i] < 0.0 || s.edges[i] > 1.0) bad++;
        if (s.motion[i] < 0.0 || s.motion[i] > 1.0) bad++;
    }
    CHECK(bad == 0, "%d sensory samples fell outside their range", bad);
    for (int k = 0; k < HEAR_BANDS; k++)
        CHECK(s.bands[k] >= 0.0 && s.bands[k] <= 1.0, "band %d out of range (%f)", k,
              s.bands[k]);
    CHECK(s.cadence >= 0.0 && s.cadence <= 1.0, "cadence out of range");
    CHECK(s.resistance >= 0.0 && s.resistance <= 1.5, "resistance out of range");
    CHECK(s.roughness >= 0.0 && s.roughness <= 1.0, "roughness out of range");
    CHECK(s.thermal_warmth >= 0.0 && s.thermal_warmth <= 1.0, "warmth out of range");
    CHECK(s.effort_load >= 0.0 && s.effort_load <= 1.0, "effort out of range");
    CHECK(fabs(s.x - w.avatar.x) < 1e-12 && fabs(s.y - w.avatar.y) < 1e-12,
          "proprioception does not match the body");

    /* the field of view must actually contain structure, not a flat colour */
    double mn = 1e9, mx = -1e9;
    for (int i = 0; i < SENSE_W * SENSE_H; i++) {
        if (s.luminance[i] < mn) mn = s.luminance[i];
        if (s.luminance[i] > mx) mx = s.luminance[i];
    }
    CHECK(mx - mn > 0.02, "visual field is featureless (range %.4f)", mx - mn);

    /* looking up must show sky, i.e. depth 0 on the top row */
    int sky = 0;
    for (int c = 0; c < SENSE_W; c++)
        if (s.depth[c] == 0.0) sky++;
    CHECK(sky > 0, "no sky visible on the top row");
}

static void test_motion_and_cadence(void)
{
    printf("test_motion_and_cadence\n");
    static World w;
    SeedParams p = {1.0, 0.55, 0.75, 0.6};
    world_create(&w, 12, PRESET_QUANTUM, &p);
    world_evolve(&w, 400);
    Senses a, b;
    world_senses(&w, &a);
    double first = 0.0;
    for (int i = 0; i < SENSE_W * SENSE_H; i++) first += a.motion[i];
    CHECK(first == 0.0, "the very first frame reported motion");
    world_evolve(&w, 40);
    act(&w, "turn", 1.1, 0.0, 1);
    world_senses(&w, &b);
    double m = 0.0;
    for (int i = 0; i < SENSE_W * SENSE_H; i++) m += b.motion[i];
    CHECK(m > 0.0, "turning produced no motion signal");
    CHECK(b.cadence >= 0.0, "cadence invalid");
}

static void test_actions(void)
{
    printf("test_actions\n");
    static World w;
    SeedParams p = {1.0, 0.55, 0.75, 0.6};
    world_create(&w, 15, PRESET_QUANTUM, &p);
    world_evolve(&w, 500);

    double x0 = w.avatar.x;
    double e0 = w.avatar.energy;
    double budget = world_total_energy(&w);
    act(&w, "move", 1.0, 0.0, 1);
    CHECK(w.avatar.x == x0 + 1.0 || w.avatar.x == x0, "avatar did not move in x");
    CHECK(w.avatar.energy < e0, "movement was free");
    CHECK(fabs(world_total_energy(&w) - budget) < 1e-9 * budget,
          "movement created or destroyed energy");

    /* lifting moves matter from the ground into the body, conserving it */
    double latent0 = w.cell[(int)w.avatar.y * GW + (int)w.avatar.x].latent;
    double carried0 = w.avatar.carried;
    act(&w, "touch_or_lift", 0.0, 0.0, 1);
    double latent1 = w.cell[(int)w.avatar.y * GW + (int)w.avatar.x].latent;
    CHECK(w.avatar.carried > carried0, "nothing was lifted");
    CHECK(latent1 < latent0, "lifting did not remove material from the ground");
    CHECK(fabs((latent0 - latent1) - (w.avatar.carried - carried0)) < 1e-9,
          "lift was not conservative");
    CHECK(fabs(world_total_energy(&w) - budget) < 1e-9 * budget, "lift broke conservation");

    /* using it puts it back */
    double carried1 = w.avatar.carried;
    act(&w, "combine_or_use", 0.0, 0.0, 1);
    CHECK(w.avatar.carried < carried1, "material was not used");
    CHECK(fabs(world_total_energy(&w) - budget) < 1e-9 * budget, "use broke conservation");

    /* vocalising feeds the acoustic field out of the body */
    double snd = 0.0;
    for (int i = 0; i < NCELL; i++) snd += w.sound[i];
    double e1 = w.avatar.energy;
    act(&w, "vocalize", 0.0, 0.0, 1);
    double snd2 = 0.0;
    for (int i = 0; i < NCELL; i++) snd2 += w.sound[i];
    CHECK(snd2 > snd, "vocalising produced no sound");
    CHECK(w.avatar.energy < e1, "vocalising was free");
    CHECK(fabs(world_total_energy(&w) - budget) < 1e-9 * budget, "voice broke conservation");

    /* resting draws warmth back into the body */
    w.avatar.energy = 0.2;
    budget = world_total_energy(&w);
    act(&w, "rest", 0.0, 0.0, 1);
    CHECK(w.avatar.energy > 0.2, "resting recovered nothing");
    CHECK(fabs(world_total_energy(&w) - budget) < 1e-9 * budget, "rest broke conservation");

    act(&w, "inspect", 0.0, 0.0, 1);
    act(&w, "nonsense", 0.0, 0.0, 0);
}

static void test_no_hidden_state_leak(void)
{
    printf("test_no_hidden_state_leak\n");
    /* the sensory frame must be derivable only from the world: two identical
       worlds produce identical frames */
    static World a, b;
    SeedParams p = {1.0, 0.55, 0.75, 0.6};
    world_create(&a, 31, PRESET_QUANTUM, &p);
    world_create(&b, 31, PRESET_QUANTUM, &p);
    world_evolve(&a, 250);
    world_evolve(&b, 250);
    Senses sa, sb;
    world_senses(&a, &sa);
    world_senses(&b, &sb);
    CHECK(memcmp(sa.luminance, sb.luminance, sizeof sa.luminance) == 0,
          "identical worlds produced different sight");
    CHECK(memcmp(sa.bands, sb.bands, sizeof sa.bands) == 0,
          "identical worlds produced different hearing");
}

int main(void)
{
    printf("== senses suite\n");
    test_grid_shapes();
    test_motion_and_cadence();
    test_actions();
    test_no_hidden_state_leak();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
