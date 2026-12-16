/* genesis_main.c -- CLI and stdio line-protocol server.
 *
 *   ./bin/genesis-core --world runtime/worlds/x/world.bin --evolve 50000
 *   ./bin/genesis-core --preset pure_wave_emergent --evolve 2000 --json
 *   ./bin/genesis-core --world ... --serve      (JSON lines in / out)
 */
#include "genesis.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int preset_from_name(const char *s)
{
    if (!s) return PRESET_QUANTUM;
    if (strcmp(s, "pure_wave_emergent") == 0 || strcmp(s, "pure_wave") == 0)
        return PRESET_PURE_WAVE;
    if (strcmp(s, "custom_seed") == 0 || strcmp(s, "custom") == 0) return PRESET_CUSTOM;
    return PRESET_QUANTUM;
}

static void usage(void)
{
    fprintf(stderr,
            "genesis-core -- multi-seed self-forming world engine\n"
            "  --world PATH          load (or create) a world file\n"
            "  --preset NAME         quantum_attraction | pure_wave_emergent | custom_seed\n"
            "  --seed N              primordial seed\n"
            "  --energy X            initial energy density\n"
            "  --freq X              frequency diversity 0..1\n"
            "  --attract X           attraction coupling 0..1\n"
            "  --thermal X           thermal gradient 0..1\n"
            "  --evolve N            run N epochs\n"
            "  --save                save after running\n"
            "  --json                print world state as JSON\n"
            "  --senses              print the avatar's sensory frame as JSON\n"
            "  --act CHOICE[:a[:b]]  perform one ANCHOR_AGENCY action\n"
            "  --serve               stdio line protocol (JSON per line)\n"
            "  --rss                 print peak resident set size\n"
            "  --quiet               suppress the JSON dump\n");
}

static int save_world(World *w, const char *path)
{
    if (!path) return -1;
    return world_save(w, path);
}

static void do_action(World *w, const char *spec, int *ok, char *msg, size_t cap)
{
    Action a;
    memset(&a, 0, sizeof a);
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s", spec);
    char *save = NULL;
    char *tok = strtok_r(tmp, ":", &save);
    if (tok) snprintf(a.choice, sizeof a.choice, "%s", tok);
    tok = strtok_r(NULL, ":", &save);
    if (tok) a.a = atof(tok);
    tok = strtok_r(NULL, ":", &save);
    if (tok) a.b = atof(tok);
    *ok = world_act(w, &a, msg, cap);
}

static int serve(World *w, const char *path)
{
    char line[4096];
    char out[262144];
    while (fgets(line, sizeof line, stdin)) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        if (!line[0]) continue;
        char cmd[64] = {0};
        char rest[1024] = {0};
        sscanf(line, "%63s %1023[^\n]", cmd, rest);

        if (strcmp(cmd, "QUIT") == 0) break;
        if (strcmp(cmd, "STEP") == 0 || strcmp(cmd, "EVOLVE") == 0) {
            long long n = rest[0] ? atoll(rest) : 1;
            if (n < 0) n = 0;
            world_evolve(w, (uint64_t)n);
            snprintf(out, sizeof out,
                     "{\"ok\":1,\"epoch\":%llu,\"population\":%d,\"total\":%.10g,\"drift\":%.6g}",
                     (unsigned long long)w->epoch, life_population(w), w->e_total,
                     world_budget_error(w));
            printf("%s\n", out);
        } else if (strcmp(cmd, "INFO") == 0) {
            world_json(w, out, sizeof out);
            printf("%s\n", out);
        } else if (strcmp(cmd, "SENSE") == 0) {
            Senses s;
            world_senses(w, &s);
            senses_json(&s, out, sizeof out);
            printf("%s\n", out);
        } else if (strcmp(cmd, "ACT") == 0) {
            int ok = 0;
            char msg[512] = {0};
            /* the line protocol uses spaces, --act uses colons */
            for (char *p = rest; *p; p++)
                if (*p == ' ') *p = ':';
            do_action(w, rest, &ok, msg, sizeof msg);
            char esc[1024] = {0};
            size_t k = 0;
            for (size_t i = 0; msg[i] && k + 2 < sizeof esc; i++) {
                char ch = msg[i];
                if (ch == '"' || ch == '\\') esc[k++] = '\\';
                if (ch == '\n') { esc[k++] = '\\'; esc[k++] = 'n'; continue; }
                esc[k++] = ch;
            }
            esc[k] = '\0';
            snprintf(out, sizeof out,
                     "{\"ok\":%d,\"result\":\"%s\",\"epoch\":%llu,\"x\":%.4f,\"y\":%.4f,"
                     "\"heading\":%.4f,\"energy\":%.6f}",
                     ok, esc, (unsigned long long)w->epoch, w->avatar.x, w->avatar.y,
                     w->avatar.heading, w->avatar.energy);
            printf("%s\n", out);
        } else if (strcmp(cmd, "SAVE") == 0) {
            int rc = save_world(w, path);
            printf("{\"ok\":%d,\"epoch\":%llu}\n", rc == 0 ? 1 : 0,
                   (unsigned long long)w->epoch);
        } else if (strcmp(cmd, "RSS") == 0) {
            printf("{\"ok\":1,\"rss_mb\":%.3f}\n", rss_mb());
        } else {
            printf("{\"ok\":0,\"error\":\"unknown command\"}\n");
        }
        fflush(stdout);
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *world_path = NULL;
    const char *preset_s = NULL;
    uint32_t seed = 1;
    uint64_t epochs = 0;
    int do_save = 0, do_json = 0, do_senses = 0, do_serve = 0, do_rss = 0, quiet = 0;
    const char *act_spec = NULL;
    SeedParams sp;
    int have_sp = 0;
    memset(&sp, 0, sizeof sp);

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--world") == 0 && i + 1 < argc) world_path = argv[++i];
        else if (strcmp(a, "--preset") == 0 && i + 1 < argc) preset_s = argv[++i];
        else if (strcmp(a, "--seed") == 0 && i + 1 < argc) seed = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (strcmp(a, "--evolve") == 0 && i + 1 < argc) epochs = strtoull(argv[++i], NULL, 10);
        else if (strcmp(a, "--energy") == 0 && i + 1 < argc) { sp.energy_density = atof(argv[++i]); have_sp = 1; }
        else if (strcmp(a, "--freq") == 0 && i + 1 < argc) { sp.frequency_diversity = atof(argv[++i]); have_sp = 1; }
        else if (strcmp(a, "--attract") == 0 && i + 1 < argc) { sp.attraction_coupling = atof(argv[++i]); have_sp = 1; }
        else if (strcmp(a, "--thermal") == 0 && i + 1 < argc) { sp.thermal_gradient = atof(argv[++i]); have_sp = 1; }
        else if (strcmp(a, "--act") == 0 && i + 1 < argc) act_spec = argv[++i];
        else if (strcmp(a, "--save") == 0) do_save = 1;
        else if (strcmp(a, "--json") == 0) do_json = 1;
        else if (strcmp(a, "--senses") == 0) do_senses = 1;
        else if (strcmp(a, "--serve") == 0) do_serve = 1;
        else if (strcmp(a, "--rss") == 0) do_rss = 1;
        else if (strcmp(a, "--quiet") == 0) quiet = 1;
        else if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) { usage(); return 0; }
        else {
            fprintf(stderr, "unknown argument: %s\n", a);
            usage();
            return 2;
        }
    }

    static World w;
    int rc = 0;
    if (world_path) {
        int lr = world_load(&w, world_path);
        if (lr != 0) {
            SeedParams p;
            memset(&p, 0, sizeof p);
            p.energy_density = have_sp ? sp.energy_density : 1.0;
            p.frequency_diversity = have_sp ? sp.frequency_diversity : 0.55;
            p.attraction_coupling = have_sp ? sp.attraction_coupling : 0.75;
            p.thermal_gradient = have_sp ? sp.thermal_gradient : 0.6;
            world_create(&w, seed, preset_from_name(preset_s), &p);
            if (!quiet && !do_serve && !do_json)
                fprintf(stderr, "[genesis] hatched new world seed %u (%s)\n", seed,
                        preset_s ? preset_s : "quantum_attraction");
        }
    } else {
        SeedParams p;
        memset(&p, 0, sizeof p);
        p.energy_density = have_sp ? sp.energy_density : 1.0;
        p.frequency_diversity = have_sp ? sp.frequency_diversity : 0.55;
        p.attraction_coupling = have_sp ? sp.attraction_coupling : 0.75;
        p.thermal_gradient = have_sp ? sp.thermal_gradient : 0.6;
        world_create(&w, seed, preset_from_name(preset_s), &p);
    }

    if (epochs) world_evolve(&w, epochs);
    if (act_spec) {
        int ok = 0;
        char msg[512] = {0};
        do_action(&w, act_spec, &ok, msg, sizeof msg);
        if (!quiet) printf("{\"ok\":%d,\"result\":\"%s\"}\n", ok, msg);
    }
    if (do_save && world_path) {
        if (save_world(&w, world_path) != 0) {
            fprintf(stderr, "failed to save %s\n", world_path);
            rc = 1;
        }
    }
    if (do_senses) {
        Senses s;
        char buf[262144];
        world_senses(&w, &s);
        senses_json(&s, buf, sizeof buf);
        printf("%s\n", buf);
    }
    if (do_json) {
        char *buf = malloc(1 << 20);
        if (buf) {
            world_json(&w, buf, 1 << 20);
            printf("%s\n", buf);
            free(buf);
        }
    }
    if (do_rss) printf("{\"rss_mb\":%.3f}\n", rss_mb());
    if (do_serve) rc = serve(&w, world_path);
    return rc;
}
