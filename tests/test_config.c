#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../src/config.h"
#include "../src/tablet.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xkbcommon/xkbcommon.h>

static char last[300];
static int count;
static void rep(void *ud, const char *file, int line, const char *msg, bool err) {
    (void)ud; (void)file; (void)err;
    snprintf(last, sizeof last, "%d: %s", line, msg);
    count++;
}

static struct binding *find(struct config *c, unsigned mods, const char *key) {
    xkb_keysym_t k = xkb_keysym_from_name(key, XKB_KEYSYM_CASE_INSENSITIVE);
    for (size_t i = 0; i < c->n_binds; i++)
        if (c->binds[i].mods == mods && c->binds[i].keysym == k) return &c->binds[i];
    return NULL;
}

static void test_startup(void) {
    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    assert(c.n_startup == 0);                                           /* nothing by default */
    config_parse_text(&c, "startup = foo --bar\n", "t", &d);
    assert(c.n_startup == 1 && !strcmp(c.startup[0], "foo --bar"));     /* a line adds */
    config_parse_text(&c, "startup = none\nstartup = baz\n", "t", &d);
    assert(c.n_startup == 1 && !strcmp(c.startup[0], "baz"));           /* none forgets the earlier ones */
    config_free(&c);
}

static void test_env(void) {
    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    assert(c.n_env == 0);                                               /* nothing by default */
    count = 0;
    config_parse_text(&c, "env = A=1\nenv = B_2=x = y\nenv = C=\n", "t", &d);
    assert(count == 0 && c.n_env == 3 && !strcmp(c.env[1], "B_2=x = y") && !strcmp(c.env[2], "C="));
    config_parse_text(&c, "env = none\nenv = S=$XDG_RUNTIME_DIR/s\n", "t", &d);
    assert(count == 0 && c.n_env == 1 && !strcmp(c.env[0], "S=$XDG_RUNTIME_DIR/s"));   /* expanded when applied */
    const char *bad[] = { "env =\n", "env = A\n", "env = A =1\n", "env = 1A=2\n", "env = A-B=2\n", "env = =2\n",
                          "env = A=${\n", "env = A=${}\n", "env = A=${B\n", "env = WAYLAND_DISPLAY=x\n", "env = DISPLAY=:1\n" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        count = 0;
        config_parse_text(&c, bad[i], "t", &d);
        assert(count == 1 && c.n_env == 1);
    }
    config_free(&c);

    setenv("PACLAND_T", "/run/x", 1);
    unsetenv("PACLAND_U");
    const char *cases[][2] = {
        { "$PACLAND_T/s", "/run/x/s" }, { "${PACLAND_T}s", "/run/xs" }, { "a$PACLAND_U-b", "a-b" },
        { "$$PACLAND_T", "$PACLAND_T" }, { "5$ $1 $", "5$ $1 $" }, { "", "" },
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        char *v = config_expand_env(cases[i][0]);
        assert(v && !strcmp(v, cases[i][1]));
        free(v);
    }
    unsetenv("PACLAND_T");
}

static bool has(char **v, size_t n, const char *want) {
    for (size_t i = 0; i < n; i++) if (!strcmp(v[i], want)) return true;
    return false;
}

static void test_auth_env(void) {
    static const char *const vars[] = { "PATH", "XDG_RUNTIME_DIR", "SSH_ASKPASS", "SSH_ASKPASS_REQUIRE", "SUDO_ASKPASS", "SSH_AUTH_SOCK" };
    char *was[6];
    for (int i = 0; i < 6; i++) { const char *v = getenv(vars[i]); was[i] = v ? strdup(v) : NULL; unsetenv(vars[i]); }
    char dir[] = "/tmp/pacland-auth-XXXXXX", prog[300], sock[300], want[400];
    assert(mkdtemp(dir));
    snprintf(prog, sizeof prog, "%s/pacauth-askpass", dir);
    snprintf(sock, sizeof sock, "%s/ssh-agent.socket", dir);
    FILE *f = fopen(prog, "w");
    assert(f);
    fclose(f);
    assert(chmod(prog, 0700) == 0);
    setenv("PATH", dir, 1);
    setenv("XDG_RUNTIME_DIR", dir, 1);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s/ssh-agent.socket", dir);
    assert(fd >= 0 && bind(fd, (struct sockaddr *)&a, sizeof a) == 0);

    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    char *v[AUTH_ENV_MAX];
    size_t n = config_auth_env(&c, v);                      /* by default, pacauth and the socket there is */
    assert(n == 4);
    snprintf(want, sizeof want, "SSH_ASKPASS=%s", prog);
    assert(has(v, n, want) && has(v, n, "SSH_ASKPASS_REQUIRE=prefer"));
    snprintf(want, sizeof want, "SUDO_ASKPASS=%s", prog);
    assert(has(v, n, want));
    snprintf(want, sizeof want, "SSH_AUTH_SOCK=%s", sock);
    assert(has(v, n, want));
    while (n) free(v[--n]);

    setenv("SSH_ASKPASS", "/s/ask", 1);                     /* "auto" keeps what the session has */
    setenv("SUDO_ASKPASS", "/s/sudo", 1);
    setenv("SSH_AUTH_SOCK", "/s/sock", 1);
    assert(config_auth_env(&c, v) == 0);

    config_parse_text(&c, "askpass = pacauth-askpass\naskpass_in_terminal = false\nssh_agent = $XDG_RUNTIME_DIR/x\n", "t", &d);
    n = config_auth_env(&c, v);                             /* a choice replaces it */
    snprintf(want, sizeof want, "SSH_AUTH_SOCK=%s/x", dir);
    assert(n == 3 && has(v, n, want));
    while (n) free(v[--n]);

    config_parse_text(&c, "askpass = none\nssh_agent = none\n", "t", &d);
    assert(config_auth_env(&c, v) == 0);
    config_free(&c);

    close(fd);
    unlink(sock);
    unlink(prog);
    rmdir(dir);
    for (int i = 0; i < 6; i++) { if (was[i]) setenv(vars[i], was[i], 1); else unsetenv(vars[i]); free(was[i]); }
}

static void test_tablet(void) {
    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    /* What a tablet does by default: the lower pen button is a right click, the upper a middle click; nothing else. */
    assert(c.tablet_output[0] == '\0' && !c.tablet_keep_ratio && !c.tablet_left_handed && c.tablet_pressure == 0);
    assert(c.pen_button_lower == PEN_RIGHT && c.pen_button_upper == PEN_MIDDLE);
    count = 0;
    config_parse_text(&c, "tablet_output = DP-1\ntablet_keep_ratio = true\ntablet_left_handed = yes\ntablet_pressure = -0.5\n"
                          "pen_button_lower = none\npen_button_upper = left\n", "t", &d);
    assert(count == 0 && !strcmp(c.tablet_output, "DP-1") && c.tablet_keep_ratio && c.tablet_left_handed);
    assert(c.tablet_pressure == -0.5 && c.pen_button_lower == PEN_NONE && c.pen_button_upper == PEN_LEFT);
    /* Something that is not one is refused and the old value stays. */
    count = 0;
    config_parse_text(&c, "tablet_pressure = 2\n", "t", &d);
    assert(count == 1 && c.tablet_pressure == -0.5);
    count = 0;
    config_parse_text(&c, "pen_button_lower = Right\n", "t", &d);
    assert(count == 1 && c.pen_button_lower == PEN_NONE);
    count = 0;
    config_parse_text(&c, "pen_button_upper = 3\n", "t", &d);
    assert(count == 1 && c.pen_button_upper == PEN_LEFT);
    config_free(&c);
}

static void test_pad(void) {
    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    assert(c.n_pbinds == 0);                                       /* the buttons of a pad do nothing by default */
    count = 0;
    config_parse_text(&c, "padbind = 1 key ctrl+z\npadbind = 2 key ctrl+shift+z\npadbind = 3 exec krita\npadbind = 4 key bracketleft\n", "t", &d);
    assert(count == 0 && c.n_pbinds == 4);
    assert(c.pbinds[0].keysym == 1 && c.pbinds[0].act.type == ACT_KEY && c.pbinds[0].act.key_mods == MODB_CTRL);
    assert(c.pbinds[0].act.key_sym == xkb_keysym_from_name("z", XKB_KEYSYM_CASE_INSENSITIVE));
    assert(c.pbinds[1].act.key_mods == (MODB_CTRL | MODB_SHIFT));
    assert(c.pbinds[2].act.type == ACT_EXEC && !strcmp(c.pbinds[2].act.s, "krita"));
    config_parse_text(&c, "padbind = 1 none\n", "t", &d);        /* a later line for the same button replaces */
    assert(c.n_pbinds == 4 && c.pbinds[0].act.type == ACT_NONE);
    /* What is not one is refused and changes nothing. */
    const char *bad[] = { "padbind = x key a\n", "padbind = 0 key a\n", "padbind = 65 key a\n", "padbind = 2\n", "padbind = 2 key\n",
                          "padbind = 2 key ctrl+nokey\n", "padbind = 2 nothing\n", "padbind = 2a key a\n", "padbind =\n" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        count = 0;
        config_parse_text(&c, bad[i], "t", &d);
        assert(count == 1 && c.n_pbinds == 4);
    }
    /* The same action works on an ordinary binding. */
    config_parse_text(&c, "bind = mod+u key ctrl+z\n", "t", &d);
    assert(find(&c, MODB_MOD, "u") && find(&c, MODB_MOD, "u")->act.type == ACT_KEY);
    config_free(&c);
}

static void test_output_mode(void) {
    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    count = 0;
    config_parse_text(&c, "output = name=DP-1 scale=2 mode=2560x1440@59.95\noutput = name=HDMI mode=1920x1080\noutput = name=X mode=800x600@75\n", "t", &d);
    assert(count == 0 && c.n_outputs == 3);
    assert(c.outputs[0].mode_w == 2560 && c.outputs[0].mode_h == 1440 && c.outputs[0].mode_refresh == 59950);
    assert(c.outputs[1].mode_w == 1920 && c.outputs[1].mode_h == 1080 && c.outputs[1].mode_refresh == 0);
    assert(c.outputs[2].mode_refresh == 75000);
    const char *bad[] = { "output = name=A mode=big\n", "output = name=A mode=1920\n", "output = name=A mode=1920x\n", "output = name=A mode=x1080\n",
                          "output = name=A mode=0x0\n", "output = name=A mode=99999x1\n", "output = name=A mode=1920x1080@\n",
                          "output = name=A mode=1920x1080@fast\n", "output = name=A mode=1920x1080@-5\n", "output = name=A mode=1920x1080x\n" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        count = 0;
        config_parse_text(&c, bad[i], "t", &d);
        assert(count == 1 && c.n_outputs == 3);
    }
    config_free(&c);
}

static void test_bar(void) {
    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    config_parse_text(&c, "bar = none\n", "t", &d);
    assert(!strcmp(c.bar, "none") && !config_bar(&c));                  /* none: no bar */
    config_parse_text(&c, "bar = mybar --x\n", "t", &d);
    char *b = config_bar(&c);
    assert(b && !strcmp(b, "mybar --x"));                               /* a command is used as it is */
    free(b);
    config_free(&c);
}

static void test_polyauth(void) {
    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    assert(!strcmp(c.polyauth, "auto"));                                /* auto is a value like the others */
    config_parse_text(&c, "polyauth = none\n", "t", &d);
    assert(!strcmp(c.polyauth, "none") && !config_polyauth(&c));
    config_parse_text(&c, "polyauth = myagent --x\n", "t", &d);
    char *p = config_polyauth(&c);
    assert(p && !strcmp(p, "myagent --x"));
    free(p);
    config_free(&c);
}

static void test_defaults(void) {
    struct config c;
    config_init(&c);
    assert(c.gap == 6 && c.border_width == 2 && c.window_bars);
    assert(c.notify_on_reload);                                         /* a reload is confirmed */
    struct binding *b = find(&c, MODB_MOD, "Return");
    assert(b && b->act.type == ACT_TERMINAL);
    for (int n = 1; n <= 9; n++) {
        char k[2] = { (char)('0' + n), 0 };
        b = find(&c, MODB_MOD, k);
        assert(b && b->act.type == ACT_WORKSPACE && b->act.i == n);
    }
    b = find(&c, MODB_MOD, "t");
    assert(b && b->act.type == ACT_TERMINAL);
    b = find(&c, MODB_MOD | MODB_SHIFT, "space");                       /* one key toggles tile and floating */
    assert(b && b->act.type == ACT_LAYOUT && b->act.i == LAYOUT_TOGGLE);
    assert(!find(&c, MODB_MOD, "f") && !find(&c, MODB_MOD | MODB_SHIFT, "t"));
    b = find(&c, MODB_MOD, "w");
    assert(b && b->act.type == ACT_BROWSER);
    b = find(&c, MODB_MOD, "Home");
    assert(b && b->act.type == ACT_FILEMANAGER);
    b = find(&c, MODB_MOD, "l");
    assert(b && b->act.type == ACT_LOCKER);
    assert(c.mod_opens_launcher && !strcmp(c.browser, "auto") && !strcmp(c.locker, "auto") && !strcmp(c.logout, "auto") && !strcmp(c.shutdown, "auto") &&
           !strcmp(c.restart, "auto") && !strcmp(c.notifications_history, "auto") && !strcmp(c.bar, "auto") && !strcmp(c.polyauth, "auto") &&
           !strcmp(c.empty_workspace_menu, "none"));
    b = find(&c, 0, "XF86AudioRaiseVolume");                            /* hardware keys: no modifier, work locked */
    assert(b && b->act.type == ACT_EXEC && b->locked && strstr(b->act.s, "+5%"));
    b = find(&c, 0, "XF86MonBrightnessDown");
    assert(b && b->act.type == ACT_EXEC && b->locked);
    b = find(&c, 0, "F23");                                             /* the Fn key must not reach applications */
    assert(b && b->act.type == ACT_NONE && b->locked);
    b = find(&c, MODB_MOD, "Return");
    assert(b && !b->locked);
    b = find(&c, MODB_MOD, "0");
    assert(b && b->act.i == 10);
    assert(find(&c, MODB_CTRL | MODB_ALT, "F12"));
    config_free(&c);
}

static void test_parse(void) {
    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    config_parse_text(&c,
        "# a comment\n"
        "gap = 12   # trailing\n"
        "accent = #ff0000\n"
        "contrast = high\n"
        "bind = mod+Return exec foot\n"
        "unbind = mod+q\n"
        "output = name=eDP-1 scale=2 transform=90\n"
        "rule = id=firefox workspaces=2,3 floating=yes bar=no\n"
        "mod = alt\n", "t.conf", &d);
    assert(d.errors == 0);
    assert(c.gap == 12 && c.accent == 0xff0000 && c.contrast == CONTRAST_HIGH);
    assert(c.mod == MOD_ALT && c.mod_set);
    assert(find(&c, MODB_MOD, "Return")->act.type == ACT_EXEC);
    assert(!find(&c, MODB_MOD, "q"));
    assert(c.n_outputs == 1 && c.outputs[0].scale == 2 && c.outputs[0].transform == 1);
    assert(c.n_rules == 1 && c.rules[0].workspaces == 6 && c.rules[0].floating == 1 && c.rules[0].bar == 0);
    assert(config_resolve_mods(&c, MODB_MOD | MODB_SHIFT) == (MODB_ALT | MODB_SHIFT));
    config_free(&c);
}

static void test_errors(void) {
    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    count = 0;
    config_parse_text(&c, "gap = 500\nbogus = 1\nborder_widht = 3\nbind = mod+x exec\nbind = mod+y focuss next\nnoequals\ngap = 7\n", "t", &d);
    assert(d.errors == 6 && count == 6);
    assert(c.gap == 7);        /* bad lines are skipped, later ones still apply */
    config_parse_text(&c, "border_widht = 3\n", "t", &d);
    assert(strstr(last, "border_width"));   /* did you mean */
    config_parse_text(&c, "bind = mod+y focuss next\n", "t", &d);
    assert(strstr(last, "focus"));
    config_free(&c);
}

static void test_actions(void) {
    struct action a;
    char err[100];
    assert(!config_parse_action("workspace 11", false, &a, err, sizeof err));
    assert(!config_parse_action("drag-move", false, &a, err, sizeof err));
    assert(config_parse_action("drag-move", true, &a, err, sizeof err));
    assert(config_parse_action("move-to-workspace all", false, &a, err, sizeof err) && a.i == WSARG_ALL);
    assert(!config_parse_action("move-to-workspace previous", false, &a, err, sizeof err));
}

static void test_file_safety(void) {
    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    char path[] = "/tmp/pacland-test-XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    FILE *f = fdopen(fd, "w");
    assert(f);
    fputs("gap = 3\n", f);
    fclose(f);
    chmod(path, 0666);
    assert(d.errors == 0);
    assert(!config_read_file(&c, path, &d) && c.gap == 6 && strstr(last, "write"));
    assert(d.errors == 1);   /* a file that is ignored is an error: a reload must keep the old settings, and -t must fail */
    chmod(path, 0644);
    assert(config_read_file(&c, path, &d) && c.gap == 3);
    unlink(path);

    /* A NUL byte would end every string function early: the file is refused whole. */
    char nul_path[] = "/tmp/pacland-nul-XXXXXX";
    fd = mkstemp(nul_path);
    assert(fd >= 0);
    f = fdopen(fd, "w");
    assert(f);
    assert(fwrite("gap = 9\0gap = 3\n", 1, 16, f) == 16);
    fclose(f);
    chmod(nul_path, 0644);
    assert(!config_read_file(&c, nul_path, &d) && c.gap == 3 && strstr(last, "NUL"));
    assert(d.errors == 2);
    unlink(nul_path);
    config_free(&c);
}

/* pac.conf is read before pacland.conf, and a shared key pacland does not have is ignored. */
static void test_shared_conf(void) {
    char dir[] = "/tmp/pacland-shared-XXXXXX";
    char pac[300], path[400], cwd[400], old[1024] = "";
    assert(mkdtemp(dir));
    snprintf(pac, sizeof pac, "%s/pac", dir);
    assert(mkdir(pac, 0700) == 0);
    snprintf(path, sizeof path, "%s/pac.conf", pac);
    FILE *f = fopen(path, "w");
    assert(f);
    fputs("contrast = high\nicons = theme\nfont = /tmp/font.ttf\nlanguage = pt_BR\n"
          "theme = dark\nspeech = yes\nresources = low\n", f);
    fclose(f);

    assert(getcwd(cwd, sizeof cwd));
    assert(chdir(dir) == 0);
    const char *prev = getenv("XDG_CONFIG_HOME");
    if (prev) snprintf(old, sizeof old, "%s", prev);
    setenv("XDG_CONFIG_HOME", dir, 1);

    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    config_load(&c, NULL, "/nonexistent", &d);
    assert(c.contrast == CONTRAST_HIGH && c.icons == ICONS_THEME);
    assert(c.font && !strcmp(c.font, "/tmp/font.ttf"));
    assert(c.language && !strcmp(c.language, "pt_BR"));
    assert(c.resources == RESOURCES_LOW);
    assert(d.errors == 0);   /* theme and speech are ignored without a warning */
    config_free(&c);

    if (prev) setenv("XDG_CONFIG_HOME", old, 1); else unsetenv("XDG_CONFIG_HOME");
    assert(chdir(cwd) == 0);
    unlink(path);
    rmdir(pac);
    rmdir(dir);
}

static void test_keys_listing(void) {
    struct config c;
    config_init(&c);
    FILE *f = tmpfile();
    config_print_keys(&c, f);
    long n = ftell(f);
    assert(n > 500);
    fclose(f);
    config_free(&c);
}

/* Every key the file accepts must appear in the example, commented out or not. */
static bool conf_has_key(const char *path, const char *key) {
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[512];
    bool found = false;
    while (!found && fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t' || *p == '#') p++;
        size_t n = strcspn(p, " \t=\n");
        if (n == strlen(key) && strncmp(p, key, n) == 0) found = true;
    }
    fclose(f);
    return found;
}

static void test_key_help(void) {
    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    assert(c.slow_keys == 0 && c.bounce_keys == 0 && !c.sticky_keys);   /* off until a person turns them on */

    config_parse_text(&c, "slow_keys = 300\nbounce_keys = 150\nsticky_keys = true\n", "t", &d);
    assert(c.slow_keys == 300 && c.bounce_keys == 150 && c.sticky_keys && d.errors == 0);
    config_parse_text(&c, "slow_keys = 2000\nbounce_keys = 0\nsticky_keys = false\n", "t", &d);
    assert(c.slow_keys == 2000 && c.bounce_keys == 0 && !c.sticky_keys && d.errors == 0);   /* the ends are allowed */

    /* Out of range, not a number, empty: said, and the setting stays. */
    int before = d.errors;
    config_parse_text(&c, "slow_keys = 2001\nbounce_keys = -1\nslow_keys = fast\nbounce_keys =\nsticky_keys = sometimes\n", "t", &d);
    assert(d.errors == before + 5);
    assert(c.slow_keys == 2000 && c.bounce_keys == 0 && !c.sticky_keys);
    config_free(&c);
}

static void test_magnify(void) {
    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    assert(c.magnifier_step == 0.5 && c.magnifier_max == 8);
    config_parse_text(&c, "bind = mod+ctrl+equal magnify in\nbind = mod+ctrl+minus magnify out\nbind = mod+ctrl+0 magnify off\n", "t", &d);
    assert(d.errors == 0);
    struct binding *b = find(&c, MODB_MOD | MODB_CTRL, "equal");
    assert(b && b->act.type == ACT_MAGNIFY && b->act.i == 0);
    b = find(&c, MODB_MOD | MODB_CTRL, "minus");
    assert(b && b->act.type == ACT_MAGNIFY && b->act.i == 1);
    b = find(&c, MODB_MOD | MODB_CTRL, "0");
    assert(b && b->act.type == ACT_MAGNIFY && b->act.i == 2);

    /* A direction that is not one, or none: said, and no binding made. */
    size_t before = c.n_binds;
    int errors = d.errors;
    config_parse_text(&c, "bind = mod+F9 magnify sideways\nbind = mod+F10 magnify\n", "t", &d);
    assert(d.errors == errors + 2 && c.n_binds == before);

    config_parse_text(&c, "magnifier_step = 0.25\nmagnifier_max = 4\n", "t", &d);
    assert(c.magnifier_step == 0.25 && c.magnifier_max == 4 && d.errors == errors + 2);
    errors = d.errors;
    config_parse_text(&c, "magnifier_step = 0.05\nmagnifier_step = 3\nmagnifier_max = 1\nmagnifier_max = 20\nmagnifier_max = big\n", "t", &d);
    assert(d.errors == errors + 5 && c.magnifier_step == 0.25 && c.magnifier_max == 4);   /* the old values stay */
    config_free(&c);
}

static void test_size_presets(void) {
    struct config c;
    struct config_diag d = { rep, NULL, 0, 0 };
    config_init(&c);
    assert(c.n_presets == 3 && c.presets[0].w == 1920 && c.presets[0].h == 1080 && !c.presets[0].ratio);
    assert(c.presets[1].w == 1080 && c.presets[1].h == 1920 && c.presets[2].w == 1080 && c.presets[2].h == 1080);
    assert(!strcmp(c.presets[0].name, "Landscape") && !strcmp(c.presets[2].name, "Square") && c.presets[0].builtin);
    struct binding *b = find(&c, MODB_MOD, "r");
    assert(b && b->act.type == ACT_SIZE_PRESET);
    config_parse_text(&c, "size_presets = HD 1280x720,  Tall phone video   4:5 ,Small 640x640,\n", "t", &d);   /* replaces the list */
    assert(d.errors == 0 && c.n_presets == 3 && c.presets[0].w == 1280 && c.presets[1].ratio && c.presets[1].h == 5);
    assert(!strcmp(c.presets[0].name, "HD") && !strcmp(c.presets[1].name, "Tall phone video") && !strcmp(c.presets[2].name, "Small"));
    assert(!c.presets[0].builtin);
    /* One bad entry: said, and the whole line changes nothing. */
    config_parse_text(&c, "size_presets = A 800x600, big\nsize_presets = A 0x5\nsize_presets = A 5x\nsize_presets = A 16:9:1\n"
                          "size_presets = A -1x5\nsize_presets = A 20000x5\nsize_presets = 800x600\n"
                          "size_presets = a name that is far too long to be shown in a label 5x5\n", "t", &d);
    assert(d.errors == 8 && c.n_presets == 3 && c.presets[0].w == 1280);
    config_parse_text(&c, "size_presets = a 1:1,a 1:1,a 1:1,a 1:1,a 1:1,a 1:1,a 1:1,a 1:1,a 1:1,a 1:1,a 1:1,a 1:1,a 1:1,a 1:1,a 1:1,a 1:1,a 1:1\n", "t", &d);
    assert(d.errors == 9 && c.n_presets == 3);
    config_parse_text(&c, "size_presets = none\n", "t", &d);
    assert(d.errors == 9 && c.n_presets == 0);
    config_free(&c);
}

int main(void) {
    size_t nkeys;
    const char *const *keys = config_keys(&nkeys);
    for (size_t i = 0; i < nkeys; i++)
        assert(conf_has_key("pacland.conf", keys[i]));   /* every option is documented */

    test_defaults();
    test_startup();
    test_env();
    test_auth_env();
    test_tablet();
    test_output_mode();
    test_pad();
    test_bar();
    test_polyauth();
    test_parse();
    test_errors();
    test_actions();
    test_file_safety();
    test_key_help();
    test_magnify();
    test_size_presets();
    test_shared_conf();
    test_keys_listing();
    puts("config: ok");
    return 0;
}
