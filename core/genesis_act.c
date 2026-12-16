/* genesis_act.c -- the six ANCHOR_AGENCY action classes, applied to physics.
 *
 * A mind can only ever pick one of:
 *   move | inspect | touch_or_lift | combine_or_use | vocalize | rest
 * and every choice resolves against the same conserved world budget, so the
 * consequences are physical rather than narrative.
 */
#include "genesis.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static inline int idx(int x, int y) { return y * GW + x; }

static double wave_e(const Cell *c) { return c->re * c->re + c->im * c->im; }

int world_act(World *w, const Action *act, char *out, size_t outsz)
{
    if (outsz) out[0] = '\0';
    Avatar *av = &w->avatar;
    int ax = (int)clampd(av->x, 0, GW - 1);
    int ay = (int)clampd(av->y, 0, GH - 1);
    Cell *here = &w->cell[idx(ax, ay)];

    if (strcmp(act->choice, "move") == 0) {
        int dx = (int)(act->a > 0 ? 1 : (act->a < 0 ? -1 : 0));
        int dy = (int)(act->b > 0 ? 1 : (act->b < 0 ? -1 : 0));
        if (dx == 0 && dy == 0) {
            if (outsz) snprintf(out, outsz, "you hold still, gathering yourself");
            return 1;
        }
        int nx = ax + dx, ny = ay + dy;
        if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) {
            if (outsz) snprintf(out, outsz, "the world edge stops you");
            return 0;
        }
        Cell *t = &w->cell[idx(nx, ny)];
        double dh = t->latent - here->latent;
        if (dh > 2.4) {
            if (outsz) snprintf(out, outsz, "the slope is too steep to climb");
            return 0;
        }
        double cost = 0.020 + 0.045 * t->hardness + 0.060 * fabs(dh) + 0.020 * av->carried;
        if (t->water > 0.6) cost += 0.02;
        if (av->energy <= cost + 0.01) {
            if (outsz) snprintf(out, outsz, "too exhausted to move; rest first");
            return 0;
        }
        av->energy -= cost;
        here->temp += 0.5 * cost;
        t->temp += 0.5 * cost;
        av->x = nx;
        av->y = ny;
        av->heading = atan2((double)dy, (double)dx);
        av->moves++;
        if (outsz)
            snprintf(out, outsz, "you step onto %.2f ground, warmth %.2f", t->latent, t->temp);
        return 1;
    }

    if (strcmp(act->choice, "inspect") == 0) {
        av->inspects++;
        int near = 0;
        for (int o = 0; o < w->norg; o++) {
            if (!w->org[o].alive) continue;
            int ddx = w->org[o].x - ax, ddy = w->org[o].y - ay;
            if (ddx * ddx + ddy * ddy <= 9) near++;
        }
        if (outsz)
            snprintf(out, outsz,
                     "ground mineral %.2f hardness %.2f water %.2f warmth %.2f; "
                     "%d organism(s) within reach",
                     here->mineral, here->hardness, here->water, here->temp, near);
        return 1;
    }

    if (strcmp(act->choice, "touch_or_lift") == 0) {
        if (av->carried >= 1.4) {
            if (outsz) snprintf(out, outsz, "your hands are already full");
            return 0;
        }
        double take = 0.28 * here->latent;
        if (take > 0.22) take = 0.22;
        if (take <= 1e-4) {
            if (outsz) snprintf(out, outsz, "nothing solid here to lift");
            return 0;
        }
        here->latent -= take;
        av->carried += take;
        av->carried_hardness = here->hardness;
        av->lifts++;
        if (outsz)
            snprintf(out, outsz, "you lift %.3f of material, hardness %.2f", take,
                     here->hardness);
        return 1;
    }

    if (strcmp(act->choice, "combine_or_use") == 0) {
        av->uses++;
        if (av->carried > 1e-4) {
            /* build: material is re-laid into the ground, releasing some heat */
            double amt = av->carried;
            av->carried = 0.0;
            here->latent += 0.75 * amt;
            here->temp += 0.25 * amt;
            if (outsz) snprintf(out, outsz, "you lay %.3f of material, shaping the ground", amt);
            return 1;
        }
        if (here->water > 0.05) {
            double amt = 0.10 * here->water;
            here->water -= amt;
            here->vapor += 1.3 * amt;
            here->temp -= 0.3 * amt;
            if (outsz) snprintf(out, outsz, "you work the wet ground into a hollow");
            return 1;
        }
        if (here->temp > 0.15) {
            double amt = 0.05 * here->temp;
            here->temp -= amt;
            double W = wave_e(here);
            if (W > 1e-12) {
                double f = sqrt((W + amt) / W);
                here->re *= f;
                here->im *= f;
            } else {
                here->re = sqrt(amt);
            }
            if (outsz) snprintf(out, outsz, "you coax the warmth into a standing wave");
            return 1;
        }
        if (outsz) snprintf(out, outsz, "nothing here combines into anything new");
        return 0;
    }

    if (strcmp(act->choice, "vocalize") == 0) {
        if (av->energy < 0.08) {
            if (outsz) snprintf(out, outsz, "your voice is spent");
            return 0;
        }
        double call = 0.05 * av->energy;
        if (call > 0.12) call = 0.12;
        double deposited = 0.0;
        for (int dy = -2; dy <= 2; dy++) {
            for (int dx = -2; dx <= 2; dx++) {
                int nx = ax + dx, ny = ay + dy;
                if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
                double wgt = 1.0 / (1.0 + dx * dx + dy * dy);
                w->sound[idx(nx, ny)] += call * wgt * 0.25;
                deposited += call * wgt * 0.25;
            }
        }
        if (deposited > av->energy) deposited = av->energy;
        av->energy -= deposited;
        av->vocalizes++;
        if (outsz) snprintf(out, outsz, "you call out across the basin");
        return 1;
    }

    if (strcmp(act->choice, "rest") == 0) {
        av->rests++;
        double gain = 0.02 * here->temp;
        if (gain > 0.05) gain = 0.05;
        if (gain > 0.0) {
            here->temp -= gain;
            av->energy += gain;
        }
        if (here->water > 0.01 && av->energy < 2.0) {
            double g2 = 0.02 * here->water;
            here->water -= g2;
            av->energy += g2;
        }
        if (outsz) snprintf(out, outsz, "you rest, drawing %.3f warmth from the ground", gain);
        return 1;
    }

    if (strcmp(act->choice, "turn") == 0) {
        av->heading += act->a;
        while (av->heading > 6.283185307179586) av->heading -= 6.283185307179586;
        while (av->heading < 0.0) av->heading += 6.283185307179586;
        if (outsz) snprintf(out, outsz, "you turn to face a new bearing");
        return 1;
    }

    if (outsz) snprintf(out, outsz, "unknown action: %s", act->choice);
    return 0;
}
