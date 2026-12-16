/* genesis_io.c -- world persistence and JSON projection. */
#include "genesis.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ JSON writer */
void json_init(Json *j, char *buf, size_t cap)
{
    j->buf = buf;
    j->cap = cap;
    j->len = 0;
    j->truncated = 0;
    if (cap) buf[0] = '\0';
}

static void jput(Json *j, const char *s, size_t n)
{
    if (j->len + n + 1 > j->cap) {
        j->truncated = 1;
        return;
    }
    memcpy(j->buf + j->len, s, n);
    j->len += n;
    j->buf[j->len] = '\0';
}

void json_raw(Json *j, const char *s) { jput(j, s, strlen(s)); }

void json_str(Json *j, const char *s)
{
    jput(j, "\"", 1);
    for (const char *p = s; *p; p++) {
        char esc[8];
        switch (*p) {
        case '"': jput(j, "\\\"", 2); break;
        case '\\': jput(j, "\\\\", 2); break;
        case '\n': jput(j, "\\n", 2); break;
        case '\r': jput(j, "\\r", 2); break;
        case '\t': jput(j, "\\t", 2); break;
        default:
            if ((unsigned char)*p < 0x20) {
                snprintf(esc, sizeof esc, "\\u%04x", (unsigned char)*p);
                jput(j, esc, 6);
            } else {
                jput(j, p, 1);
            }
        }
    }
    jput(j, "\"", 1);
}

void json_num(Json *j, double v)
{
    char b[40];
    if (!isfinite(v)) v = 0.0;
    snprintf(b, sizeof b, "%.6g", v);
    jput(j, b, strlen(b));
}

void json_int(Json *j, long long v)
{
    char b[32];
    snprintf(b, sizeof b, "%lld", v);
    jput(j, b, strlen(b));
}

void json_key(Json *j, const char *k)
{
    json_str(j, k);
    jput(j, ":", 1);
}

static void jarr(Json *j, const double *a, int n)
{
    jput(j, "[", 1);
    for (int i = 0; i < n; i++) {
        if (i) jput(j, ",", 1);
        json_num(j, a[i]);
    }
    jput(j, "]", 1);
}

/* ------------------------------------------------------------ persistence */
static int wr(FILE *f, const void *p, size_t n) { return fwrite(p, n, 1, f) == 1; }
static int rd(FILE *f, void *p, size_t n) { return fread(p, n, 1, f) == 1; }

int world_save(const World *w, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int ok = 1;
    ok &= wr(f, WORLD_MAGIC, 4);
    ok &= wr(f, &w->version, sizeof w->version);
    ok &= wr(f, &w->seed, sizeof w->seed);
    ok &= wr(f, &w->preset, sizeof w->preset);
    ok &= wr(f, &w->params, sizeof w->params);
    ok &= wr(f, &w->epoch, sizeof w->epoch);
    ok &= wr(f, &w->sun_phase, sizeof w->sun_phase);
    ok &= wr(f, &w->sea_level, sizeof w->sea_level);
    ok &= wr(f, &w->e0, sizeof w->e0);
    ok &= wr(f, &w->e_in, sizeof w->e_in);
    ok &= wr(f, &w->e_out, sizeof w->e_out);
    ok &= wr(f, &w->rng, sizeof w->rng);
    ok &= wr(f, &w->norg, sizeof w->norg);
    ok &= wr(f, &w->next_org_id, sizeof w->next_org_id);
    ok &= wr(f, w->cell, sizeof w->cell);
    ok &= wr(f, w->sound, sizeof w->sound);
    for (int i = 0; i < MAX_ORGS; i++) {
        const Organism *o = &w->org[i];
        ok &= wr(f, &o->alive, sizeof o->alive);
        ok &= wr(f, &o->id, sizeof o->id);
        ok &= wr(f, &o->parent, sizeof o->parent);
        ok &= wr(f, &o->x, sizeof o->x);
        ok &= wr(f, &o->y, sizeof o->y);
        ok &= wr(f, &o->energy, sizeof o->energy);
        ok &= wr(f, &o->age, sizeof o->age);
        ok &= wr(f, &o->lifespan, sizeof o->lifespan);
        ok &= wr(f, &o->damage, sizeof o->damage);
        ok &= wr(f, o->genome, sizeof o->genome);
        ok &= wr(f, &o->voice_hz, sizeof o->voice_hz);
        ok &= wr(f, &o->calls, sizeof o->calls);
    }
    const Avatar *a = &w->avatar;
    ok &= wr(f, &a->x, sizeof a->x);
    ok &= wr(f, &a->y, sizeof a->y);
    ok &= wr(f, &a->heading, sizeof a->heading);
    ok &= wr(f, &a->energy, sizeof a->energy);
    ok &= wr(f, &a->carried, sizeof a->carried);
    ok &= wr(f, &a->carried_hardness, sizeof a->carried_hardness);
    ok &= wr(f, a->prev_lum, sizeof a->prev_lum);
    ok &= wr(f, a->prev_bands, sizeof a->prev_bands);
    ok &= wr(f, &a->prev_band_sum, sizeof a->prev_band_sum);
    ok &= wr(f, &a->have_prev, sizeof a->have_prev);
    ok &= wr(f, &a->moves, sizeof a->moves);
    ok &= wr(f, &a->inspects, sizeof a->inspects);
    ok &= wr(f, &a->lifts, sizeof a->lifts);
    ok &= wr(f, &a->uses, sizeof a->uses);
    ok &= wr(f, &a->vocalizes, sizeof a->vocalizes);
    ok &= wr(f, &a->rests, sizeof a->rests);
    if (fclose(f) != 0) return -1;
    return ok ? 0 : -1;
}

int world_load(World *w, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    char magic[4];
    int ok = 1;
    ok &= rd(f, magic, 4);
    if (!ok || memcmp(magic, WORLD_MAGIC, 4) != 0) {
        fclose(f);
        return -2;
    }
    memset(w, 0, sizeof *w);
    ok &= rd(f, &w->version, sizeof w->version);
    if (w->version != WORLD_VERSION) {
        fclose(f);
        return -3;
    }
    ok &= rd(f, &w->seed, sizeof w->seed);
    ok &= rd(f, &w->preset, sizeof w->preset);
    ok &= rd(f, &w->params, sizeof w->params);
    ok &= rd(f, &w->epoch, sizeof w->epoch);
    ok &= rd(f, &w->sun_phase, sizeof w->sun_phase);
    ok &= rd(f, &w->sea_level, sizeof w->sea_level);
    ok &= rd(f, &w->e0, sizeof w->e0);
    ok &= rd(f, &w->e_in, sizeof w->e_in);
    ok &= rd(f, &w->e_out, sizeof w->e_out);
    ok &= rd(f, &w->rng, sizeof w->rng);
    ok &= rd(f, &w->norg, sizeof w->norg);
    ok &= rd(f, &w->next_org_id, sizeof w->next_org_id);
    ok &= rd(f, w->cell, sizeof w->cell);
    ok &= rd(f, w->sound, sizeof w->sound);
    for (int i = 0; i < MAX_ORGS; i++) {
        Organism *o = &w->org[i];
        ok &= rd(f, &o->alive, sizeof o->alive);
        ok &= rd(f, &o->id, sizeof o->id);
        ok &= rd(f, &o->parent, sizeof o->parent);
        ok &= rd(f, &o->x, sizeof o->x);
        ok &= rd(f, &o->y, sizeof o->y);
        ok &= rd(f, &o->energy, sizeof o->energy);
        ok &= rd(f, &o->age, sizeof o->age);
        ok &= rd(f, &o->lifespan, sizeof o->lifespan);
        ok &= rd(f, &o->damage, sizeof o->damage);
        ok &= rd(f, o->genome, sizeof o->genome);
        ok &= rd(f, &o->voice_hz, sizeof o->voice_hz);
        ok &= rd(f, &o->calls, sizeof o->calls);
    }
    Avatar *a = &w->avatar;
    ok &= rd(f, &a->x, sizeof a->x);
    ok &= rd(f, &a->y, sizeof a->y);
    ok &= rd(f, &a->heading, sizeof a->heading);
    ok &= rd(f, &a->energy, sizeof a->energy);
    ok &= rd(f, &a->carried, sizeof a->carried);
    ok &= rd(f, &a->carried_hardness, sizeof a->carried_hardness);
    ok &= rd(f, a->prev_lum, sizeof a->prev_lum);
    ok &= rd(f, a->prev_bands, sizeof a->prev_bands);
    ok &= rd(f, &a->prev_band_sum, sizeof a->prev_band_sum);
    ok &= rd(f, &a->have_prev, sizeof a->have_prev);
    ok &= rd(f, &a->moves, sizeof a->moves);
    ok &= rd(f, &a->inspects, sizeof a->inspects);
    ok &= rd(f, &a->lifts, sizeof a->lifts);
    ok &= rd(f, &a->uses, sizeof a->uses);
    ok &= rd(f, &a->vocalizes, sizeof a->vocalizes);
    ok &= rd(f, &a->rests, sizeof a->rests);
    fclose(f);
    if (!ok) return -4;
    if (w->norg < 0) w->norg = 0;
    if (w->norg > MAX_ORGS) w->norg = MAX_ORGS;
    world_metrics(w);
    return 0;
}

/* ------------------------------------------------------------------ JSON */
static const char *preset_name(int p)
{
    switch (p) {
    case PRESET_QUANTUM: return "quantum_attraction";
    case PRESET_PURE_WAVE: return "pure_wave_emergent";
    case PRESET_CUSTOM: return "custom_seed";
    default: return "unknown";
    }
}

void world_json(const World *w, char *buf, size_t cap)
{
    Json j;
    json_init(&j, buf, cap);
    json_raw(&j, "{");
    json_key(&j, "preset");
    json_str(&j, preset_name(w->preset));
    json_raw(&j, ",");
    json_key(&j, "seed");
    json_int(&j, (long long)w->seed);
    json_raw(&j, ",");
    json_key(&j, "epoch");
    json_int(&j, (long long)w->epoch);
    json_raw(&j, ",");
    json_key(&j, "params");
    json_raw(&j, "{");
    json_key(&j, "energy_density");
    json_num(&j, w->params.energy_density);
    json_raw(&j, ",");
    json_key(&j, "frequency_diversity");
    json_num(&j, w->params.frequency_diversity);
    json_raw(&j, ",");
    json_key(&j, "attraction_coupling");
    json_num(&j, w->params.attraction_coupling);
    json_raw(&j, ",");
    json_key(&j, "thermal_gradient");
    json_num(&j, w->params.thermal_gradient);
    json_raw(&j, "},");

    json_key(&j, "energy");
    json_raw(&j, "{");
    json_key(&j, "wave"); json_num(&j, w->e_wave); json_raw(&j, ",");
    json_key(&j, "thermal"); json_num(&j, w->e_thermal); json_raw(&j, ",");
    json_key(&j, "latent"); json_num(&j, w->e_latent); json_raw(&j, ",");
    json_key(&j, "vapor"); json_num(&j, w->e_vapor); json_raw(&j, ",");
    json_key(&j, "water"); json_num(&j, w->e_water); json_raw(&j, ",");
    json_key(&j, "sound"); json_num(&j, w->e_sound); json_raw(&j, ",");
    json_key(&j, "bio"); json_num(&j, w->e_bio); json_raw(&j, ",");
    json_key(&j, "avatar"); json_num(&j, w->e_avatar); json_raw(&j, ",");
    json_key(&j, "total"); json_num(&j, w->e_total); json_raw(&j, ",");
    json_key(&j, "initial"); json_num(&j, w->e0); json_raw(&j, ",");
    json_key(&j, "input"); json_num(&j, w->e_in); json_raw(&j, ",");
    json_key(&j, "output"); json_num(&j, w->e_out); json_raw(&j, ",");
    json_key(&j, "drift"); json_num(&j, world_budget_error(w));
    json_raw(&j, "},");

    /* aggregate terrain / climate */
    double hmin = 1e300, hmax = -1e300, hsum = 0, hsq = 0;
    double tmin = 1e300, tmax = -1e300, tsum = 0;
    double wsum = 0, vsum = 0;
    int land = 0;
    for (int i = 0; i < NCELL; i++) {
        const Cell *c = &w->cell[i];
        hsum += c->latent;
        hsq += c->latent * c->latent;
        if (c->latent < hmin) hmin = c->latent;
        if (c->latent > hmax) hmax = c->latent;
        tsum += c->temp;
        if (c->temp < tmin) tmin = c->temp;
        if (c->temp > tmax) tmax = c->temp;
        wsum += c->water;
        vsum += c->vapor;
        if (c->latent > w->sea_level) land++;
    }
    double hmean = hsum / NCELL;
    double hvar = hsq / NCELL - hmean * hmean;
    json_key(&j, "terrain");
    json_raw(&j, "{");
    json_key(&j, "sea_level"); json_num(&j, w->sea_level); json_raw(&j, ",");
    json_key(&j, "mean_height"); json_num(&j, hmean); json_raw(&j, ",");
    json_key(&j, "height_std"); json_num(&j, hvar > 0 ? sqrt(hvar) : 0.0); json_raw(&j, ",");
    json_key(&j, "min_height"); json_num(&j, hmin); json_raw(&j, ",");
    json_key(&j, "max_height"); json_num(&j, hmax); json_raw(&j, ",");
    json_key(&j, "land_fraction"); json_num(&j, (double)land / NCELL); json_raw(&j, ",");
    json_key(&j, "water_mass"); json_num(&j, wsum);
    json_raw(&j, "},");

    json_key(&j, "climate");
    json_raw(&j, "{");
    json_key(&j, "mean_temp"); json_num(&j, tsum / NCELL); json_raw(&j, ",");
    json_key(&j, "min_temp"); json_num(&j, tmin); json_raw(&j, ",");
    json_key(&j, "max_temp"); json_num(&j, tmax); json_raw(&j, ",");
    json_key(&j, "vapor_mass"); json_num(&j, vsum); json_raw(&j, ",");
    json_key(&j, "sun"); json_num(&j, 0.5 + 0.5 * sin(w->sun_phase));
    json_raw(&j, "},");

    /* life */
    {
        int pop = life_population(w);
        double esum = 0, emax = 0, gsum[GENOME_LEN], calls = 0;
        memset(gsum, 0, sizeof gsum);
        for (int i = 0; i < w->norg; i++) {
            const Organism *o = &w->org[i];
            if (!o->alive) continue;
            esum += o->energy;
            if (o->energy > emax) emax = o->energy;
            for (int k = 0; k < GENOME_LEN; k++) gsum[k] += o->genome[k];
            calls += (double)o->calls;
        }
        json_key(&j, "life");
        json_raw(&j, "{");
        json_key(&j, "population"); json_int(&j, pop); json_raw(&j, ",");
        json_key(&j, "niches"); json_int(&j, life_niches(w)); json_raw(&j, ",");
        json_key(&j, "mean_energy"); json_num(&j, pop ? esum / pop : 0.0); json_raw(&j, ",");
        json_key(&j, "max_energy"); json_num(&j, emax); json_raw(&j, ",");
        json_key(&j, "calls"); json_num(&j, calls); json_raw(&j, ",");
        json_key(&j, "genome_mean");
        json_raw(&j, "[");
        for (int k = 0; k < GENOME_LEN; k++) {
            if (k) json_raw(&j, ",");
            json_num(&j, pop ? gsum[k] / pop : 0.0);
        }
        json_raw(&j, "]},");
    }

    /* avatar */
    json_key(&j, "avatar");
    json_raw(&j, "{");
    json_key(&j, "x"); json_num(&j, w->avatar.x); json_raw(&j, ",");
    json_key(&j, "y"); json_num(&j, w->avatar.y); json_raw(&j, ",");
    json_key(&j, "heading"); json_num(&j, w->avatar.heading); json_raw(&j, ",");
    json_key(&j, "energy"); json_num(&j, w->avatar.energy); json_raw(&j, ",");
    json_key(&j, "carried"); json_num(&j, w->avatar.carried); json_raw(&j, ",");
    json_key(&j, "counts");
    json_raw(&j, "[");
    json_int(&j, w->avatar.moves); json_raw(&j, ",");
    json_int(&j, w->avatar.inspects); json_raw(&j, ",");
    json_int(&j, w->avatar.lifts); json_raw(&j, ",");
    json_int(&j, w->avatar.uses); json_raw(&j, ",");
    json_int(&j, w->avatar.vocalizes); json_raw(&j, ",");
    json_int(&j, w->avatar.rests);
    json_raw(&j, "]},");

    /* downsampled map for the observatory */
    {
        const int MW = 32, MH = 24;
        double h[32 * 24], t[32 * 24], wa[32 * 24];
        for (int my = 0; my < MH; my++) {
            for (int mx = 0; mx < MW; mx++) {
                double sh = 0, st = 0, sw = 0;
                int n = 0;
                for (int y = my * GH / MH; y < (my + 1) * GH / MH; y++) {
                    for (int x = mx * GW / MW; x < (mx + 1) * GW / MW; x++) {
                        const Cell *c = &w->cell[y * GW + x];
                        sh += c->latent;
                        st += c->temp;
                        sw += c->water;
                        n++;
                    }
                }
                h[my * MW + mx] = sh / n;
                t[my * MW + mx] = st / n;
                wa[my * MW + mx] = sw / n;
            }
        }
        json_key(&j, "map");
        json_raw(&j, "{");
        json_key(&j, "w"); json_int(&j, MW); json_raw(&j, ",");
        json_key(&j, "h"); json_int(&j, MH); json_raw(&j, ",");
        json_key(&j, "height"); jarr(&j, h, MW * MH); json_raw(&j, ",");
        json_key(&j, "temp"); jarr(&j, t, MW * MH); json_raw(&j, ",");
        json_key(&j, "water"); jarr(&j, wa, MW * MH);
        json_raw(&j, "},");
    }

    /* organism positions for the overlay */
    json_key(&j, "organisms");
    json_raw(&j, "[");
    {
        int written = 0;
        for (int i = 0; i < w->norg && written < 256; i++) {
            const Organism *o = &w->org[i];
            if (!o->alive) continue;
            if (written) json_raw(&j, ",");
            json_raw(&j, "[");
            json_int(&j, o->x);
            json_raw(&j, ",");
            json_int(&j, o->y);
            json_raw(&j, ",");
            json_num(&j, o->energy);
            json_raw(&j, "]");
            written++;
        }
    }
    json_raw(&j, "]");
    json_raw(&j, "}");
}

void senses_json(const Senses *s, char *buf, size_t cap)
{
    Json j;
    json_init(&j, buf, cap);
    json_raw(&j, "{");
    json_key(&j, "sight");
    json_raw(&j, "{");
    json_key(&j, "w"); json_int(&j, SENSE_W); json_raw(&j, ",");
    json_key(&j, "h"); json_int(&j, SENSE_H); json_raw(&j, ",");
    json_key(&j, "luminance"); jarr(&j, s->luminance, SENSE_W * SENSE_H); json_raw(&j, ",");
    json_key(&j, "depth"); jarr(&j, s->depth, SENSE_W * SENSE_H); json_raw(&j, ",");
    json_key(&j, "edges"); jarr(&j, s->edges, SENSE_W * SENSE_H); json_raw(&j, ",");
    json_key(&j, "motion"); jarr(&j, s->motion, SENSE_W * SENSE_H);
    json_raw(&j, "},");
    json_key(&j, "hearing");
    json_raw(&j, "{");
    json_key(&j, "bands"); jarr(&j, s->bands, HEAR_BANDS); json_raw(&j, ",");
    json_key(&j, "cadence"); json_num(&j, s->cadence);
    json_raw(&j, "},");
    json_key(&j, "touch");
    json_raw(&j, "{");
    json_key(&j, "resistance"); json_num(&j, s->resistance); json_raw(&j, ",");
    json_key(&j, "roughness"); json_num(&j, s->roughness); json_raw(&j, ",");
    json_key(&j, "thermal_warmth"); json_num(&j, s->thermal_warmth); json_raw(&j, ",");
    json_key(&j, "effort_load"); json_num(&j, s->effort_load);
    json_raw(&j, "},");
    json_key(&j, "proprioception");
    json_raw(&j, "{");
    json_key(&j, "x"); json_num(&j, s->x); json_raw(&j, ",");
    json_key(&j, "y"); json_num(&j, s->y); json_raw(&j, ",");
    json_key(&j, "heading"); json_num(&j, s->heading); json_raw(&j, ",");
    json_key(&j, "body_energy"); json_num(&j, s->body_energy); json_raw(&j, ",");
    json_key(&j, "carried"); json_num(&j, s->carried); json_raw(&j, ",");
    json_key(&j, "water_depth"); json_num(&j, s->water_depth); json_raw(&j, ",");
    json_key(&j, "organisms_visible"); json_int(&j, s->organisms_visible);
    json_raw(&j, "}}");
}
