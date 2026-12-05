/* pacland: a small tiling Wayland compositor. */
#include <getopt.h>
#include <limits.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wlr/util/log.h>

#include <locale.h>
#include "i18n.h"
#include "server.h"
#include "config_file.h"

static void usage(FILE *f) {
    fprintf(f, "%s",
        _(        "Usage: pacland [options]\n"
        "  -c, --config FILE   read only FILE as the configuration\n"
        "  -m MOD              the modifier key: super, alt, ctrl or shift\n"
        "  -s COMMAND          also run COMMAND at startup (it gets SIGTERM at exit)\n"
        "  -t, --check         check the configuration, print every problem and exit\n"
        "      --config-path   print the configuration files looked for, and which exist, and exit\n"
        "      --keys          print the key bindings in effect and exit\n"
        "  -v                  print the version\n"
        "  -h                  this help\n"));
}

static void print_diag(void *ud, const char *file, int line, const char *msg, bool is_error) {
    (void)ud;
    if (file && line) fprintf(stderr, "%s:%d: %s: %s\n", file, line, is_error ? _("error") : _("warning"), msg);
    else if (file) fprintf(stderr, "%s: %s: %s\n", file, is_error ? _("error") : _("warning"), msg);
    else fprintf(stderr, "%s: %s\n", is_error ? _("error") : _("warning"), msg);
}

static void print_config_paths(void) {
    if (srv.config_path) {
        printf("%s (%s)\n", srv.config_path, access(srv.config_path, R_OK) == 0 ? _("found") : _("missing"));
        return;
    }
    char path[1024];
    for (int which = 0; which < PAC_CONFIG_LOCATIONS; which++)
        if (pac_config_path(SYSCONFDIR, "pacland", which, path, sizeof path))
            printf("%s (%s)\n", path, access(path, R_OK) == 0 ? _("found") : _("missing"));
}

static bool in_nested_session(void) {
    const char *w = getenv("WAYLAND_DISPLAY"), *d = getenv("DISPLAY");
    return (w && *w) || (d && *d);
}

int main(int argc, char **argv) {
#ifdef __GLIBC__
    /* The bars' pixel blocks are far above this size. With glibc's default, which rises to the size of the
     * largest block freed, they end up in the heap and leave holes in it for good; as mappings of their own they
     * go back to the system when freed. Measured: 4.4 MB less resident (RSS) after opening and closing windows. */
    mallopt(M_MMAP_THRESHOLD, 32 * 1024);
#endif
    const char *startup = NULL;
    bool check = false, paths = false, keys = false, have_mod = false;
    enum modifier mod = MOD_SUPER;
    static const struct option longopts[] = {
        { "config", required_argument, NULL, 'c' }, { "check", no_argument, NULL, 't' },
        { "keys", no_argument, NULL, 'K' }, { "config-path", no_argument, NULL, 'p' }, { "help", no_argument, NULL, 'h' },
        { "version", no_argument, NULL, 'v' }, { NULL, 0, NULL, 0 },
    };
    int opt;
    while ((opt = getopt_long(argc, argv, "c:m:s:tvh", longopts, NULL)) != -1) {
        switch (opt) {
        case 'c': free(srv.config_path); srv.config_path = strdup(optarg); break;
        case 'm':
            if (!config_parse_modifier(optarg, &mod)) {
                fprintf(stderr, _("pacland: -m needs super, alt, ctrl or shift\n"));
                return 2;
            }
            have_mod = true;
            break;
        case 's': startup = optarg; break;
        case 't': check = true; break;
        case 'K': keys = true; break;
        case 'p': paths = true; break;
        case 'v': printf("pacland %s\n", VERSION); return 0;
        case 'h': usage(stdout); return 0;
        default: usage(stderr); return 2;
        }
    }
    if (optind < argc) { usage(stderr); return 2; }

    if (paths) { print_config_paths(); return 0; }

    setlocale(LC_ALL, "");
    i18n_init();
    srv.nested = in_nested_session();
    config_init(&srv.config);
    struct config_diag d = { print_diag, NULL, 0, 0 };
    if (!check && !keys) server_collect_problems(&d);       /* also kept for a notification */
    if (keys) d.fn = NULL;                                  /* --keys prints only the table */
    config_load(&srv.config, srv.config_path, SYSCONFDIR, &d);
    if (have_mod) server_set_cli_mod(mod);
    server_apply_mod_defaults(&srv.config, have_mod, mod);
    if (!srv.config.mod_set && srv.nested && srv.config.mod == MOD_ALT && !keys && !check)
        fprintf(stderr, _("pacland: running inside another Wayland session: using Alt as the modifier (set mod or use -m to change)\n"));
    config_validate(&srv.config, &d);
    if (srv.config.language && !i18n_set_language(srv.config.language))
        fprintf(stderr, _("pacland: cannot use the language \"%s\"\n"), srv.config.language);

    if (check) return d.errors ? 1 : 0;
    if (keys) {
        config_print_keys(&srv.config, stdout);
        return 0;
    }

    char self[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n > 0) { self[n] = 0; srv.self_path = strdup(self); }

    wlr_log_init(WLR_INFO, NULL);
    return server_run(startup);
}
