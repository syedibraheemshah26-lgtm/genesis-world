/* genesis_math.c -- deterministic rng and small numeric helpers */
#include "genesis.h"
#include <stdio.h>
#include <stdlib.h>

uint64_t rng_next(uint64_t *s)
{
    /* splitmix64 */
    uint64_t z = (*s += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

double rng_double(uint64_t *s)
{
    return (double)(rng_next(s) >> 11) * (1.0 / 9007199254740992.0);
}

double rng_range(uint64_t *s, double lo, double hi)
{
    return lo + (hi - lo) * rng_double(s);
}

double clampd(double v, double lo, double hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

double rss_mb(void)
{
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    double kb = -1.0;
    if (!f) return -1.0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == 'V' && line[1] == 'm' && line[2] == 'H') { /* VmHWM */
            const char *p = line;
            while (*p && (*p < '0' || *p > '9')) p++;
            kb = atof(p);
            break;
        }
    }
    fclose(f);
    return kb < 0 ? -1.0 : kb / 1024.0;
}
