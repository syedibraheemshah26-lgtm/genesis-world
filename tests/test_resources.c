/* test_resources.c -- the < 100 MB baseline resident set guarantee. */
#include "genesis.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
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

int main(void)
{
    printf("== resources suite\n");
    static World w;
    SeedParams p = {1.0, 0.55, 0.75, 0.6};
    world_create(&w, 909, PRESET_QUANTUM, &p);
    world_evolve(&w, 2000);

    double rss = rss_mb();
    printf("  peak RSS after 2000 epochs: %.2f MB\n", rss);
    CHECK(rss > 0.0, "could not read /proc/self/status");
    CHECK(rss < 100.0, "baseline RSS %.2f MB exceeds the 100 MB budget", rss);

    size_t world_bytes = sizeof(World);
    printf("  World struct: %.2f MB\n", (double)world_bytes / (1024.0 * 1024.0));
    CHECK(world_bytes < 4u * 1024u * 1024u, "world state is too large: %zu bytes", world_bytes);

    /* the sensory frame must be a bounded, fixed size payload */
    static char buf[262144];
    Senses s;
    world_senses(&w, &s);
    senses_json(&s, buf, sizeof buf);
    size_t n = strlen(buf);
    printf("  sensory frame JSON: %zu bytes\n", n);
    CHECK(n > 200 && n < sizeof buf, "sensory frame size implausible: %zu", n);

    /* and it must round-trip through the size-limited writer without truncation */
    Json j;
    json_init(&j, buf, sizeof buf);
    json_raw(&j, "{");
    json_key(&j, "bands");
    json_raw(&j, "[");
    for (int k = 0; k < HEAR_BANDS; k++) {
        if (k) json_raw(&j, ",");
        json_num(&j, s.bands[k]);
    }
    json_raw(&j, "]}");
    CHECK(!j.truncated, "JSON writer truncated a small document");

    /* a truncated buffer must be flagged, never silently overflowed */
    char tiny[8];
    json_init(&j, tiny, sizeof tiny);
    json_raw(&j, "0123456789abcdef");
    CHECK(j.truncated, "JSON writer did not flag overflow");

    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
