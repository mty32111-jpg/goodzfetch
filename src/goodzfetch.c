#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <locale.h>
#include <net/if.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#define VERSION "1.5.0"
#ifndef POWER_DIR
#define POWER_DIR "/sys/class/power_supply"
#endif
#define MAXL 128
#define LEN 1024
#define COUNT(a) (sizeof(a) / sizeof(*(a)))

typedef struct { char id[32], label[512]; } Module;

static struct {
    char logo[512], logo_color[24], accent_color[24], key_color[24], title_color[24], value_color[24];
    char sep[32], box[16], bar_fill[8], bar_empty[8];
    char gradient[128], direction[16], footer[128], layout[8], icons[8], group_colors[128];
    int gap, bar, bar_width, box_title, animate;
    Module mod[MAXL];
    int nmod, custom_mods;
} cfg;

static int use_color = 1;
static int battery_low = 101;

static void copy(char *d, size_t n, const char *s) { snprintf(d, n, "%s", s); }
#define COPY(d, s) copy(d, sizeof(d), s)

static void append(char *d, size_t n, const char *fmt, ...) {
    size_t len = strlen(d);
    va_list ap;
    va_start(ap, fmt);
    if (len < n) vsnprintf(d + len, n - len, fmt, ap);
    va_end(ap);
}

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

static int read_line(const char *path, char *out, size_t n) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int ok = fgets(out, n, f) != NULL;
    fclose(f);
    if (ok) out[strcspn(out, "\n")] = 0;
    return ok && *out;
}

static int file_value(const char *path, const char *key, char sep, char *out, size_t n) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[LEN];
    size_t k = strlen(key);
    int found = 0;
    while (!found && fgets(line, sizeof line, f)) {
        if (strncmp(line, key, k)) continue;
        char *p = line + k;
        while (*p == ' ' || *p == '\t') p++;
        if (*p != sep) continue;
        p = trim(p + 1);
        size_t l = strlen(p);
        if (l > 1 && *p == '"' && p[l - 1] == '"') p[l - 1] = 0, p++;
        copy(out, n, p);
        found = 1;
    }
    fclose(f);
    return found;
}

static void m_os(char *o, size_t n) {
    if (!file_value("/etc/os-release", "PRETTY_NAME", '=', o, n)) copy(o, n, "Linux");
    struct utsname u;
    if (!uname(&u)) append(o, n, " %s", u.machine);
}

static void m_host(char *o, size_t n) {
    char a[256] = "";
    if (!read_line("/sys/class/dmi/id/product_name", a, sizeof a))
        read_line("/sys/firmware/devicetree/base/model", a, sizeof a);
    copy(o, n, a);
}

static void m_kernel(char *o, size_t n) {
    struct utsname u;
    if (!uname(&u)) copy(o, n, u.release);
}

static void m_uptime(char *o, size_t n) {
    char b[64];
    if (!read_line("/proc/uptime", b, sizeof b)) return;
    long s = atol(b), d = s / 86400, h = s / 3600 % 24, m = s / 60 % 60;
    if (d) append(o, n, "%ldd ", d);
    if (d || h) append(o, n, "%ldh ", h);
    append(o, n, "%ldm", m);
}

static int count_dirs(const char *path) {
    DIR *d = opendir(path);
    if (!d) return 0;
    int c = 0;
    struct dirent *e;
    while ((e = readdir(d)))
        if (e->d_name[0] != '.' && e->d_type == DT_DIR && strcmp(e->d_name, "bin")) c++;
    closedir(d);
    return c;
}

static int count_lines(FILE *f, const char *prefix) {
    char line[LEN];
    int c = 0;
    size_t k = strlen(prefix);
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, prefix, k)) c++;
    return c;
}

static int count_file(const char *path, const char *prefix) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int c = count_lines(f, prefix);
    fclose(f);
    return c;
}

static int count_cmd(const char *cmd) {
    FILE *f = popen(cmd, "r");
    if (!f) return 0;
    int c = count_lines(f, "");
    pclose(f);
    return c;
}

static void m_packages(char *o, size_t n) {
    struct { const char *name; int c; } p[] = {
        {"pacman", count_dirs("/var/lib/pacman/local")},
        {"dpkg", count_file("/var/lib/dpkg/status", "Status: install ok installed")},
        /* rpm has no cheap on-disk format, so it has to be queried */
        {"rpm", (!access("/var/lib/rpm/rpmdb.sqlite", R_OK) || !access("/usr/lib/sysimage/rpm/rpmdb.sqlite", R_OK))
                    ? count_cmd("rpm -qa 2>/dev/null") : 0},
        {"apk", count_file("/lib/apk/db/installed", "P:")},
        {"xbps", !access("/var/db/xbps", R_OK) ? count_cmd("xbps-query -l 2>/dev/null") : 0},
        {"flatpak", count_dirs("/var/lib/flatpak/app")},
        {"snap", count_dirs("/snap")},
    };
    for (size_t i = 0; i < COUNT(p); i++)
        if (p[i].c) append(o, n, "%s%d (%s)", *o ? ", " : "", p[i].c, p[i].name);
}

static int parent_of(int pid, char *comm, size_t n) {
    char path[64], b[512];
    snprintf(path, sizeof path, "/proc/%d/stat", pid);
    if (!read_line(path, b, sizeof b)) return 0;
    char *l = strchr(b, '('), *r = strrchr(b, ')');
    if (!l || !r) return 0;
    *r = 0;
    copy(comm, n, l + 1);
    int ppid = 0;
    sscanf(r + 2, "%*c %d", &ppid);
    return ppid;
}

static int is_shell(const char *s) {
    const char *list[] = {"sh", "bash", "zsh", "fish", "dash", "ksh", "tcsh", "nu", "elvish", "xonsh"};
    for (size_t i = 0; i < COUNT(list); i++)
        if (!strcmp(s, list[i])) return 1;
    return 0;
}

static void m_shell(char *o, size_t n) {
    char comm[64] = "";
    parent_of(getppid(), comm, sizeof comm);
    if (is_shell(comm)) { copy(o, n, comm); return; }
    const char *s = getenv("SHELL");
    if (s) copy(o, n, strrchr(s, '/') ? strrchr(s, '/') + 1 : s);
}

static void m_terminal(char *o, size_t n) {
    const char *t = getenv("TERM_PROGRAM");
    if (t) { copy(o, n, t); return; }
    int pid = getppid();
    for (int i = 0; pid > 1 && i < 12; i++) {
        char comm[64] = "";
        int next = parent_of(pid, comm, sizeof comm);
        if (!is_shell(comm) && strcmp(comm, "sudo") && strcmp(comm, "su") && strncmp(comm, "python", 6)) {
            if (strcmp(comm, "systemd") && strcmp(comm, "init")) copy(o, n, comm);
            break;
        }
        pid = next;
    }
    if (!*o && getenv("TERM")) copy(o, n, getenv("TERM"));
}

static void m_de(char *o, size_t n) {
    const char *d = getenv("XDG_CURRENT_DESKTOP");
    if (!d) d = getenv("DESKTOP_SESSION");
    if (d) copy(o, n, d);
}

static void m_wm(char *o, size_t n) {
    const char *wms[] = {"Hyprland", "sway", "i3", "bspwm", "dwm", "awesome", "openbox", "qtile", "river",
                         "niri", "wayfire", "labwc", "xmonad", "herbstluftwm", "fluxbox", "kwin_wayland",
                         "kwin_x11", "mutter", "gnome-shell", "xfwm4", "marco", "muffin"};
    DIR *d = opendir("/proc");
    if (!d) return;
    struct dirent *e;
    while (!*o && (e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        char path[300], comm[64];
        snprintf(path, sizeof path, "/proc/%s/comm", e->d_name);
        if (!read_line(path, comm, sizeof comm)) continue;
        for (size_t i = 0; i < COUNT(wms); i++)
            if (!strcmp(comm, wms[i])) copy(o, n, comm);
    }
    closedir(d);
}

static void m_resolution(char *o, size_t n) {
    DIR *d = opendir("/sys/class/drm");
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strchr(e->d_name, '-')) continue;
        char path[300], b[64];
        snprintf(path, sizeof path, "/sys/class/drm/%s/status", e->d_name);
        if (!read_line(path, b, sizeof b) || strcmp(b, "connected")) continue;
        snprintf(path, sizeof path, "/sys/class/drm/%s/modes", e->d_name);
        if (read_line(path, b, sizeof b)) append(o, n, "%s%s", *o ? "\n" : "", b);
    }
    closedir(d);
}

static void m_cpu(char *o, size_t n) {
    char name[256] = "";
    if (!file_value("/proc/cpuinfo", "model name", ':', name, sizeof name))
        file_value("/proc/cpuinfo", "Hardware", ':', name, sizeof name);
    long cores = sysconf(_SC_NPROCESSORS_ONLN);
    copy(o, n, *name ? name : "Unknown CPU");
    append(o, n, " (%ld)", cores);
}

static void pci_name(unsigned vendor, unsigned device, char *o, size_t n) {
    const char *paths[] = {"/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids", "/usr/share/pci.ids"};
    FILE *f = NULL;
    for (size_t i = 0; !f && i < COUNT(paths); i++) f = fopen(paths[i], "r");
    if (!f) return;
    char line[LEN];
    int in = 0;
    while (fgets(line, sizeof line, f)) {
        if (isxdigit((unsigned char)line[0])) {
            if (in) break;
            in = strtoul(line, NULL, 16) == vendor;
        } else if (in && line[0] == '\t' && line[1] != '\t' && strtoul(line + 1, NULL, 16) == device) {
            copy(o, n, trim(line + 5));
            break;
        }
    }
    fclose(f);
}

static void m_gpu(char *o, size_t n) {
    for (int i = 0; i < 8; i++) {
        char path[128], v[32], d[32], name[256] = "";
        snprintf(path, sizeof path, "/sys/class/drm/card%d/device/vendor", i);
        if (!read_line(path, v, sizeof v)) continue;
        snprintf(path, sizeof path, "/sys/class/drm/card%d/device/device", i);
        if (!read_line(path, d, sizeof d)) continue;
        unsigned vid = strtoul(v, NULL, 16), did = strtoul(d, NULL, 16);
        pci_name(vid, did, name, sizeof name);
        const char *brand = vid == 0x10de ? "NVIDIA" : vid == 0x1002 ? "AMD" : vid == 0x8086 ? "Intel" : "GPU";
        char *open = strchr(name, '['), *close = open ? strrchr(open, ']') : NULL;
        if (close) *close = 0, memmove(name, open + 1, strlen(open + 1) + 1);
        append(o, n, "%s%s ", *o ? "\n" : "", brand);
        if (*name) append(o, n, "%s", name);
        else append(o, n, "[%04x:%04x]", vid, did);
    }
}

static void usage_value(char *o, size_t n, double used, double total) {
    int pct = total > 0 ? used * 100 / total + .5 : 0;
    if (cfg.bar) {
        int fill = (pct * cfg.bar_width + 50) / 100;
        for (int i = 0; i < cfg.bar_width; i++) append(o, n, "%s", i < fill ? cfg.bar_fill : cfg.bar_empty);
        append(o, n, " ");
    }
    append(o, n, "%.1f / %.1f GiB (%d%%)", used, total, pct);
}

static double meminfo(const char *key) {
    char b[64];
    return file_value("/proc/meminfo", key, ':', b, sizeof b) ? atof(b) / 1048576.0 : 0;
}

static void m_memory(char *o, size_t n) {
    double t = meminfo("MemTotal");
    if (t > 0) usage_value(o, n, t - meminfo("MemAvailable"), t);
}

static void m_swap(char *o, size_t n) {
    double t = meminfo("SwapTotal");
    if (t > 0) usage_value(o, n, t - meminfo("SwapFree"), t);
}

static void m_disk(char *o, size_t n) {
    struct statvfs s;
    if (statvfs("/", &s) || !s.f_blocks) return;
    double g = 1073741824.0;
    usage_value(o, n, (double)(s.f_blocks - s.f_bfree) * s.f_frsize / g, (double)s.f_blocks * s.f_frsize / g);
}

static void m_localip(char *o, size_t n) {
    struct ifaddrs *list, *a;
    if (getifaddrs(&list)) return;
    for (a = list; a; a = a->ifa_next) {
        if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || (a->ifa_flags & IFF_LOOPBACK)) continue;
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &((struct sockaddr_in *)a->ifa_addr)->sin_addr, ip, sizeof ip);
        append(o, n, "%s (%s)", ip, a->ifa_name);
        break;
    }
    freeifaddrs(list);
}

static void m_battery(char *o, size_t n) {
    DIR *d = opendir(POWER_DIR);
    if (!d) return;
    struct dirent *e;
    battery_low = 101;
    while ((e = readdir(d))) {
        char path[600], type[32], scope[32] = "", c[32], st[32] = "";
        snprintf(path, sizeof path, "%s/%s/type", POWER_DIR, e->d_name);
        if (!read_line(path, type, sizeof type) || strcmp(type, "Battery")) continue;
        /* mice and headsets report batteries too */
        snprintf(path, sizeof path, "%s/%s/scope", POWER_DIR, e->d_name);
        if (read_line(path, scope, sizeof scope) && !strcmp(scope, "Device")) continue;
        snprintf(path, sizeof path, "%s/%s/capacity", POWER_DIR, e->d_name);
        if (!read_line(path, c, sizeof c)) continue;
        snprintf(path, sizeof path, "%s/%s/status", POWER_DIR, e->d_name);
        read_line(path, st, sizeof st);
        int pct = atoi(c) > 100 ? 100 : atoi(c) < 0 ? 0 : atoi(c);
        if (pct < battery_low) battery_low = pct;
        if (*o) append(o, n, ", ");
        if (cfg.bar) {
            int fill = (pct * cfg.bar_width + 50) / 100;
            for (int i = 0; i < cfg.bar_width; i++) append(o, n, "%s", i < fill ? cfg.bar_fill : cfg.bar_empty);
            append(o, n, " ");
        }
        append(o, n, "%d%%", pct);
        if (*st) append(o, n, " [%s]", st);
    }
    closedir(d);
}

static void m_locale(char *o, size_t n) {
    const char *l = getenv("LC_ALL");
    if (!l || !*l) l = getenv("LANG");
    if (l) copy(o, n, l);
}

static const struct { const char *id, *label; void (*fn)(char *, size_t); } MODS[] = {
    {"os", "OS", m_os}, {"host", "Host", m_host}, {"kernel", "Kernel", m_kernel},
    {"uptime", "Uptime", m_uptime}, {"packages", "Packages", m_packages}, {"shell", "Shell", m_shell},
    {"resolution", "Display", m_resolution}, {"de", "DE", m_de}, {"wm", "WM", m_wm},
    {"terminal", "Terminal", m_terminal}, {"cpu", "CPU", m_cpu}, {"gpu", "GPU", m_gpu},
    {"memory", "Memory", m_memory}, {"swap", "Swap", m_swap}, {"disk", "Disk", m_disk},
    {"localip", "Local IP", m_localip}, {"battery", "Battery", m_battery}, {"locale", "Locale", m_locale},
};

static void add_module(const char *spec) {
    if (cfg.nmod >= MAXL) return;
    Module *m = &cfg.mod[cfg.nmod++];
    const char *bar = strchr(spec, '|');
    snprintf(m->id, sizeof m->id, "%.*s", (int)(bar ? bar - spec : (long)strlen(spec)), spec);
    char *id = trim(m->id);
    memmove(m->id, id, strlen(id) + 1);
    COPY(m->label, bar ? bar + 1 : "");
}

static const struct { const char *name, *conf; } THEMES[] = {
#define THEME(name, grad, dir, box, sep, fill, empty) {name, "gradient=" grad "\ndirection=" dir "\nbox=" box \
    "\nseparator=\"" sep "\"\nbar_fill=" fill "\nbar_empty=" empty "\nkey_color=gradient\ntitle_color=gradient\ngroup_colors=gradient\n"}
    THEME("sunset", "sunset", "diagonal", "rounded", "  ", "▰", "▱"),
    THEME("ocean", "ocean", "vertical", "rounded", " › ", "━", "┄"),
    THEME("aurora", "aurora", "diagonal", "double", "  ", "●", "○"),
    THEME("vapor", "vapor", "horizontal", "heavy", " ~ ", "█", "░"),
    THEME("fire", "fire", "vertical", "heavy", " » ", "▮", "▯"),
    THEME("mocha", "mocha", "diagonal", "rounded", "  ➜  ", "●", "○"),
    THEME("rainbow", "rainbow", "diagonal", "rounded", ": ", "■", "·"),
    THEME("hacker", "matrix", "vertical", "square", " :: ", "#", "-"),
    THEME("mono", "mono", "vertical", "square", ": ", "■", "·"),
};

static void set_option(char *line);

static unsigned dice(unsigned n) {
    static int seeded;
    if (!seeded) srand(time(NULL) ^ getpid()), seeded = 1;
    return rand() % n;
}

static void apply_theme(const char *name) {
    size_t pick = COUNT(THEMES);
    if (!strcmp(name, "random")) pick = dice(COUNT(THEMES));
    else for (size_t i = 0; i < COUNT(THEMES); i++)
        if (!strcmp(name, THEMES[i].name)) pick = i;
    if (pick == COUNT(THEMES)) { fprintf(stderr, "goodzfetch: unknown theme '%s' (see --themes)\n", name); return; }
    char buf[LEN], *save = NULL;
    COPY(buf, THEMES[pick].conf);
    for (char *l = strtok_r(buf, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) set_option(l);
}

static void set_option(char *line) {
    char *eq = strchr(line, '=');
    if (!eq) return;
    *eq = 0;
    char *k = trim(line), *v = trim(eq + 1);
    size_t l = strlen(v);
    if (l > 1 && *v == '"' && v[l - 1] == '"') v[l - 1] = 0, v++;

    if (!strcmp(k, "module")) {
        if (!cfg.custom_mods) cfg.custom_mods = 1, cfg.nmod = 0;
        add_module(v);
    }
    else if (!strcmp(k, "logo")) COPY(cfg.logo, v);
    else if (!strcmp(k, "logo_color")) {
        COPY(cfg.logo_color, v);
        if (strcmp(v, "auto")) COPY(cfg.gradient, "none");
    }
    else if (!strcmp(k, "theme")) apply_theme(v);
    else if (!strcmp(k, "gradient")) COPY(cfg.gradient, v);
    else if (!strcmp(k, "direction")) COPY(cfg.direction, v);
    else if (!strcmp(k, "box_footer")) COPY(cfg.footer, v);
    else if (!strcmp(k, "box_title")) cfg.box_title = !strcmp(v, "on");
    else if (!strcmp(k, "icons")) COPY(cfg.icons, v);
    else if (!strcmp(k, "layout")) COPY(cfg.layout, v);
    else if (!strcmp(k, "group_colors")) COPY(cfg.group_colors, v);
    else if (!strcmp(k, "animate")) cfg.animate = !strcmp(v, "on");
    else if (!strcmp(k, "accent_color")) COPY(cfg.accent_color, v);
    else if (!strcmp(k, "key_color")) COPY(cfg.key_color, v);
    else if (!strcmp(k, "title_color")) COPY(cfg.title_color, v);
    else if (!strcmp(k, "value_color")) COPY(cfg.value_color, v);
    else if (!strcmp(k, "separator")) COPY(cfg.sep, v);
    else if (!strcmp(k, "box")) COPY(cfg.box, v);
    else if (!strcmp(k, "bar_fill")) COPY(cfg.bar_fill, v);
    else if (!strcmp(k, "bar_empty")) COPY(cfg.bar_empty, v);
    else if (!strcmp(k, "bar")) cfg.bar = !strcmp(v, "on");
    else if (!strcmp(k, "gap")) cfg.gap = atoi(v) < 0 ? 0 : atoi(v) > 20 ? 20 : atoi(v);
    else if (!strcmp(k, "bar_width")) cfg.bar_width = atoi(v) < 1 ? 1 : atoi(v) > 40 ? 40 : atoi(v);
    else fprintf(stderr, "goodzfetch: unknown option '%s'\n", k);
}

static int load_config(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[LEN];
    cfg.custom_mods = 0;
    while (fgets(line, sizeof line, f)) {
        char *s = trim(line);
        if (*s && *s != '#') set_option(s);
    }
    fclose(f);
    return 1;
}

static const char *DEFAULT_CONFIG =
    "# logo: auto, random, peaks, g, term, none, a logos.db name or a file path\n"
    "# auto uses logos/<distro id>.txt or a logos.db section next to this file\n"
    "logo = auto\n"
    "# colours: red green yellow blue magenta cyan white, bright_*, 0-255, #rrggbb, none\n"
    "logo_color = auto\n"
    "accent_color = bright_yellow\n"
    "# gradient: none, auto, sunset, ocean, aurora, vapor, fire, mocha, rainbow,\n"
    "# matrix, mono, or your own like #ff0000,#0000ff. A logo_color turns it off.\n"
    "gradient = auto\n"
    "# direction: vertical, horizontal, diagonal\n"
    "direction = diagonal\n"
    "key_color = gradient\n"
    "title_color = gradient\n"
    "value_color = none\n"
    "separator = \": \"\n"
    "# box: none, rounded, square, double, heavy\n"
    "box = rounded\n"
    "# title and footer sit in the box border; box_footer: greeting, none, or any text\n"
    "box_title = on\n"
    "box_footer = greeting\n"
    "# layout: box, groups, plain\n"
    "layout = box\n"
    "group_colors = #00c8ff,#ff1f87,#ffcc00,#5af78e,#c792ea\n"
    "# icons: auto (emoji in groups), off, emoji, nerd\n"
    "icons = auto\n"
    "animate = off\n"
    "gap = 3\n"
    "bar = on\n"
    "bar_width = 10\n"
    "bar_fill = ■\n"
    "bar_empty = ·\n"
    "\n"
    "# module = name|Custom Label\n"
    "# extras: break, line, colors, text|any text, cmd|Label|shell command,\n"
    "# group|NAME (starts your own section)\n"
    "module = title\nmodule = line\nmodule = os\nmodule = host\nmodule = kernel\n"
    "module = uptime\nmodule = packages\nmodule = shell\nmodule = resolution\n"
    "module = de\nmodule = wm\nmodule = terminal\nmodule = cpu\nmodule = gpu\n"
    "module = memory\nmodule = disk\nmodule = battery\n"
    "\n# a theme (--themes) overrides the lines above when set here\n"
    "# theme = sunset\n";

static void load_defaults(void) {
    char *copy_ = strdup(DEFAULT_CONFIG), *save = NULL;
    for (char *l = strtok_r(copy_, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
        if (*l != '#') set_option(l);
    free(copy_);
    cfg.custom_mods = 0;
}

static void config_path(char *o, size_t n) {
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x) snprintf(o, n, "%s/goodzfetch/config.conf", x);
    else snprintf(o, n, "%s/.config/goodzfetch/config.conf", h ? h : ".");
}

static void make_parents(char *path);

static int gen_config(void) {
    char path[LEN];
    config_path(path, sizeof path);
    make_parents(path);
    FILE *f = fopen(path, "wx");
    if (!f) { fprintf(stderr, "goodzfetch: not writing %s (already exists?)\n", path); return 1; }
    fputs(DEFAULT_CONFIG, f);
    fclose(f);
    printf("Wrote %s\n", path);
    return 0;
}

static const char *ansi(const char *name) {
    static char buf[8][32];
    static int i;
    char *o = buf[i++ % 8];
    const char *names[] = {"black", "red", "green", "yellow", "blue", "magenta", "cyan", "white"};
    *o = 0;
    if (!use_color) return o;
    unsigned r, g, b;
    if (*name == '#' && sscanf(name + 1, "%2x%2x%2x", &r, &g, &b) == 3)
        snprintf(o, 32, "\033[38;2;%u;%u;%um", r, g, b);
    else if (isdigit((unsigned char)*name))
        snprintf(o, 32, "\033[38;5;%dm", atoi(name) & 255);
    else {
        int bright = !strncmp(name, "bright_", 7);
        for (int c = 0; c < 8; c++)
            if (!strcmp(name + (bright ? 7 : 0), names[c])) snprintf(o, 32, "\033[%dm", (bright ? 90 : 30) + c);
    }
    return o;
}

/* Prints up to max columns of s (max < 0: no limit, emit = 0: measure only). */
static int put_cols(const char *s, int max, int emit) {
    int w = 0;
    mbstate_t st = {0};
    while (*s) {
        if (*s == '\033' && s[1] == '[') {
            const char *e = s + 2;
            while (*e && !isalpha((unsigned char)*e)) e++;
            if (*e) e++;
            if (emit && use_color) fwrite(s, 1, e - s, stdout);
            s = e;
            continue;
        }
        wchar_t wc;
        size_t l = mbrtowc(&wc, s, MB_CUR_MAX, &st);
        int cw = 1;
        if (l == (size_t)-1 || l == (size_t)-2) l = 1, memset(&st, 0, sizeof st);
        else cw = wcwidth(wc);
        if (cw < 0) { s += l; continue; }
        if (max >= 0 && w + cw > max) break;
        if (emit) fwrite(s, 1, l, stdout);
        w += cw;
        s += l;
    }
    return w;
}
#define width(s) put_cols(s, -1, 0)

static const char *LOGO_PEAKS[] = {
    "            /\\", "           /  \\      /\\", "          / /\\ \\    /  \\",
    "         / /  \\ \\  / /\\ \\", "        / /    \\ \\/ /  \\ \\", "       / /      \\  /    \\ \\",
    "      /_/        \\/      \\_\\", "      ~~~~~~~~~~~~~~~~~~~~~~~~", NULL};
static const char *LOGO_G[] = {
    "    ██████████", "  ████      ████", " ████", " ████     ███████", " ████        ████",
    "  ████      ████", "    ██████████", NULL};
static const char *LOGO_TERM[] = {
    " .------------------.", " | o o o            |", " |------------------|", " |                  |",
    " |  $ goodzfetch_   |", " |                  |", " '------------------'", NULL};

static const char *ART_ARCH[] = {
    "{2}   .   *    .    *",
    "{1}      _.-====-._",
    "    .'_|__|__|_'.",
    "   /_|.-\"\"\"\"\"\".|_\\",
    "   |__|   {2}*{1}    |__|",
    "   |_|   {2}. .{1}   |_|",
    "   |__|        |__|",
    "{2} ~~{1}|__|{2}~~~~~~~~{1}|__|{2}~~",
    "    ~ i build ~", NULL};
static const char *ART_DEBIAN[] = {
    "{2}    .       *      .",
    "{1}         ______",
    "       .'      '.",
    "     _/   _      \\_",
    "    /    / \\   _    \\",
    "   |____/___\\_/_\\____|",
    "{2} ~~~~~~~~~~~~~~~~~~~~~~",
    "{1}   ~ steady as rock ~", NULL};
static const char *ART_UBUNTU[] = {
    "{2}      .   *   .",
    "          (",
    "           )  )",
    "          (  (",
    "        .-')  )'-.",
    "{1}       (   (  (   )",
    "     ___\\___)__)_/___",
    "{2}    '---===----===---'",
    "{1}      ~ gather round ~", NULL};
static const char *ART_FEDORA[] = {
    "{2}    *        .     *",
    "{1}           /\\",
    "          |==|",
    "          |{2}<>{1}|",
    "          |  |",
    "         /|  |\\",
    "        /_|__|_\\",
    "{2}          /||\\",
    "      . * :||: * .",
    "{1}     ~ first flight ~", NULL};
static const char *ART_LINUXMINT[] = {
    "{2}        )   (   )",
    "         (   )   (",
    "{1}      .-----------.",
    "      |           |--.",
    "      |   fresh   |  |",
    "      |           |--'",
    "      '.         .'",
    "{2}    '---'-------'---'", NULL};
static const char *ART_MANJARO[] = {
    "{2}          \\ | /",
    "         -- O --      .",
    "{2}   .      / | \\",
    "{1}            __",
    "          _/**\\_",
    "        _/  /\\  \\_",
    "      _/   /  \\   \\_",
    "{2}    ~~~~~~~~~~~~~~~~~~", NULL};
static const char *ART_NIXOS[] = {
    "{2}   .    *       .",
    "{1}        +------+",
    "        | {2}hash{1} |",
    "     +--+---+--+---+",
    "     | {2}same{1} | {2}every{1}|",
    "  +--+---+--+---+--+",
    "  | {2}time{1} |      | {2}ok{1} |",
    "  +------+      +----+", NULL};
static const char *ART_GENTOO[] = {
    "{2}       *  .  *",
    "        . \\|/ .",
    "{1}     ______________",
    "     \\__           |___",
    "        \\_      ___|",
    "          |    |",
    "       ___|    |___",
    "{2}      [____________]",
    "{1}      ~ forged here ~", NULL};
static const char *ART_VOID[] = {
    "{2}  .    *      .     *",
    "     *     .      .",
    "{1}        .-~~~-.",
    "{2}  .{1}    /       \\   {2}*",
    "{1}       |         |",
    "       \\       /",
    "{2}   *{1}    '-___-'    {2}.",
    "    .      *     .",
    "{1}      ~ stare back ~", NULL};
static const char *ART_ALPINE[] = {
    "{2}    *      .    __",
    "       .         (  '",
    "{1}        ^",
    "       /|\\       ^",
    "      //|\\\\     /|\\",
    "     ///|\\\\\\   //|\\\\",
    "        |       |",
    "{2}  ~~~~~~~~~~~~~~~~~~~~", NULL};
static const char *ART_POP[] = {
    "{2}     \\  |  /   .",
    "   --  POP!  --",
    "     /  |  \\   *",
    "{1}      .-\"\"\"-.",
    "     /  .    \\",
    "     \\       /",
    "      '-._.-'",
    "{2}         )",
    "        (", NULL};

static const struct { const char *id; const char **art; } DISTRO_ART[] = {
    {"arch", ART_ARCH},
    {"debian", ART_DEBIAN},
    {"ubuntu", ART_UBUNTU},
    {"fedora", ART_FEDORA},
    {"linuxmint", ART_LINUXMINT},
    {"manjaro", ART_MANJARO},
    {"nixos", ART_NIXOS},
    {"gentoo", ART_GENTOO},
    {"void", ART_VOID},
    {"alpine", ART_ALPINE},
    {"pop", ART_POP}};

static char logo[MAXL][LEN];
static int nlogo;

static const char *ansi(const char *name);
static const char *distro_color(void);
static const char *resolve(const char *c) { return strcmp(c, "auto") ? c : distro_color(); }

static void add_art(const char **art) {
    for (; art[nlogo]; nlogo++) {
        logo[nlogo][0] = 0;
        const char *mode = nlogo ? NULL : cfg.logo_color;
        /* colour carries over from the previous line until the next marker */
        static const char *current;
        if (mode) current = mode;
        append(logo[nlogo], LEN, "%s", ansi(resolve(current)));
        for (const char *p = art[nlogo]; *p; p++) {
            if (p[0] == '{' && (p[1] == '1' || p[1] == '2') && p[2] == '}') {
                current = p[1] == '1' ? cfg.logo_color : cfg.accent_color;
                append(logo[nlogo], LEN, "%s", ansi(resolve(current)));
                p += 2;
            } else append(logo[nlogo], LEN, "%c", *p);
        }
    }
}

static int load_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    while (nlogo < MAXL && fgets(logo[nlogo], LEN, f)) logo[nlogo][strcspn(logo[nlogo], "\r\n")] = 0, nlogo++;
    fclose(f);
    return 1;
}

/* logos.db is looked for in the user's config first, then wherever an installer put one */
static FILE *open_db(int which) {
    char path[LEN + 64] = "", exe[LEN] = "";
    const char *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    if (which == 0) {
        config_path(path, LEN);
        if (strrchr(path, '/')) strcpy(strrchr(path, '/'), "/logos.db");
    } else if (which == 1) {
        if (data && *data) snprintf(path, sizeof path, "%s/goodzfetch/logos.db", data);
        else if (home) snprintf(path, sizeof path, "%s/.local/share/goodzfetch/logos.db", home);
    } else {
        if (readlink("/proc/self/exe", exe, sizeof exe - 1) <= 0 || !strrchr(exe, '/')) return NULL;
        *strrchr(exe, '/') = 0;
        snprintf(path, sizeof path, "%s/%s", exe, which == 2 ? "logos.db" : "../share/goodzfetch/logos.db");
    }
    return fopen(path, "r");
}
#define DB_PLACES 4

/* Format: any number of designs, each preceded by a "==> name.txt <==" line */
static int load_db(const char *name) {
    char line[LEN], want[300];
    snprintf(want, sizeof want, "==> %.200s.txt <==", name);
    for (int which = 0; which < DB_PLACES && !nlogo; which++) {
        FILE *f = open_db(which);
        if (!f) continue;
        int in = 0;
        while (nlogo < MAXL && fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (!strncmp(line, "==> ", 4)) {
                if (in) break;
                in = !strcasecmp(line, want);
            } else if (in) COPY(logo[nlogo], line), nlogo++;
        }
        fclose(f);
        while (nlogo && !logo[nlogo - 1][strspn(logo[nlogo - 1], " \t")]) nlogo--;
    }
    return nlogo > 0;
}

static void random_logo(void) {
    char line[LEN], pick[200] = "";
    FILE *f = NULL;
    for (int which = 0; !f && which < DB_PLACES; which++) f = open_db(which);
    unsigned seen = 0;
    while (f && fgets(line, sizeof line, f)) {
        char *end = strncmp(line, "==> ", 4) ? NULL : strstr(line, ".txt <==");
        if (end && !dice(++seen)) snprintf(pick, sizeof pick, "%.*s", (int)(end - line - 4), line + 4);
    }
    if (f) fclose(f);
    if (!*pick || !load_db(pick)) add_art(DISTRO_ART[dice(COUNT(DISTRO_ART))].art);
}

static void auto_logo(void) {
    char ids[256] = "", like[192] = "", dir[LEN], *save = NULL;
    file_value("/etc/os-release", "ID", '=', ids, sizeof ids);
    if (file_value("/etc/os-release", "ID_LIKE", '=', like, sizeof like)) append(ids, sizeof ids, " %s", like);
    config_path(dir, sizeof dir);
    if (strrchr(dir, '/')) *strrchr(dir, '/') = 0;
    for (char *id = strtok_r(ids, " ", &save); id; id = strtok_r(NULL, " ", &save)) {
        char path[LEN + 300];
        snprintf(path, sizeof path, "%s/logos/%.200s.txt", dir, id);
        if (load_file(path) || load_db(id)) return;
        char alt[256];
        COPY(alt, id);
        for (char *c = alt; *c; c++) if (*c == '-') *c = '_';
        if (strcmp(alt, id) && load_db(alt)) return;
        for (size_t i = 0; i < COUNT(DISTRO_ART); i++)
            if (!strcmp(id, DISTRO_ART[i].id)) { add_art(DISTRO_ART[i].art); return; }
    }
    add_art(LOGO_PEAKS);
}

static void load_logo(void) {
    if (!strcmp(cfg.logo, "none")) return;
    if (!strcmp(cfg.logo, "auto")) { auto_logo(); return; }
    if (!strcmp(cfg.logo, "random")) { random_logo(); return; }
    if (!strcmp(cfg.logo, "peaks")) { add_art(LOGO_PEAKS); return; }
    if (!strcmp(cfg.logo, "g")) { add_art(LOGO_G); return; }
    if (!strcmp(cfg.logo, "term")) { add_art(LOGO_TERM); return; }
    for (size_t i = 0; i < COUNT(DISTRO_ART); i++)
        if (!strcmp(cfg.logo, DISTRO_ART[i].id)) { add_art(DISTRO_ART[i].art); return; }
    char path[LEN];
    if (!strncmp(cfg.logo, "~/", 2) && getenv("HOME")) snprintf(path, sizeof path, "%.500s/%.500s", getenv("HOME"), cfg.logo + 2);
    else COPY(path, cfg.logo);
    if (!load_file(path) && !load_db(cfg.logo)) fprintf(stderr, "goodzfetch: cannot open logo %s\n", path);
}

static const char *distro_color(void) {
    char id[64] = "";
    file_value("/etc/os-release", "ID", '=', id, sizeof id);
    const char *map[][2] = {{"arch", "cyan"}, {"debian", "red"}, {"ubuntu", "#e95420"}, {"fedora", "blue"},
                            {"linuxmint", "green"}, {"manjaro", "green"}, {"nixos", "bright_blue"},
                            {"gentoo", "magenta"}, {"endeavouros", "magenta"}, {"void", "green"}, {"alpine", "blue"}, {"pop", "cyan"}};
    for (size_t i = 0; i < COUNT(map); i++)
        if (!strcmp(id, map[i][0])) return map[i][1];
    return "cyan";
}

static void get_user_host(char *o, size_t n) {
    struct passwd *p = getpwuid(geteuid());
    char h[256] = "localhost";
    gethostname(h, sizeof h - 1);
    snprintf(o, n, "%s@%s", p ? p->pw_name : "user", h);
}

static void sanitize(char *s) {
    for (; *s; s++)
        if ((unsigned char)*s < 32 || *s == 127) *s = ' ';
}

static void run_cmd(const char *cmd, char *o, size_t n) {
    FILE *f = popen(cmd, "r");
    if (!f) return;
    if (fgets(o, n, f)) o[strcspn(o, "\n")] = 0;
    pclose(f);
}

static struct { int n; unsigned rgb[8]; } grad;

static void load_gradient(void) {
    const char *presets[][2] = {
        {"sunset", "#ff5e62,#ff9966,#ffd86f"}, {"ocean", "#2b6cff,#21c8e0,#a8fff0"},
        {"aurora", "#00e0a4,#5b8cff,#d65db1"}, {"vapor", "#ff71ce,#b967ff,#01cdfe"},
        {"fire", "#ff2a00,#fe8c00,#f9e423"}, {"mocha", "#cba6f7,#89b4fa,#94e2d5"},
        {"rainbow", "#ff5555,#ffb86c,#f1fa8c,#50fa7b,#8be9fd,#bd93f9"},
        {"matrix", "#b6ffb6,#00d735,#007a1f"}, {"mono", "#ffffff,#8a8a8a"}};
    const char *distros[][2] = {
        {"arch", "#8be9fd,#1793d1"}, {"cachyos", "#00e5bf,#00a2ff"}, {"debian", "#ff8fa3,#d70a53"},
        {"ubuntu", "#ffb347,#e95420"}, {"fedora", "#8fd3ff,#3c6eb4"}, {"linuxmint", "#c8f7a0,#3eb34f"},
        {"manjaro", "#7dffc3,#22a75a"}, {"nixos", "#a5d8ff,#5277c3"}, {"gentoo", "#d9ccff,#7a68c4"},
        {"endeavouros", "#ff7ab6,#7a5cff"}, {"void", "#c3e88d,#478061"}};
    grad.n = 0;
    if (!use_color || !strcmp(cfg.gradient, "none")) return;
    const char *spec = cfg.gradient;
    if (!strcmp(spec, "auto")) {
        char id[64] = "";
        file_value("/etc/os-release", "ID", '=', id, sizeof id);
        spec = "#8be9fd,#bd93f9";
        for (size_t i = 0; i < COUNT(distros); i++)
            if (!strcmp(id, distros[i][0])) spec = distros[i][1];
    }
    for (size_t i = 0; i < COUNT(presets); i++)
        if (!strcmp(spec, presets[i][0])) spec = presets[i][1];
    for (const char *p = spec; grad.n < 8 && (p = strchr(p, '#')); p++)
        if (sscanf(p + 1, "%6x", &grad.rgb[grad.n]) == 1) grad.n++;
    if (grad.n == 1) grad.rgb[grad.n++] = grad.rgb[0];
    if (!grad.n) fprintf(stderr, "goodzfetch: unknown gradient '%s'\n", cfg.gradient);
}

static double phase;

/* t is 0..1; the gradient bounces so that animating the phase loops cleanly */
static const char *shade(double t) {
    static char buf[8][32];
    static int i;
    char *o = buf[i++ % 8];
    *o = 0;
    if (!grad.n) return o;
    double m = t + phase;
    while (m > 2) m -= 2;
    if (m > 1) m = 2 - m;
    double pos = m * (grad.n - 1);
    int k = (int)pos >= grad.n - 1 ? grad.n - 2 : (int)pos;
    double f = pos - k;
    int c[3];
    for (int j = 0; j < 3; j++) {
        int a = grad.rgb[k] >> (16 - 8 * j) & 255, b = grad.rgb[k + 1] >> (16 - 8 * j) & 255;
        c[j] = a + (b - a) * f + .5;
    }
    snprintf(o, 32, "\033[38;2;%d;%d;%dm", c[0], c[1], c[2]);
    return o;
}

static const char *NERD[] = {
    "\uf17c", "\uf109", "\uf013", "\uf017", "\uf1b2", "\uf120", "\uf108", "\uf2d0", "\uf2d2",
    "\uf489", "\uf2db", "\uf1fc", "\uf1c0", "\uf0ec", "\uf0a0", "\uf0ac", "\uf240", "\uf1ab"};
static const char *EMOJI[] = {
    "📀", "💻", "🐧", "⏳", "📦", "🐚", "📺", "🧩", "🪟",
    "📟", "🔥", "🎮", "🧠", "🔁", "💿", "🌐", "🔋", "🌍"};

enum { PLAIN, HEAD, ROW };
typedef struct { char key[160], text[LEN * 2]; int rule, title, kind, group, ngroups, last; } Line;
static Line info[MAXL];
static int ninfo;

static int grouped(void) { return !strcmp(cfg.layout, "groups"); }

static const char *icon(const char *emoji, const char *nerd) {
    static char o[16];
    const char *mode = cfg.icons;
    if (!strcmp(mode, "auto")) mode = grouped() ? "emoji" : "off";
    if (!strcmp(mode, "emoji")) snprintf(o, sizeof o, "%s ", emoji);
    else if (!strcmp(mode, "nerd") || !strcmp(mode, "on")) snprintf(o, sizeof o, "%s  ", nerd);
    else o[0] = 0;
    return o;
}

static double progress;

static const char *paint(const char *colour) {
    if (strcmp(colour, "gradient")) return ansi(resolve(colour));
    return grad.n ? shade(progress) : ansi(distro_color());
}

static void row(const char *label, const char *value) {
    if (ninfo >= MAXL || !*value) return;
    snprintf(info[ninfo++].text, sizeof info->text, "%s%s%s%s%s%s%s",
             paint(cfg.key_color), label, use_color ? "\033[0m" : "", cfg.sep,
             ansi(resolve(cfg.value_color)), value, use_color ? "\033[0m" : "");
}

static int find_module(const char *id) {
    for (size_t i = 0; i < COUNT(MODS); i++)
        if (!strcmp(id, MODS[i].id)) return i;
    return -1;
}

static void footer_text(char *o, size_t n) {
    *o = 0;
    if (!strcmp(cfg.footer, "none")) return;
    if (strcmp(cfg.footer, "greeting")) { copy(o, n, cfg.footer); return; }
    time_t now = time(NULL);
    int h = localtime(&now)->tm_hour;
    const char *part = h < 5 ? "night owl" : h < 12 ? "good morning" : h < 18 ? "good afternoon" : "good evening";
    struct passwd *p = getpwuid(geteuid());
    snprintf(o, n, "✦ %s, %s ✦", part, p ? p->pw_name : "friend");
}

static const char *reset(void) { return use_color ? "\033[0m" : ""; }

typedef struct { int group; char icon[16], label[64], value[LEN]; } Item;
static Item items[MAXL - 24];
static int nitems;
static const char *group_names[MAXL] = {"SYSTEM SOFTWARE", "SYSTEM HARDWARE", "DESKTOP", "NETWORK", "EXTRAS"};

static int group_of(const char *id) {
    const char *lists[] = {" title os kernel packages shell uptime locale ",
                           " host cpu gpu resolution memory swap disk battery ",
                           " de wm terminal colors ", " localip "};
    char key[40];
    snprintf(key, sizeof key, " %s ", id);
    for (int i = 0; i < 4; i++)
        if (strstr(lists[i], key)) return i;
    return 4;
}

static void add_item(int group, const char *ico, const char *label, const char *value) {
    if (nitems >= (int)COUNT(items)) return;
    Item *it = &items[nitems++];
    it->group = group;
    COPY(it->icon, ico);
    COPY(it->label, label);
    COPY(it->value, value);
}

static void colour_percent(char *v, size_t n) {
    char *end = strstr(v, "%)"), *start = end ? end : v;
    while (start > v && start[-1] != '(') start--;
    if (!end || !use_color) return;
    int pct = atoi(start);
    char out[LEN * 2] = "";
    append(out, sizeof out, "%.*s", (int)(start - v), v);
    append(out, sizeof out, "%s%d%%\033[0m", ansi(pct < 60 ? "green" : pct < 85 ? "yellow" : "red"), pct);
    append(out, sizeof out, "%s%s", ansi(resolve(cfg.value_color)), end + 1);
    copy(v, n, out);
}

static void assemble_groups(int total_groups) {
    int labelw = 0, used = 0, seen = 0;
    for (int i = 0; i < nitems; i++)
        if (width(items[i].label) > labelw) labelw = width(items[i].label);
    for (int g = 0; g < total_groups; g++)
        for (int i = 0; i < nitems; i++)
            if (items[i].group == g) { used++; break; }

    for (int g = 0; g < total_groups; g++) {
        int last = -1;
        for (int i = 0; i < nitems; i++)
            if (items[i].group == g) last = i;
        if (last < 0 || ninfo >= MAXL - 3) continue;
        if (seen) ninfo++;
        Line *head = &info[ninfo++];
        head->kind = HEAD, head->group = seen, head->ngroups = used;
        COPY(head->text, group_names[g]);
        for (int i = 0; i <= last && ninfo < MAXL - 2; i++) {
            Item *it = &items[i];
            if (it->group != g) continue;
            Line *l = &info[ninfo++];
            l->kind = ROW, l->group = seen, l->ngroups = used, l->last = i == last;
            if (*it->label) {
                snprintf(l->key, sizeof l->key, "%s%s", it->icon, it->label);
                append(l->key, sizeof l->key, "%*s ▸ ", labelw - width(it->label), "");
            }
            COPY(l->text, it->value);
        }
        seen++;
    }
    char foot[256];
    footer_text(foot, sizeof foot);
    if (*foot && ninfo < MAXL - 1) {
        ninfo++;
        COPY(info[ninfo++].text, foot);
    }
}

static void build_info(void) {
    int groups = grouped(), manual = 0, current = 0, ngroups = 5;
    for (int i = 0; i < cfg.nmod; i++)
        if (!strcmp(cfg.mod[i].id, "group")) manual = 1;
    if (manual && groups) group_names[0] = "SYSTEM", ngroups = 1;

    for (int i = 0; i < cfg.nmod && ninfo < MAXL - 2; i++) {
        Module *m = &cfg.mod[i];
        char v[LEN] = "";
        progress = cfg.nmod > 1 ? (double)i / (cfg.nmod - 1) : 0;
        int k = find_module(m->id);
        int group = manual ? current : group_of(m->id);
        if (!strcmp(m->id, "group")) {
            if (groups) {
                if (ngroups < MAXL) current = ngroups, group_names[ngroups++] = m->label;
            } else {
                info[ninfo].rule = 1;
                COPY(info[ninfo++].text, m->label);
            }
        } else if (k >= 0) {
            MODS[k].fn(v, sizeof v);
            const char *label = *m->label ? m->label : MODS[k].label;
            char keep[24], *save = NULL;
            COPY(keep, cfg.value_color);
            if (!strcmp(m->id, "battery"))
                COPY(cfg.value_color, battery_low >= 60 ? "green" : battery_low >= 25 ? "yellow" : "red");
            for (char *part = strtok_r(v, "\n", &save); part && ninfo < MAXL - 2; part = strtok_r(NULL, "\n", &save)) {
                char value[LEN];
                COPY(value, part);
                sanitize(value);
                if (!strcmp(m->id, "memory") || !strcmp(m->id, "swap") || !strcmp(m->id, "disk"))
                    colour_percent(value, sizeof value);
                if (groups) {
                    char painted[LEN];
                    snprintf(painted, sizeof painted, "%s%.900s%s", ansi(resolve(cfg.value_color)), value, reset());
                    add_item(group, icon(EMOJI[k], NERD[k]), label, painted);
                } else {
                    char full[600];
                    snprintf(full, sizeof full, "%s%s", icon(EMOJI[k], NERD[k]), label);
                    row(full, value);
                }
            }
            COPY(cfg.value_color, keep);
        } else if (!strcmp(m->id, "title")) {
            get_user_host(v, sizeof v);
            char painted[LEN * 2];
            snprintf(painted, sizeof painted, "%s%s%s%s", use_color ? "\033[1m" : "", paint(cfg.title_color), v, reset());
            if (groups) add_item(group, icon("👤", "\uf007"), "User", painted);
            else info[ninfo].title = 1, COPY(info[ninfo++].text, painted);
        } else if (!strcmp(m->id, "line")) {
            if (!groups) info[ninfo++].rule = 1;
        } else if (!strcmp(m->id, "break")) {
            if (!groups) ninfo++;
        } else if (!strcmp(m->id, "text")) {
            if (groups) add_item(group, "", "", m->label);
            else COPY(info[ninfo++].text, m->label);
        } else if (!strcmp(m->id, "cmd")) {
            char *bar = strchr(m->label, '|');
            if (!bar) continue;
            *bar = 0;
            run_cmd(bar + 1, v, sizeof v);
            sanitize(v);
            if (groups && *v) add_item(group, icon("✨", "\uf005"), m->label, v);
            else if (!groups) row(m->label, v);
            *bar = '|';
        } else if (!strcmp(m->id, "colors") && use_color) {
            if (groups) {
                for (int c = 0; c < 8; c++) append(v, sizeof v, "\033[%dm● ", 90 + c);
                append(v, sizeof v, "\033[0m");
                add_item(group, icon("🎨", "\uf1fc"), "Colors", v);
            } else
                for (int base = 40; base <= 100 && ninfo < MAXL; base += 60, ninfo++)
                    for (int c = 0; c < 8; c++)
                        append(info[ninfo].text, sizeof info->text, "\033[%dm   %s", base + c, c == 7 ? "\033[0m" : "");
        }
    }
    if (groups) assemble_groups(ngroups);
}

static void repeat(const char *s, int n) { while (n-- > 0) fputs(s, stdout); }

/* Logo line with the gradient applied per character, replacing any colours in the art. */
static void put_logo(const char *s, int y, int w, int h, int max) {
    if (!grad.n) {
        fputs(ansi(resolve(cfg.logo_color)), stdout);
        put_cols(s, max, 1);
        fputs(reset(), stdout);
        return;
    }
    mbstate_t st = {0};
    int x = 0;
    while (*s) {
        if (*s == '\033' && s[1] == '[') {
            for (s += 2; *s && !isalpha((unsigned char)*s); s++);
            if (*s) s++;
            continue;
        }
        wchar_t wc;
        size_t l = mbrtowc(&wc, s, MB_CUR_MAX, &st);
        int cw = 1;
        if (l == (size_t)-1 || l == (size_t)-2) l = 1, memset(&st, 0, sizeof st);
        else cw = wcwidth(wc);
        if (cw < 0) { s += l; continue; }
        if (max >= 0 && x + cw > max) break;
        double tx = w > 1 ? (double)x / (w - 1) : 0, ty = h > 1 ? (double)y / (h - 1) : 0;
        if (*s != ' ')
            fputs(shade(!strcmp(cfg.direction, "horizontal") ? tx : !strcmp(cfg.direction, "vertical") ? ty : (tx + ty) / 2), stdout);
        fwrite(s, 1, l, stdout);
        x += cw;
        s += l;
    }
    fputs(reset(), stdout);
}

static void border(const char *ch, double t) { printf("%s%s%s", shade(t), ch, reset()); }

/* A horizontal box edge, optionally with text set into it. */
static void edge(const char *l, const char *mid, const char *r, int iw, double t, const char *text, int at_end) {
    int span = iw + 2, room = iw - 2;
    int tw = *text && room > 0 ? (width(text) < room ? width(text) : room) : 0;
    int before = !tw ? span : at_end ? span - tw - 3 : 1;
    border(l, t);
    for (int x = 0; x < before; x++) border(mid, span > 1 ? (double)x / (span - 1) : 0);
    if (tw) {
        putchar(' ');
        put_cols(text, tw, 1);
        printf("%s ", reset());
        for (int x = before + tw + 2; x < span; x++) border(mid, (double)x / (span - 1));
    }
    border(r, 1 - t);
}

static const char *group_colour(int g, int n) {
    if (!use_color) return "";
    if (!strcmp(cfg.group_colors, "gradient") && grad.n) return shade(n > 1 ? (double)g / (n - 1) : 0);
    char list[128], *save = NULL, *all[16];
    int count = 0;
    COPY(list, cfg.group_colors);
    for (char *t = strtok_r(list, ", ", &save); t && count < 16; t = strtok_r(NULL, ", ", &save)) all[count++] = t;
    return count ? ansi(all[g % count]) : "";
}

static void group_line(const Line *l, const char **style, int iw) {
    const char *c = group_colour(l->group, l->ngroups);
    if (l->kind == HEAD) {
        int tw = width(l->text), fill = iw - tw - 4 > 0 ? iw - tw - 4 : 0;
        printf("%s%s", c, style[1]);
        repeat(style[5], fill / 2);
        putchar(' ');
        put_cols(l->text, iw - 4, 1);
        putchar(' ');
        repeat(style[5], fill - fill / 2);
        printf("%s%s", style[2], reset());
        return;
    }
    printf("%s%s%s ", c, l->last ? style[3] : style[7], reset());
    printf("%s", c);
    int used = put_cols(l->key, iw - 2, 1);
    fputs(reset(), stdout);
    put_cols(l->text, iw - 2 - used, 1);
    fputs(reset(), stdout);
}

static int render(int delay) {
    const char *styles[][9] = {
        {"rounded", "╭", "╮", "╰", "╯", "─", "│", "├", "┤"}, {"square", "┌", "┐", "└", "┘", "─", "│", "├", "┤"},
        {"double", "╔", "╗", "╚", "╝", "═", "║", "╠", "╣"}, {"heavy", "┏", "┓", "┗", "┛", "━", "┃", "┣", "┫"}};
    const char **box = NULL, **style = styles[1];
    for (size_t i = 0; i < COUNT(styles); i++)
        if (!strcmp(cfg.box, styles[i][0])) box = style = styles[i];
    if (grouped() || !strcmp(cfg.layout, "plain")) box = NULL;

    /* with a box, the title moves into its top edge */
    int start = box && cfg.box_title && ninfo && info[0].title;
    const char *title = start ? info[0].text : "";
    if (start && ninfo > 1 && info[1].rule) start++;
    char foot[256] = "";
    if (box) footer_text(foot, sizeof foot);

    int lw = 0, iw = 0, cols = -1;
    for (int i = 0; i < nlogo; i++) if (width(logo[i]) > lw) lw = width(logo[i]);
    for (int i = start; i < ninfo; i++) {
        int w = width(info[i].text);
        if (info[i].kind == HEAD) w += 8;
        if (info[i].kind == ROW) w += 2 + width(info[i].key);
        if (w > iw) iw = w;
    }
    if (box && *title && width(title) + 2 > iw) iw = width(title) + 2;
    if (*foot && width(foot) + 2 > iw) iw = width(foot) + 2;

    struct winsize ws;
    if (isatty(1) && !ioctl(1, TIOCGWINSZ, &ws) && ws.ws_col) cols = ws.ws_col;
    int stacked = cols > 0 && nlogo && cols - lw - cfg.gap < 36;
    int left = nlogo && !stacked ? lw + cfg.gap : 0;
    if (cols > 0) {
        int room = cols - left - (box ? 4 : 0);
        if (iw > room) iw = room > 0 ? room : 0;
    }

    int printed = 0;
    if (stacked)
        for (int i = 0; i < nlogo; i++, printed++) {
            put_logo(logo[i], i, lw, nlogo, cols);
            putchar('\n');
        }

    int rows = ninfo - start + (box ? 2 : 0);
    int total = !stacked && nlogo > rows ? nlogo : rows;
    int logo_top = stacked ? 0 : (total - nlogo) / 2, info_top = (total - rows) / 2;
    for (int y = 0; y < total; y++, printed++) {
        if (left) {
            int ly = y - logo_top, w = 0;
            if (ly >= 0 && ly < nlogo) put_logo(logo[ly], ly, lw, nlogo, -1), w = width(logo[ly]);
            repeat(" ", left - w);
        }
        int r = y - info_top;
        if (r >= 0 && r < rows) {
            double t = rows > 1 ? (double)r / (rows - 1) : 0;
            int i = r - (box ? 1 : 0) + start;
            if (box && r == 0) edge(box[1], box[5], box[2], iw, t, title, 0);
            else if (box && r == rows - 1) edge(box[3], box[5], box[4], iw, t, foot, 1);
            else if (box && info[i].rule) edge(box[7], box[5], box[8], iw, t, info[i].text, 0);
            else if (info[i].kind != PLAIN) group_line(&info[i], style, iw);
            else {
                if (box) border(box[6], t), putchar(' ');
                int w = 0;
                if (info[i].rule) repeat("─", iw);
                else w = put_cols(info[i].text, iw, 1);
                fputs(reset(), stdout);
                if (box) repeat(" ", iw - w + 1), border(box[6], 1 - t);
            }
        }
        putchar('\n');
        if (delay) fflush(stdout), usleep(delay);
    }
    return printed;
}

static void show(void) {
    struct winsize ws;
    int live = cfg.animate && isatty(1) && !ioctl(1, TIOCGWINSZ, &ws);
    /* redrawing only works if the whole output is still on screen */
    int lines = render(live ? 15000 : 0);
    if (live && lines >= ws.ws_row) live = 0;
    for (int f = 1; live && grad.n && f <= 36; f++) {
        printf("\033[%dA\r", lines);
        phase = f / 18.0;
        if (f == 36) phase = 0;
        render(0);
        fflush(stdout);
        usleep(28000);
    }
}

static void list_themes(void) {
    for (size_t i = 0; i < COUNT(THEMES); i++) {
        apply_theme(THEMES[i].name);
        load_gradient();
        printf("  %-9s", THEMES[i].name);
        for (int x = 0; x < 24; x++) printf("%s█", shade(x / 23.0));
        printf("%s\n", reset());
    }
    puts("\ntry once: goodzfetch -t sunset\nkeep it:  goodzfetch theme sunset");
}

static void json_string(const char *s) {
    putchar('"');
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') putchar('\\');
        putchar(*s);
    }
    putchar('"');
}

static void print_json(void) {
    char v[LEN];
    cfg.bar = 0;
    get_user_host(v, sizeof v);
    printf("{\"title\":");
    json_string(v);
    for (size_t i = 0; i < COUNT(MODS); i++) {
        v[0] = 0;
        MODS[i].fn(v, sizeof v);
        char flat[LEN * 2] = "", *save = NULL;
        for (char *part = strtok_r(v, "\n", &save); part; part = strtok_r(NULL, "\n", &save))
            append(flat, sizeof flat, "%s%s", *flat ? ", " : "", part);
        sanitize(flat);
        printf(",\"%s\":", MODS[i].id);
        json_string(flat);
    }
    puts("}");
}

static void make_parents(char *path) {
    for (char *p = path + 1; *p; p++)
        if (*p == '/') *p = 0, mkdir(path, 0755), *p = '/';
}

static int has_key(const char *line, const char *key) {
    while (isspace((unsigned char)*line)) line++;
    size_t k = strlen(key);
    if (strncmp(line, key, k)) return 0;
    for (line += k; *line == ' ' || *line == '\t'; line++);
    return *line == '=';
}

/* Drops every line for this key, then appends the new one, so the latest choice always wins. */
static int save_setting(const char *key, const char *value) {
    char path[LEN], tmp[LEN + 8], line[LEN];
    config_path(path, sizeof path);
    make_parents(path);
    char *real = realpath(path, NULL);
    const char *target = real ? real : path;
    snprintf(tmp, sizeof tmp, "%s.tmp", target);
    FILE *in = fopen(target, "r"), *out = fopen(tmp, "w");
    if (!out) { perror("goodzfetch"); if (in) fclose(in); free(real); return 0; }
    int newline = 1;
    while (in && fgets(line, sizeof line, in))
        if (!has_key(line, key)) {
            fputs(line, out);
            newline = line[strlen(line) - 1] == '\n';
        }
    if (in) fclose(in);
    if (!newline) fputc('\n', out);
    if (!strcmp(key, "module"))
        for (int i = 0; i < cfg.nmod; i++)
            fprintf(out, "module = %s%s%s\n", cfg.mod[i].id, *cfg.mod[i].label ? "|" : "", cfg.mod[i].label);
    else if (value)
        fprintf(out, "%s = \"%s\"\n", key, value);
    int ok = !fclose(out) && !rename(tmp, target);
    if (!ok) perror("goodzfetch");
    free(real);
    return ok;
}

static int one_of(const char *value, const char *choices) {
    char key[64], all[256];
    snprintf(key, sizeof key, " %s ", value);
    snprintf(all, sizeof all, " %s ", choices);
    return !strchr(value, ' ') && *value && strstr(all, key);
}

static const char *choices_for(const char *key) {
    static char themes[256];
    if (!strcmp(key, "theme")) {
        copy(themes, sizeof themes, "none random");
        for (size_t i = 0; i < COUNT(THEMES); i++) append(themes, sizeof themes, " %s", THEMES[i].name);
        return themes;
    }
    if (!strcmp(key, "layout")) return "box groups plain";
    if (!strcmp(key, "icons")) return "auto off emoji nerd on";
    if (!strcmp(key, "animate") || !strcmp(key, "bar") || !strcmp(key, "box_title")) return "on off";
    if (!strcmp(key, "box")) return "none rounded square double heavy";
    if (!strcmp(key, "direction")) return "vertical horizontal diagonal";
    return NULL;
}

static int change(const char *key, const char *value) {
    const char *keys = "theme layout icons animate logo logo_color accent_color gradient direction key_color "
                       "title_color value_color group_colors separator box box_title box_footer gap bar "
                       "bar_width bar_fill bar_empty";
    if (!one_of(key, keys)) {
        fprintf(stderr, "goodzfetch: no setting called '%s'. Settings: %s\n", key, keys);
        return 1;
    }
    const char *choices = choices_for(key);
    if ((choices && !one_of(value, choices)) || strpbrk(value, "\r\n")) {
        fprintf(stderr, "goodzfetch: %s can be: %s\n", key, choices ? choices : "a single line");
        return 1;
    }
    char absolute[4096];
    if (!strcmp(key, "logo")) {
        int builtin = one_of(value, "auto random none peaks g term");
        for (size_t i = 0; i < COUNT(DISTRO_ART); i++) builtin |= !strcmp(value, DISTRO_ART[i].id);
        if (!builtin) {
            COPY(cfg.logo, value);
            load_logo();
            if (!nlogo) return 1;
            nlogo = 0;
            if (!access(value, R_OK) && realpath(value, absolute)) value = absolute;
        }
    }
    int remove_only = !strcmp(key, "theme") && !strcmp(value, "none");
    if (!save_setting(key, remove_only ? NULL : value)) return 1;
    printf("saved: %s = %s\n", key, value);
    return -1;
}

static int change_module(const char *id, int add) {
    if (find_module(id) < 0 && !one_of(id, "title line break colors")) {
        fprintf(stderr, "goodzfetch: no module called '%s' (see: goodzfetch modules)\n", id);
        return 1;
    }
    int kept = 0, found = 0;
    for (int i = 0; i < cfg.nmod; i++) {
        int match = !strcmp(cfg.mod[i].id, id);
        found |= match;
        if (add || !match) cfg.mod[kept++] = cfg.mod[i];
    }
    cfg.nmod = kept;
    if (add == found) {
        printf("%s is already %s\n", id, add ? "shown" : "hidden");
        return -1;
    }
    if (add) add_module(id);
    if (!save_setting("module", NULL)) return 1;
    printf("saved: %s %s\n", id, add ? "shown" : "hidden");
    return -1;
}

static void list_modules(void) {
    for (size_t k = 0; k < COUNT(MODS); k++) puts(MODS[k].id);
    puts("title\nline\nbreak\ncolors\n\nin the config file also: text|..., cmd|Label|command, group|NAME");
}

static const char *HELP =
    "goodzfetch - system info, your way\n\n"
    "Saved for good:\n"
    "  goodzfetch theme NAME      sunset, ocean, mocha... (none to undo)\n"
    "  goodzfetch layout NAME     box, groups, plain\n"
    "  goodzfetch logo NAME       auto, random, a design name or a file\n"
    "  goodzfetch icons MODE      auto, off, emoji, nerd\n"
    "  goodzfetch animate on|off\n"
    "  goodzfetch show MODULE     add a row (hide MODULE removes it)\n"
    "  goodzfetch set KEY VALUE   any other setting\n"
    "  goodzfetch edit            open the config in your editor\n"
    "  goodzfetch reset           back to defaults (keeps a backup)\n\n"
    "Look things up:\n"
    "  goodzfetch themes | modules | config | help\n\n"
    "Try once, nothing saved:\n"
    "  -t NAME   theme        -l NAME   layout       -a   animate\n"
    "  -s KEY=VALUE           -c FILE   use another config\n"
    "  --json    --no-color   -v";

/* Returns -1 to carry on and print the fetch, otherwise the exit status. */
static int command(int argc, char **argv) {
    const char *cmd = argv[1], *arg = argc > 2 ? argv[2] : NULL;
    char path[LEN];
    config_path(path, sizeof path);
    load_defaults();
    load_config(path);

    if (!strcmp(cmd, "help")) { puts(HELP); return 0; }
    if (!strcmp(cmd, "themes") || (!strcmp(cmd, "theme") && !arg)) {
        if (getenv("NO_COLOR")) use_color = 0;
        list_themes();
        return 0;
    }
    if (!strcmp(cmd, "modules")) { list_modules(); return 0; }
    if (!strcmp(cmd, "config")) {
        printf("%s\n", path);
        FILE *f = fopen(path, "r");
        if (!f) { puts("(nothing saved yet, using defaults)"); return 0; }
        for (int c; (c = fgetc(f)) != EOF;) putchar(c);
        fclose(f);
        return 0;
    }
    if (!strcmp(cmd, "edit")) {
        if (access(path, F_OK) && gen_config()) return 1;
        const char *ed = getenv("VISUAL");
        if (!ed || !*ed) ed = getenv("EDITOR");
        char run[512];
        snprintf(run, sizeof run, "%s \"$1\"", ed && *ed ? ed : "nano");
        execl("/bin/sh", "sh", "-c", run, "sh", path, (char *)NULL);
        perror("goodzfetch");
        return 1;
    }
    if (!strcmp(cmd, "reset")) {
        char bak[LEN + 8];
        snprintf(bak, sizeof bak, "%s.bak", path);
        if (!rename(path, bak)) printf("reset. old config kept at %s\n", bak);
        else puts("already using the defaults");
        return -1;
    }
    if (!strcmp(cmd, "set")) {
        if (argc != 4) { fputs("usage: goodzfetch set KEY VALUE\n", stderr); return 1; }
        return change(argv[2], argv[3]);
    }
    if (one_of(cmd, "theme layout logo icons animate show hide")) {
        if (argc != 3) { fprintf(stderr, "usage: goodzfetch %s NAME (see: goodzfetch help)\n", cmd); return 1; }
        if (!strcmp(cmd, "show") || !strcmp(cmd, "hide")) return change_module(arg, *cmd == 's');
        return change(cmd, arg);
    }
    fprintf(stderr, "goodzfetch: unknown command '%s' (try: goodzfetch help)\n", cmd);
    return 1;
}

int main(int argc, char **argv) {
    setlocale(LC_CTYPE, "");
    if (MB_CUR_MAX == 1) setlocale(LC_CTYPE, "C.UTF-8");

    if (argc > 1 && *argv[1] != '-') {
        int status = command(argc, argv);
        if (status >= 0) return status;
        argc = 1;
    }

    const char *custom = NULL;
    int json = 0, themes = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) { puts(HELP); return 0; }
        if (!strcmp(a, "-v") || !strcmp(a, "--version")) { puts("goodzfetch " VERSION); return 0; }
        if (!strcmp(a, "--gen-config")) return gen_config();
        if (!strcmp(a, "--list-modules")) { list_modules(); return 0; }
        if (!strcmp(a, "--json")) json = 1;
        else if (!strcmp(a, "--no-color")) use_color = 0;
        else if (!strcmp(a, "--themes")) themes = 1;
        else if (!strcmp(a, "-a") || !strcmp(a, "--animate")) continue;
        else if ((!strcmp(a, "-t") || !strcmp(a, "--theme") || !strcmp(a, "-l") || !strcmp(a, "--layout")) && i + 1 < argc) i++;
        else if ((!strcmp(a, "-c") || !strcmp(a, "--config")) && i + 1 < argc) custom = argv[++i];
        else if ((!strcmp(a, "-s") || !strcmp(a, "--set")) && i + 1 < argc) i++;
        else { fprintf(stderr, "goodzfetch: bad argument '%s' (try --help)\n", a); return 1; }
    }
    if (getenv("NO_COLOR")) use_color = 0;

    load_defaults();
    char path[LEN];
    config_path(path, sizeof path);
    if (custom && !load_config(custom)) { fprintf(stderr, "goodzfetch: cannot read %s\n", custom); return 1; }
    if (!custom) load_config(path);
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-a") || !strcmp(a, "--animate")) cfg.animate = 1;
        else if (i + 1 >= argc) continue;
        else if (!strcmp(a, "-s") || !strcmp(a, "--set")) {
            char kv[LEN];
            COPY(kv, argv[++i]);
            set_option(kv);
        } else if (!strcmp(a, "-t") || !strcmp(a, "--theme")) apply_theme(argv[++i]);
        else if (!strcmp(a, "-l") || !strcmp(a, "--layout")) COPY(cfg.layout, argv[++i]);
        else if (!strcmp(a, "-c") || !strcmp(a, "--config")) i++;
    }

    if (themes) { list_themes(); return 0; }
    if (json) { print_json(); return 0; }
    load_gradient();
    load_logo();
    build_info();
    show();
    return 0;
}
