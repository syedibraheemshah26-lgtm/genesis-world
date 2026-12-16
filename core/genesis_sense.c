/* genesis_sense.c -- first person sensory receptors.
 *
 * The world is never handed to a mind as data structures. It is only ever
 * observable through three human-like channels:
 *
 *   sight  : 16x12 luminance / depth / edge / motion grids raycast from the
 *            avatar's eyes, so terrain, weather and organisms occlude properly
 *   hearing: 16 harmonic bands + cadence from wind, water, rock and calls
 *   touch  : resistance, roughness, warmth and effort from the ground contact
 */
#include "genesis.h"

#include <math.h>
#include <string.h>

#define EYE_HEIGHT 1.7
#define MAX_RAY 26.0
#define FOV 1.85 /* ~106 degrees */

static inline int idx(int x, int y) { return y * GW + x; }

void world_senses(World *w, Senses *s)
{
    memset(s, 0, sizeof *s);
    Avatar *a = &w->avatar;
    int ax = (int)clampd(a->x, 0, GW - 1);
    int ay = (int)clampd(a->y, 0, GH - 1);
    const Cell *here = &w->cell[idx(ax, ay)];

    double day = 0.5 + 0.5 * sin(w->sun_phase);
    double fog = clampd(0.08 + 0.35 * here->vapor / (1.0 + here->vapor), 0.0, 0.85);
    double light = 0.15 + 0.85 * day;

    /* ---------------------------------------------------------- sight --- */
    {
        double here_h = here->latent + here->water * 0.55;
        double eye = here_h + 1.45;
        double sun_az = w->sun_phase;
        double sun_el = 0.30 + 0.55 * sin(w->sun_phase);
        double sun_x = cos(sun_az) * cos(sun_el);
        double sun_y = sin(sun_az) * cos(sun_el);
        double sun_z = sin(sun_el);
        for (int c = 0; c < SENSE_W; c++) {
            double az = a->heading + ((double)c / (SENSE_W - 1) - 0.5) * FOV;
            double dx = cos(az), dy = sin(az);
            for (int r = 0; r < SENSE_H; r++) {
                double elev = (0.5 - ((double)r + 0.5) / SENSE_H) * 0.90;
                double slope = tan(elev);
                int hit = 0;
                double lum = 0.0, depth = 0.0;
                double sky_lum = 0.10 + 0.78 * light * (1.0 - 0.45 * fabs(slope));
                {
                    double to_sun = cos(az - sun_az);
                    if (to_sun > 0.0)
                        sky_lum += 0.35 * light * to_sun * to_sun * (1.0 - fabs(slope));
                    sky_lum = clampd(sky_lum * (1.0 - 0.45 * fog), 0.0, 1.0);
                }
                for (double d = 0.6; d < MAX_RAY; d += 0.45) {
                    double wx = a->x + dx * d;
                    double wy = a->y + dy * d;
                    int cx = (int)wx, cy = (int)wy;
                    if (cx < 0 || cy < 0 || cx >= GW || cy >= GH) break;
                    const Cell *cell = &w->cell[idx(cx, cy)];
                    double surface = cell->latent + cell->water * 0.55;
                    if (eye + slope * d > surface) continue;
                    /* --- terrain hit: shade with the surface normal --- */
                    int xl = cx > 0 ? cx - 1 : cx, xr = cx + 1 < GW ? cx + 1 : cx;
                    int yu = cy > 0 ? cy - 1 : cy, yd = cy + 1 < GH ? cy + 1 : cy;
                    double hx = 0.5 * (w->cell[idx(xr, cy)].latent - w->cell[idx(xl, cy)].latent);
                    double hy = 0.5 * (w->cell[idx(cx, yd)].latent - w->cell[idx(cx, yu)].latent);
                    double nx = -hx, ny = -hy, nz = 1.0;
                    double nl = sqrt(nx * nx + ny * ny + nz * nz);
                    double lambert = (nx * sun_x + ny * sun_y + nz * sun_z) / nl;
                    if (lambert < 0.0) lambert = 0.0;
                    double ambient = 0.30 + 0.70 * light;
                    double shade = (0.34 + 0.66 * lambert) * ambient;
                    double albedo;
                    if (cell->water > 0.10) {
                        albedo = 0.30 + 0.34 * clampd(cell->water, 0.0, 1.0);
                        /* glint when the surface faces the star */
                        shade += 0.45 * lambert * lambert;
                    } else {
                        albedo = 0.28 + 0.30 * cell->mineral + 0.20 * cell->hardness +
                                 0.14 * clampd(cell->vapor, 0.0, 1.0);
                        if (cell->latent > w->sea_level) albedo += 0.08;
                    }
                    /* fine grain so the view is never a flat wash */
                    unsigned h = (unsigned)(cx * 73856093u) ^ (unsigned)(cy * 19349663u);
                    h ^= h >> 13;
                    double grain = 0.90 + 0.20 * ((double)(h & 1023u) / 1023.0);
                    double atten = 1.0 / (1.0 + fog * d * 0.30 + 0.05 * d);
                    lum = clampd(albedo * shade * grain * atten, 0.0, 1.0);
                    if (cell->water > 0.10) {
                        /* grazing water mirrors the sky, near water stays dark */
                        double grazing = 1.0 / (1.0 + 7.0 * fabs(slope));
                        double refl = 0.62 * grazing;
                        lum = clampd(lum * (1.0 - refl) + sky_lum * refl, 0.0, 1.0);
                    }
                    depth = 1.0 - clampd(d / MAX_RAY, 0.0, 1.0);
                    hit = 1;
                    for (int o = 0; o < w->norg; o++) {
                        const Organism *og = &w->org[o];
                        if (!og->alive || og->x != cx || og->y != cy) continue;
                        lum = clampd(lum + 0.30 + 0.25 * og->genome[5], 0.0, 1.0);
                        s->organisms_visible++;
                    }
                    break;
                }
                if (!hit) {
                    lum = sky_lum;
                    depth = 0.0;
                }
                s->luminance[r * SENSE_W + c] = lum;
                s->depth[r * SENSE_W + c] = depth;
            }
        }
    }
    /* edges and motion from the luminance grid */
    for (int r = 0; r < SENSE_H; r++) {
        for (int c = 0; c < SENSE_W; c++) {
            int i = r * SENSE_W + c;
            double l = s->luminance[i];
            double gx = 0.0, gy = 0.0;
            if (c + 1 < SENSE_W) gx = s->luminance[i + 1] - l;
            if (r + 1 < SENSE_H) gy = s->luminance[i + SENSE_W] - l;
            s->edges[i] = clampd(sqrt(gx * gx + gy * gy) * 2.5, 0.0, 1.0);
            if (a->have_prev) {
                double m = fabs(l - a->prev_lum[i]);
                s->motion[i] = clampd(m * 3.0, 0.0, 1.0);
            }
            a->prev_lum[i] = l;
        }
    }
    a->have_prev = 1;

    /* -------------------------------------------------------- hearing --- */
    {
        double bands[HEAR_BANDS];
        memset(bands, 0, sizeof bands);
        /* wind: pressure gradient around the avatar */
        int xl = ax > 0 ? ax - 1 : ax, xr = ax + 1 < GW ? ax + 1 : ax;
        int yu = ay > 0 ? ay - 1 : ay, yd = ay + 1 < GH ? ay + 1 : ay;
        double gx = 0.5 * (w->cell[idx(xr, ay)].temp - w->cell[idx(xl, ay)].temp);
        double gy = 0.5 * (w->cell[idx(ax, yd)].temp - w->cell[idx(ax, yu)].temp);
        double wind = sqrt(gx * gx + gy * gy);
        for (int k = 0; k < HEAR_BANDS; k++) {
            double f = (double)k / (HEAR_BANDS - 1);
            bands[k] += wind * (0.55 - 0.30 * f) * (1.0 + 0.5 * here->vapor);
        }
        /* water: broadband hiss that grows near the sea */
        double water_near = 0.0;
        for (int dy2 = -2; dy2 <= 2; dy2++) {
            for (int dx2 = -2; dx2 <= 2; dx2++) {
                int nx = ax + dx2, ny = ay + dy2;
                if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
                water_near += w->cell[idx(nx, ny)].water;
            }
        }
        water_near /= 25.0;
        for (int k = 0; k < HEAR_BANDS; k++) {
            double f = (double)k / (HEAR_BANDS - 1);
            double shape = exp(-pow((f - 0.35) * 3.2, 2.0));
            bands[k] += water_near * shape * 1.4;
        }
        /* rock: resonance of the ground under the avatar */
        double rock = here->hardness;
        for (int k = 0; k < HEAR_BANDS; k++) {
            double f = (double)k / (HEAR_BANDS - 1);
            bands[k] += 0.10 * rock * exp(-pow((f - 0.12) * 4.0, 2.0));
        }
        /* acoustic field from calls (already decaying in the world) */
        double snd = 0.0;
        for (int dy2 = -3; dy2 <= 3; dy2++) {
            for (int dx2 = -3; dx2 <= 3; dx2++) {
                int nx = ax + dx2, ny = ay + dy2;
                if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
                snd += w->sound[idx(nx, ny)];
            }
        }
        for (int k = 0; k < HEAR_BANDS; k++) {
            double f = (double)k / (HEAR_BANDS - 1);
            bands[k] += snd * (0.35 + 0.65 * exp(-pow((f - 0.45) * 2.4, 2.0)));
        }
        /* organism calls: pitch mapped from the caller's voice */
        for (int o = 0; o < w->norg; o++) {
            const Organism *og = &w->org[o];
            if (!og->alive) continue;
            double dxo = og->x - a->x, dyo = og->y - a->y;
            double dist = sqrt(dxo * dxo + dyo * dyo);
            if (dist > 12.0) continue;
            double ang_to = atan2(dyo, dxo) - a->heading;
            while (ang_to > 3.14159265) ang_to -= 6.2831853;
            while (ang_to < -3.14159265) ang_to += 6.2831853;
            double pan = 0.55 + 0.45 * cos(ang_to);
            double amp = 0.30 * og->genome[5] * (0.4 + og->energy) / (1.0 + dist * dist);
            int band = (int)(log2(og->voice_hz / 70.0) * 5.0);
            if (band < 0) band = 0;
            if (band >= HEAR_BANDS) band = HEAR_BANDS - 1;
            bands[band] += amp * pan;
        }
        double total = 0.0;
        for (int k = 0; k < HEAR_BANDS; k++) {
            s->bands[k] = clampd(bands[k], 0.0, 1.0);
            total += s->bands[k];
        }
        if (a->prev_band_sum > 1e-9)
            s->cadence = clampd(fabs(total - a->prev_band_sum) / (1.0 + a->prev_band_sum) * 4.0,
                                0.0, 1.0);
        a->prev_band_sum = total;
        memcpy(a->prev_bands, s->bands, sizeof s->bands);
    }

    /* ---------------------------------------------------------- touch --- */
    {
        double mean = 0.0, sq = 0.0;
        int n = 0;
        for (int dy2 = -1; dy2 <= 1; dy2++) {
            for (int dx2 = -1; dx2 <= 1; dx2++) {
                int nx = ax + dx2, ny = ay + dy2;
                if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
                double h = w->cell[idx(nx, ny)].latent;
                mean += h;
                sq += h * h;
                n++;
            }
        }
        mean /= n;
        double var = sq / n - mean * mean;
        s->roughness = clampd(sqrt(var > 0 ? var : 0.0) * 1.6, 0.0, 1.0);
        s->resistance = clampd(here->hardness * (1.0 + 0.6 * here->water), 0.0, 1.5);
        s->thermal_warmth = clampd(here->temp / 2.0, 0.0, 1.0);
        int xr2 = ax + 1 < GW ? ax + 1 : ax, yd2 = ay + 1 < GH ? ay + 1 : ay;
        double slope = fabs(w->cell[idx(xr2, ay)].latent - here->latent) +
                       fabs(w->cell[idx(ax, yd2)].latent - here->latent);
        s->effort_load = clampd(0.25 * s->resistance + 0.35 * slope + 0.30 * a->carried, 0.0, 1.0);
        s->water_depth = clampd(w->sea_level - here->latent, 0.0, 12.0) + here->water;
        s->body_energy = a->energy;
        s->carried = a->carried;
        s->heading = a->heading;
        s->x = a->x;
        s->y = a->y;
    }
}
