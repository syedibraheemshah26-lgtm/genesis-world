/* genesis_physics.c -- bottom-up energy -> terrain -> climate simulation.
 *
 * Every quantity below is a reservoir of the same conserved budget:
 *
 *   E = sum(re^2 + im^2)      wave energy
 *     + sum(temp)             thermal energy
 *     + sum(latent)           structural / mineral energy (== terrain height)
 *     + sum(vapor)            atmospheric moisture (latent heat of vaporisation)
 *     + sum(water)            surface water
 *     + sum(sound)            acoustic energy
 *     + biomass + avatar      living and embodied energy
 *
 * Each update is a transfer src->dst with an explicit amount, so nothing is
 * created or destroyed; only the distribution changes. This is what makes the
 * conservation tests meaningful rather than decorative.
 *
 * NOTE: single threaded. Scratch buffers are function-static to keep the
 * resident set flat; the server runs one process per world.
 */
#include "genesis.h"

#include <math.h>
#include <string.h>

#define K_HOP 0.30      /* phase-hopping stiffness            */
#define K_DECOH 0.003   /* wave -> thermal (decoherence)      */
#define K_PUMP 0.006    /* thermal -> wave (resonance pumping)*/
#define K_UPLIFT 0.012  /* thermal gradient -> latent (crust) */
#define K_WEATHER 0.004 /* latent -> thermal (weathering)     */
#ifndef K_MASS
#define K_MASS 0.060
#define CORE_SAT 2.50
#endif
#define K_SED 0.035     /* latent downhill transport          */
#define K_WATER 0.250   /* surface water flow                 */
#define LATENT 0.30     /* latent heat of vaporisation        */
#ifndef K_ATTR
#define K_ATTR 0.60
#endif     /* attraction migration strength      */
#define K_PHASE 0.05    /* Kuramoto phase attraction          */
#define K_LITHO 0.0060  /* wave -> latent (lithification)      */
#define SUN_FLUX 0.0026 /* stellar input per cell per epoch    */
#define RAD_K 0.0016    /* grey-body radiative loss coefficient*/
#define AVATAR_METAB 0.00005

static inline int idx(int x, int y) { return y * GW + x; }

static inline void move_energy(double *src, double *dst, double amt)
{
    if (amt <= 0.0 || *src <= 0.0) return;
    if (amt > *src) amt = *src;
    *src -= amt;
    *dst += amt;
}

/* Move wave energy between two cells while keeping each amplitude's phase. */
static void move_wave(Cell *a, Cell *b, double amt)
{
    double wa = a->re * a->re + a->im * a->im;
    double wb = b->re * b->re + b->im * b->im;
    if (wa <= 1e-300 || amt <= 0.0) return;
    if (amt > wa) amt = wa;
    double fa = sqrt((wa - amt) / wa);
    a->re *= fa;
    a->im *= fa;
    if (wb > 1e-300) {
        double fb = sqrt((wb + amt) / wb);
        b->re *= fb;
        b->im *= fb;
    } else {
        b->re = sqrt(amt);
        b->im = 0.0;
    }
}

/* Rotate two amplitudes by +a and -a with a single normalisation. */
static inline void rotate_pair(Cell *p, Cell *q, double a)
{
    double n = 1.0 / sqrt(1.0 + a * a);
    double cs = n, sn = a * n;
    double re = p->re, im = p->im;
    p->re = re * cs - im * sn;
    p->im = re * sn + im * cs;
    re = q->re;
    im = q->im;
    q->re = re * cs + im * sn;
    q->im = -re * sn + im * cs;
}

/* Rotate a cell's complex amplitude by tan(angle) = t (norm preserving). */
static inline void rotate_cell(Cell *c, double t)
{
    double n = 1.0 / sqrt(1.0 + t * t);
    double cs = n, sn = t * n;
    double re = c->re, im = c->im;
    c->re = re * cs - im * sn;
    c->im = re * sn + im * cs;
}

static inline double wave_energy(const Cell *c) { return c->re * c->re + c->im * c->im; }

/* ---- separable box blur, radius r, used for the long-range potential ---- */
static void box_blur(const double *in, double *out, int r)
{
    static double tmp[NCELL];
    double norm = 1.0 / (double)(2 * r + 1);
    for (int y = 0; y < GH; y++) {
        const double *row = in + y * GW;
        double *dst = tmp + y * GW;
        for (int x = 0; x < r; x++) {
            double s = 0.0;
            for (int d = -r; d <= r; d++) {
                int xx = x + d;
                if (xx < 0) xx = 0;
                if (xx >= GW) xx = GW - 1;
                s += row[xx];
            }
            dst[x] = s * norm;
        }
        for (int x = r; x < GW - r; x++) {
            double s = 0.0;
            for (int d = -r; d <= r; d++) s += row[x + d];
            dst[x] = s * norm;
        }
        for (int x = GW - r; x < GW; x++) {
            double s = 0.0;
            for (int d = -r; d <= r; d++) {
                int xx = x + d;
                if (xx < 0) xx = 0;
                if (xx >= GW) xx = GW - 1;
                s += row[xx];
            }
            dst[x] = s * norm;
        }
    }
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            double s = 0.0;
            int yy;
            for (int d = -r; d <= r; d++) {
                yy = y + d;
                if (yy < 0) yy = 0;
                if (yy >= GH) yy = GH - 1;
                s += tmp[yy * GW + x];
            }
            out[y * GW + x] = s * norm;
        }
    }
}

static void smooth(const double *in, double *out, int passes)
{
    static double a[NCELL], b[NCELL];
    if (passes <= 0) {
        memcpy(out, in, sizeof a);
        return;
    }
    box_blur(in, a, 2);
    for (int p = 1; p < passes; p++) {
        box_blur(a, b, 2);
        memcpy(a, b, sizeof a);
    }
    memcpy(out, a, sizeof a);
}

/* ---------------------------------------------------------------- climate */
/* A star heats the surface, the surface radiates to space. Both exchanges are
 * booked into e_in / e_out so the internal budget stays exactly closed. */
static void step_climate(World *w)
{
    double din = 0.0, dout = 0.0;
    double day = 0.4 + 0.6 * (0.5 + 0.5 * sin(w->sun_phase));
    for (int y = 0; y < GH; y++) {
        double lat = fabs((double)y / (GH - 1) * 2.0 - 1.0);
        double flux = SUN_FLUX * (1.0 - 0.70 * lat) * day;
        for (int x = 0; x < GW; x++) {
            Cell *c = &w->cell[idx(x, y)];
            c->temp += flux;
            din += flux;
            double loss = RAD_K * c->temp * c->temp * c->temp;
            if (loss > 0.5 * c->temp) loss = 0.5 * c->temp;
            c->temp -= loss;
            dout += loss;
        }
    }
    world_exchange(w, din, dout);
}

/* ---------------------------------------------------------------- thermal */
static void step_thermal(World *w)
{
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            int i = idx(x, y);
            Cell *ci = &w->cell[i];
            if (x + 1 < GW) {
                Cell *cj = &w->cell[idx(x + 1, y)];
                double k = 0.16 * (0.4 + ci->hardness) * (0.4 + cj->hardness) *
                           (1.0 + 0.4 * (ci->water + cj->water));
                double d = k * (ci->temp - cj->temp) * 0.5;
                if (d > 0.0) move_energy(&ci->temp, &cj->temp, d);
                else move_energy(&cj->temp, &ci->temp, -d);
            }
            if (y + 1 < GH) {
                Cell *cj = &w->cell[idx(x, y + 1)];
                double k = 0.16 * (0.4 + ci->hardness) * (0.4 + cj->hardness) *
                           (1.0 + 0.4 * (ci->water + cj->water));
                double d = k * (ci->temp - cj->temp) * 0.5;
                if (d > 0.0) move_energy(&ci->temp, &cj->temp, d);
                else move_energy(&cj->temp, &ci->temp, -d);
            }
        }
    }
}

/* ------------------------------------------------- atmosphere / hydrology */
static void step_atmosphere(World *w)
{
    static double ux[NCELL], uy[NCELL], p[NCELL];
    const double rot = 0.45 * sin(w->sun_phase);
    for (int i = 0; i < NCELL; i++) p[i] = w->cell[i].temp + 0.5 * w->cell[i].vapor;
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            int i = idx(x, y);
            int xl = x > 0 ? x - 1 : x, xr = x + 1 < GW ? x + 1 : x;
            int yu = y > 0 ? y - 1 : y, yd = y + 1 < GH ? y + 1 : y;
            double gx = 0.5 * (p[idx(xr, y)] - p[idx(xl, y)]);
            double gy = 0.5 * (p[idx(x, yd)] - p[idx(x, yu)]);
            ux[i] = -0.55 * gx - rot * gy;
            uy[i] = -0.55 * gy + rot * gx;
        }
    }
    /* conservative upwind transport of vapour */
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            int i = idx(x, y);
            if (x + 1 < GW) {
                int j = idx(x + 1, y);
                double u = 0.5 * (ux[i] + ux[j]);
                double amt;
                if (u > 0.0) amt = u * w->cell[i].vapor;
                else amt = -u * w->cell[j].vapor;
                amt *= 0.5;
                if (amt > 0.4 * w->cell[i].vapor) amt = 0.4 * w->cell[i].vapor;
                if (amt > 0.4 * w->cell[j].vapor) amt = 0.4 * w->cell[j].vapor;
                if (u > 0.0) move_energy(&w->cell[i].vapor, &w->cell[j].vapor, amt);
                else move_energy(&w->cell[j].vapor, &w->cell[i].vapor, amt);
            }
            if (y + 1 < GH) {
                int j = idx(x, y + 1);
                double u = 0.5 * (uy[i] + uy[j]);
                double amt;
                if (u > 0.0) amt = u * w->cell[i].vapor;
                else amt = -u * w->cell[j].vapor;
                amt *= 0.5;
                if (amt > 0.4 * w->cell[i].vapor) amt = 0.4 * w->cell[i].vapor;
                if (amt > 0.4 * w->cell[j].vapor) amt = 0.4 * w->cell[j].vapor;
                if (u > 0.0) move_energy(&w->cell[i].vapor, &w->cell[j].vapor, amt);
                else move_energy(&w->cell[j].vapor, &w->cell[i].vapor, amt);
            }
        }
    }
    /* condensation (rain, releases latent heat) and evaporation (consumes it) */
    for (int i = 0; i < NCELL; i++) {
        Cell *c = &w->cell[i];
        double sat = 0.14 + 0.14 * c->temp;
        /* condensation and evaporation are exact inverses: condensing one unit
           of liquid releases LATENT of heat, evaporating one unit absorbs it,
           so a full hydrological cycle neither creates nor destroys water */
        if (c->vapor > sat) {
            double cd = 0.35 * (c->vapor - sat) / (1.0 + LATENT);
            if (cd > c->vapor / (1.0 + LATENT)) cd = c->vapor / (1.0 + LATENT);
            c->vapor -= (1.0 + LATENT) * cd;
            c->water += cd;
            c->temp += LATENT * cd;
        }
        if (c->water > 0.02 && c->temp > 0.05) {
            double ev = 0.020 * c->water / (1.0 + sat);
            if (ev > 0.15 * c->water) ev = 0.15 * c->water;
            if (ev > 0.15 * c->temp / LATENT) ev = 0.15 * c->temp / LATENT;
            c->water -= ev;
            c->temp -= LATENT * ev;
            c->vapor += (1.0 + LATENT) * ev;
        }
    }
}

/* ------------------------------------------------------------------- wave */
static void step_wave(World *w)
{
    static double rho[NCELL], phi[NCELL], bre[NCELL], bim[NCELL], brho[NCELL];
    for (int i = 0; i < NCELL; i++) rho[i] = wave_energy(&w->cell[i]);

    /* long range potential: heavily blurred energy density */
    smooth(rho, phi, 2);
    {
        static double re0[NCELL], im0[NCELL];
        for (int i = 0; i < NCELL; i++) {
            re0[i] = w->cell[i].re;
            im0[i] = w->cell[i].im;
        }
        smooth(re0, bre, 1);
        smooth(im0, bim, 1);
        memcpy(brho, phi, sizeof brho);
    }

    const double attr = w->params.attraction_coupling;
    double phi_sum = 0.0;
    for (int i = 0; i < NCELL; i++) phi_sum += phi[i];
    const double phi_inv = phi_sum > 1e-12 ? (double)NCELL / phi_sum : 0.0;

    /* (1) gravitational migration: wave energy drifts up the potential */
    if (attr > 1e-6) {
        for (int y = 0; y < GH; y++) {
            for (int x = 0; x < GW; x++) {
                int i = idx(x, y);
                for (int k = 0; k < 2; k++) {
                    int j = (k == 0) ? (x + 1 < GW ? idx(x + 1, y) : -1)
                                     : (y + 1 < GH ? idx(x, y + 1) : -1);
                    if (j < 0) continue;
                    double dphi = phi[i] - phi[j];
                    if (fabs(dphi) < 1e-12) continue;
                    int donor = dphi > 0.0 ? j : i;
                    int recv = dphi > 0.0 ? i : j;
                    double wd = rho[donor];
                    if (wd <= 1e-12) continue;
                    /* relative potential contrast: this is the positive
                       feedback that condenses wave energy into cores */
                    double amt = attr * K_ATTR * fabs(dphi) * phi_inv * wd;
                    if (amt > 0.35 * wd) amt = 0.35 * wd;
                    move_wave(&w->cell[donor], &w->cell[recv], amt);
                    rho[donor] -= amt;
                    rho[recv] += amt;
                }
            }
        }
    }

    /* (2) phase attraction (Kuramoto locking) between neighbours */
    if (attr > 1e-6) {
        for (int y = 0; y < GH; y++) {
            for (int x = 0; x < GW; x++) {
                int i = idx(x, y);
                for (int k = 0; k < 2; k++) {
                    int j = (k == 0) ? (x + 1 < GW ? idx(x + 1, y) : -1)
                                     : (y + 1 < GH ? idx(x, y + 1) : -1);
                    if (j < 0) continue;
                    double wi = wave_energy(&w->cell[i]), wj = wave_energy(&w->cell[j]);
                    if (wi < 1e-12 || wj < 1e-12) continue;
                    /* sin(delta) up to the amplitude similarity factor */
                    double sdelta = 2.0 * (w->cell[i].im * w->cell[j].re -
                                           w->cell[i].re * w->cell[j].im) /
                                    (wi + wj + 1e-12);
                    double pij = 0.5 * (phi[i] + phi[j]);
                    double a = attr * K_PHASE * sdelta * (0.35 + pij);
                    rotate_pair(&w->cell[i], &w->cell[j], a);
                }
            }
        }
    }

    /* (3) resonance hopping: norm preserving two-site rotations */
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            int i = idx(x, y);
            int parity = ((x + y) & 1) ? -1 : 1;
            for (int k = 0; k < 2; k++) {
                int j = (k == 0) ? (x + 1 < GW ? idx(x + 1, y) : -1)
                                 : (y + 1 < GH ? idx(x, y + 1) : -1);
                if (j < 0) continue;
                double pij = 0.5 * (phi[i] + phi[j]);
                double t = parity * K_HOP * (1.0 + 2.0 * pij);
                double n = 1.0 / sqrt(1.0 + t * t);
                double cs = n, sn = t * n;
                double re_i = w->cell[i].re, re_j = w->cell[j].re;
                w->cell[i].re = cs * re_i + sn * re_j;
                w->cell[j].re = -sn * re_i + cs * re_j;
                double im_i = w->cell[i].im, im_j = w->cell[j].im;
                w->cell[i].im = cs * im_i - sn * im_j;
                w->cell[j].im = sn * im_i + cs * im_j;
            }
        }
    }

    /* (4) decoherence to heat, and resonance pumping from heat back to wave */
    for (int i = 0; i < NCELL; i++) {
        Cell *c = &w->cell[i];
        double W = wave_energy(c);
        double coh = 0.0;
        if (brho[i] > 1e-12) {
            coh = (bre[i] * bre[i] + bim[i] * bim[i]) / brho[i];
            if (coh > 1.0) coh = 1.0;
        }
        if (W > 1e-12) {
            double frac = K_DECOH * (1.0 - coh) * W / (1.0 + W);
            if (frac > 0.25) frac = 0.25;
            if (frac > 0.0) {
                double f = sqrt(1.0 - frac);
                c->re *= f;
                c->im *= f;
                c->temp += frac * W;
            }
        }
        W = wave_energy(c); /* the decoherence step just changed the amplitude */
        if (W > 1e-12) {
            double dep = K_LITHO * (0.25 + coh) * W;
            if (dep > 0.25 * W) dep = 0.25 * W;
            double f = sqrt((W - dep) / W);
            c->re *= f;
            c->im *= f;
            c->latent += dep;
        }
        if (c->temp > 0.0 && coh > 0.35) {
            double pump = K_PUMP * coh * coh * c->temp;
            if (pump > 0.10 * c->temp) pump = 0.10 * c->temp;
            c->temp -= pump;
            double W2 = wave_energy(c);
            if (W2 > 1e-12) {
                double f = sqrt((W2 + pump) / W2);
                c->re *= f;
                c->im *= f;
            } else {
                c->re = sqrt(pump);
                c->im = 0.0;
            }
        }
    }
}

/* ------------------------------------------------------------------ crust */
static void step_crust(World *w)
{
    /* thermal gradient drives uplift: hot rock rises, cold rock subsides */
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            int i = idx(x, y);
            Cell *c = &w->cell[i];
            int xl = x > 0 ? x - 1 : x, xr = x + 1 < GW ? x + 1 : x;
            int yu = y > 0 ? y - 1 : y, yd = y + 1 < GH ? y + 1 : y;
            double gx = 0.5 * (w->cell[idx(xr, y)].temp - w->cell[idx(xl, y)].temp);
            double gy = 0.5 * (w->cell[idx(x, yd)].temp - w->cell[idx(x, yu)].temp);
            double g = sqrt(gx * gx + gy * gy);
            if (c->temp > 0.0) {
                double up = K_UPLIFT * g * c->temp;
                if (up > 0.10 * c->temp) up = 0.10 * c->temp;
                move_energy(&c->temp, &c->latent, up);
            }
            if (c->latent > 0.0) {
                double weath = K_WEATHER * c->latent * (1.0 + 0.35 * c->latent) *
                               (0.15 + c->water);
                if (weath > 0.05 * c->latent) weath = 0.05 * c->latent;
                move_energy(&c->latent, &c->temp, weath);
            }
        }
    }
    /* gravitational clustering of matter: where the potential is deep, mass
       is pulled in. This is what turns a rippled crust into a handful of
       dense planetary cores separated by ocean basins. With attraction 0 the
       loop is skipped entirely and terrain keeps only its interference
       structure. */
    const double attr = w->params.attraction_coupling;
    if (attr > 1e-6) {
        static double lat[NCELL], pot[NCELL];
        double lsum = 0.0;
        for (int i = 0; i < NCELL; i++) { lat[i] = w->cell[i].latent; lsum += lat[i]; }
        smooth(lat, pot, 2);
        const double pot_inv = lsum > 1e-12 ? (double)NCELL / lsum : 0.0;
        const double bedrock = 0.10 * lsum / NCELL;
        for (int y = 0; y < GH; y++) {
            for (int x = 0; x < GW; x++) {
                int i = idx(x, y);
                for (int k = 0; k < 2; k++) {
                    int j = (k == 0) ? (x + 1 < GW ? idx(x + 1, y) : -1)
                                     : (y + 1 < GH ? idx(x, y + 1) : -1);
                    if (j < 0) continue;
                    double d = pot[i] - pot[j];
                    if (fabs(d) < 1e-12) continue;
                    int donor = d > 0.0 ? j : i;
                    int recv = d > 0.0 ? i : j;
                    /* only material above the lithosphere floor is mobile, so
                       the plains keep their texture instead of collapsing to
                       a single flat value */
                    double mobile = w->cell[donor].latent - bedrock;
                    if (mobile <= 1e-12) continue;
                    double md = mobile;
                    double amt = attr * K_MASS * fabs(d) * pot_inv * md;
                    /* isostatic saturation: a core that is already dense stops
                       accreting, so the planet settles instead of collapsing */
                    amt /= 1.0 + md / CORE_SAT;
                    if (amt > 0.35 * md) amt = 0.35 * md;
                    move_energy(&w->cell[donor].latent, &w->cell[recv].latent, amt);
                }
            }
        }
    }

    /* sediment transport: material slides downhill (conservative) */
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            int i = idx(x, y);
            for (int k = 0; k < 2; k++) {
                int j = (k == 0) ? (x + 1 < GW ? idx(x + 1, y) : -1)
                                 : (y + 1 < GH ? idx(x, y + 1) : -1);
                if (j < 0) continue;
                double d = w->cell[i].latent - w->cell[j].latent;
                if (fabs(d) < 1e-12) continue;
                int donor = d > 0.0 ? i : j;
                int recv = d > 0.0 ? j : i;
                double amt = K_SED * fabs(d);
                if (amt > 0.25 * w->cell[donor].latent) amt = 0.25 * w->cell[donor].latent;
                move_energy(&w->cell[donor].latent, &w->cell[recv].latent, amt);
            }
        }
    }
}

/* ------------------------------------------------------------ surface water */
static void step_water(World *w)
{
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            int i = idx(x, y);
            for (int k = 0; k < 2; k++) {
                int j = (k == 0) ? (x + 1 < GW ? idx(x + 1, y) : -1)
                                 : (y + 1 < GH ? idx(x, y + 1) : -1);
                if (j < 0) continue;
                double hi = w->cell[i].latent + w->cell[i].water;
                double hj = w->cell[j].latent + w->cell[j].water;
                double d = hi - hj;
                if (fabs(d) < 1e-12) continue;
                int donor = d > 0.0 ? i : j;
                int recv = d > 0.0 ? j : i;
                double amt = K_WATER * fabs(d);
                if (amt > 0.30 * w->cell[donor].water)
                    amt = 0.30 * w->cell[donor].water;
                move_energy(&w->cell[donor].water, &w->cell[recv].water, amt);
            }
        }
    }
}

/* ------------------------------------------------------------------ sound */
static void step_sound(World *w)
{
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            int i = idx(x, y);
            for (int k = 0; k < 2; k++) {
                int j = (k == 0) ? (x + 1 < GW ? idx(x + 1, y) : -1)
                                 : (y + 1 < GH ? idx(x, y + 1) : -1);
                if (j < 0) continue;
                double d = 0.30 * (w->sound[i] - w->sound[j]) * 0.5;
                if (d > 0.0) move_energy(&w->sound[i], &w->sound[j], d);
                else move_energy(&w->sound[j], &w->sound[i], -d);
            }
        }
    }
    for (int i = 0; i < NCELL; i++) {
        double dec = 0.18 * w->sound[i];
        if (dec > 0.0) move_energy(&w->sound[i], &w->cell[i].temp, dec);
    }
}

static void avatar_passive(World *w)
{
    Avatar *a = &w->avatar;
    if (a->energy <= 0.0) return;
    int x = (int)clampd(a->x, 0, GW - 1), y = (int)clampd(a->y, 0, GH - 1);
    move_energy(&a->energy, &w->cell[idx(x, y)].temp, AVATAR_METAB);
}

/* --------------------------------------------------------------- lifecycle */
void world_metrics(World *w)
{
    double ew = 0, et = 0, el = 0, ev = 0, ewa = 0, es = 0, eb = 0;
    for (int i = 0; i < NCELL; i++) {
        Cell *c = &w->cell[i];
        ew += wave_energy(c);
        et += c->temp;
        el += c->latent;
        ev += c->vapor;
        ewa += c->water;
        es += w->sound[i];
        /* material properties follow from the energy history of the cell */
        double min_ = c->latent / (c->latent + 1.0);
        c->mineral = min_;
        double soft = 0.35 * c->water / (c->water + 0.5);
        c->hardness = clampd(0.12 + 0.85 * min_ * (1.0 - soft), 0.0, 1.2);
    }
    for (int i = 0; i < w->norg; i++)
        if (w->org[i].alive) eb += w->org[i].energy;
    w->e_wave = ew;
    w->e_thermal = et;
    w->e_latent = el;
    w->e_vapor = ev;
    w->e_water = ewa;
    w->e_sound = es;
    w->e_bio = eb;
    w->e_avatar = w->avatar.energy + w->avatar.carried;
    w->e_total = ew + et + el + ev + ewa + es + eb + w->e_avatar;

    /* sea level: 45th percentile of terrain height */
    {
        int bins = 128;
        int hist[128];
        double lo = 1e300, hi = -1e300;
        for (int i = 0; i < NCELL; i++) {
            double h = w->cell[i].latent;
            if (h < lo) lo = h;
            if (h > hi) hi = h;
        }
        if (hi - lo < 1e-9) {
            w->sea_level = lo;
        } else {
            memset(hist, 0, sizeof hist);
            double sc = (double)(bins - 1) / (hi - lo);
            for (int i = 0; i < NCELL; i++) {
                int b = (int)((w->cell[i].latent - lo) * sc);
                if (b < 0) b = 0;
                if (b >= bins) b = bins - 1;
                hist[b]++;
            }
            int target = (int)(0.45 * NCELL), acc = 0, b = 0;
            for (; b < bins; b++) {
                acc += hist[b];
                if (acc >= target) break;
            }
            w->sea_level = lo + ((double)b + 0.5) / sc;
        }
    }
}

double world_total_energy(const World *w)
{
    double e = 0;
    for (int i = 0; i < NCELL; i++) {
        const Cell *c = &w->cell[i];
        e += wave_energy(c) + c->temp + c->latent + c->vapor + c->water + w->sound[i];
    }
    for (int i = 0; i < w->norg; i++)
        if (w->org[i].alive) e += w->org[i].energy;
    e += w->avatar.energy + w->avatar.carried;
    return e;
}

void world_exchange(World *w, double in, double out)
{
    /* Kahan summation keeps the running external budget exact to ~1 ulp */
    double y = in - w->e_in_c;
    double t = w->e_in + y;
    w->e_in_c = (t - w->e_in) - y;
    w->e_in = t;
    y = out - w->e_out_c;
    t = w->e_out + y;
    w->e_out_c = (t - w->e_out) - y;
    w->e_out = t;
}

double world_budget_error(const World *w)
{
    if (w->e0 <= 0.0) return 0.0;
    return (world_total_energy(w) - w->e0 - w->e_in + w->e_out) / w->e0;
}

/* ------------------------------------------------------------------- hatch */
void world_hatch(World *w)
{
    const SeedParams p = w->params;
    memset(w->cell, 0, sizeof w->cell);
    memset(w->sound, 0, sizeof w->sound);
    memset(w->org, 0, sizeof w->org);
    w->norg = 0;
    w->next_org_id = 1;
    w->epoch = 0;
    w->sun_phase = 0.0;

    /* primordial field: a superposition of plane waves A*e^(i(k.x+phi)) */
    int K = 6 + (int)(p.frequency_diversity * 22.0);
    if (K > 32) K = 32;
    double ka[32], kx[32], ky[32], kph[32];
    for (int k = 0; k < K; k++) {
        double dir = rng_range(&w->rng, 0.0, 6.283185307179586);
        double mag = 0.18 + p.frequency_diversity * rng_range(&w->rng, 0.1, 1.9);
        kx[k] = mag * cos(dir);
        ky[k] = mag * sin(dir);
        kph[k] = rng_range(&w->rng, 0.0, 6.283185307179586);
        ka[k] = 1.0 / (1.0 + 0.22 * k);
    }
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            double re = 0, im = 0;
            for (int k = 0; k < K; k++) {
                double ph = kx[k] * x + ky[k] * y + kph[k];
                re += ka[k] * cos(ph);
                im += ka[k] * sin(ph);
            }
            Cell *c = &w->cell[idx(x, y)];
            c->re = re;
            c->im = im;
        }
    }
    /* normalise the field to the requested primordial energy density */
    {
        double sum = 0;
        for (int i = 0; i < NCELL; i++) sum += wave_energy(&w->cell[i]);
        double sc = sum > 1e-12 ? sqrt(p.energy_density * NCELL / sum) : 0.0;
        for (int i = 0; i < NCELL; i++) {
            w->cell[i].re *= sc;
            w->cell[i].im *= sc;
        }
    }
    /* primordial heat: hot equator, cold poles, plus primordial noise */
    for (int y = 0; y < GH; y++) {
        for (int x = 0; x < GW; x++) {
            Cell *c = &w->cell[idx(x, y)];
            double lat = fabs((double)y / (GH - 1) * 2.0 - 1.0);
            double base = p.energy_density * (0.9 + 0.9 * (1.0 - lat) * p.thermal_gradient);
            c->temp = base * (0.85 + 0.3 * rng_double(&w->rng));
            c->latent = 0.03 * p.energy_density * rng_double(&w->rng);
            c->vapor = 0.08 * p.energy_density;
            c->water = 0.55 * p.energy_density;
        }
    }
    w->avatar.x = GW * 0.5;
    w->avatar.y = GH * 0.5;
    w->avatar.heading = 0.0;
    w->avatar.energy = 4.0;
    w->avatar.carried = 0.0;
    w->avatar.carried_hardness = 0.0;
    w->avatar.have_prev = 0;
    w->avatar.moves = w->avatar.inspects = w->avatar.lifts = 0;
    w->avatar.uses = w->avatar.vocalizes = w->avatar.rests = 0;
    memset(w->avatar.prev_lum, 0, sizeof w->avatar.prev_lum);

    world_metrics(w);
    w->e0 = w->e_total;
}

int world_create(World *w, uint32_t seed, int preset, const SeedParams *p)
{
    memset(w, 0, sizeof *w);
    w->version = WORLD_VERSION;
    w->seed = seed;
    w->rng = (uint64_t)seed * 0x9E3779B97F4A7C15ULL + 0x2545F4914F6CDD1DULL;
    if (w->rng == 0) w->rng = 0x123456789ABCDEFULL;
    w->preset = preset;
    if (p) {
        w->params = *p;
    } else {
        w->params.energy_density = 1.0;
        w->params.frequency_diversity = 0.55;
        w->params.attraction_coupling = (preset == PRESET_PURE_WAVE) ? 0.0 : 0.75;
        w->params.thermal_gradient = 0.6;
    }
    if (preset == PRESET_PURE_WAVE) w->params.attraction_coupling = 0.0;
    world_hatch(w);
    return 0;
}

void world_step(World *w)
{
    w->epoch++;
    w->sun_phase += 0.015;
    if (w->sun_phase > 6.283185307179586) w->sun_phase -= 6.283185307179586;
    step_climate(w);
    step_thermal(w);
    step_atmosphere(w);
    step_wave(w);
    step_crust(w);
    step_water(w);
    step_sound(w);
    life_step(w);
    avatar_passive(w);
    world_metrics(w);
}

void world_evolve(World *w, uint64_t epochs)
{
    for (uint64_t i = 0; i < epochs; i++) world_step(w);
}
