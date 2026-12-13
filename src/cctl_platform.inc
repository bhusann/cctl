/* ========================================================================
 * TUXEDO IOCTL CONSTANTS
 * ======================================================================== */

#define R_CL_WEBCAM_SW  0x8008ED13
#define W_CL_WEBCAM_SW  0x4008EE12

static int webcam_read_tuxedo(void)
{
    int val = 0;
    return (tuxedo_ioctl(R_CL_WEBCAM_SW, &val) < 0) ? -1 : val;
}

static int webcam_write_tuxedo(int enabled)
{
    int val = enabled ? 1 : 0;
    return (tuxedo_ioctl(W_CL_WEBCAM_SW, &val) < 0) ? -1 : 0;
}

/* Find USB device ID for the webcam (class 0x0E or 0xEF with camera keywords).
 * Returns the sysfs device name (e.g. "1-1.2") or NULL. Caller must free. */
static char *find_webcam_usb_id(void)
{
    DIR *d = opendir("/sys/bus/usb/devices");
    if (!d) return NULL;

    struct dirent *ent;
    char path[512];
    char *result = NULL;

    while ((ent = readdir(d)) != NULL) {
        /* Skip interfaces (contain ':') */
        if (strchr(ent->d_name, ':'))
            continue;

        /* Check bDeviceClass */
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/bDeviceClass",
                 ent->d_name);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        char class_buf[16] = {0};
        ssize_t n = read(fd, class_buf, sizeof(class_buf) - 1);
        close(fd);
        if (n <= 0) continue;
        for (char *p = class_buf; *p; p++) if (*p == '\n' || *p == '\r') *p = '\0';

        int is_video = (strcmp(class_buf, "0e") == 0 || strcmp(class_buf, "14") == 0);
        int is_misc  = (strcmp(class_buf, "ef") == 0 || strcmp(class_buf, "239") == 0);
        if (!is_video && !is_misc) continue;

        /* Check product string for camera keywords */
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/product",
                 ent->d_name);
        fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        char prod_buf[256] = {0};
        n = read(fd, prod_buf, sizeof(prod_buf) - 1);
        close(fd);
        if (n > 0) {
            for (char *p = prod_buf; *p; p++) *p = (char)tolower((unsigned char)*p);
            if (strstr(prod_buf, "camera") || strstr(prod_buf, "webcam") ||
                strstr(prod_buf, "video") || strstr(prod_buf, "chicony")) {
                free(result);
                result = strdup(ent->d_name);
                break;
            }
        }

        /* If video class but no product match, still accept */
        if (is_video && !result) {
            result = strdup(ent->d_name);
        }
    }
    closedir(d);
    return result;
}

/* Enumerate a USB device's interface names (contain ':'), e.g. "1-8:1.0".
 * Stores up to max entries into ifnames. Returns count, or -1 if the
 * device directory is unreadable. */
static int webcam_list_interfaces(const char *dev_id, char ifnames[][256], int max)
{
    char dirpath[512];
    snprintf(dirpath, sizeof(dirpath), "/sys/bus/usb/devices/%s", dev_id);
    DIR *d = opendir(dirpath);
    if (!d) return -1;

    int cnt = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && cnt < max) {
        if (!strchr(ent->d_name, ':'))
            continue; /* regular attributes, not interfaces */
        snprintf(ifnames[cnt], sizeof(ifnames[cnt]), "%s", ent->d_name);
        cnt++;
    }
    closedir(d);
    return cnt;
}

/* 1 if this interface is currently claimed by driver `drv` (e.g. "uvcvideo"). */
static int iface_driver_is(const char *dev_id, const char *ifname, const char *drv)
{
    char link[540], target[512];
    snprintf(link, sizeof(link), "/sys/bus/usb/devices/%s/%s/driver",
             dev_id, ifname);
    ssize_t n = readlink(link, target, sizeof(target) - 1);
    if (n <= 0) return 0;
    target[n] = '\0';
    const char *base = strrchr(target, '/');
    base = base ? base + 1 : target;
    return strcmp(base, drv) == 0;
}

static int is_webcam_enabled(void)
{
    /* Try tuxedo_io first */
    int val = webcam_read_tuxedo();
    if (val >= 0)
        return val;

    /* Fallback: "on" = at least one camera interface claimed by uvcvideo.
     * The device-level driver link exists either way and says nothing about
     * whether the camera is actually usable. */
    char *usb_id = find_webcam_usb_id();
    if (!usb_id) return -1;

    char ifnames[8][256];
    int cnt = webcam_list_interfaces(usb_id, ifnames, 8);
    int enabled = 0;
    for (int i = 0; cnt > 0 && i < cnt; i++) {
        if (iface_driver_is(usb_id, ifnames[i], "uvcvideo")) {
            enabled = 1;
            break;
        }
    }
    free(usb_id);
    return (cnt < 0) ? -1 : enabled;
}

static int webcam_set(int enabled)
{
    /* Try tuxedo_io first */
    if (access("/dev/tuxedo_io", F_OK) == 0) {
        if (webcam_write_tuxedo(enabled) == 0) {
            cctl_stream_printf("  Webcam: %s (tuxedo_io)%s\n", enabled ? "ON" : "OFF", snapshot_applied_tag());
            return 0;
        }
    }

    /* Fallback: unbind/bind the camera's INTERFACES on uvcvideo.
     * The generic USB *device* driver's drivers/usb/{bind,unbind} is a
     * silent no-op here: the interfaces stay claimed by uvcvideo and the
     * camera keeps streaming either way. The disable switch is unbinding
     * e.g. "1-8:1.0" from uvcvideo. */
    char *usb_id = find_webcam_usb_id();
    if (!usb_id) {
        cctl_stream_fprintf(stderr, "Error: No webcam USB device found\n");
        return -1;
    }

    char ifnames[8][256];
    int cnt = webcam_list_interfaces(usb_id, ifnames, 8);
    if (cnt <= 0) {
        cctl_stream_fprintf(stderr, "Error: Webcam USB device exposes no interfaces\n");
        free(usb_id);
        return -1;
    }

    int bound[8] = {0};
    int currently_enabled = 0;
    for (int i = 0; i < cnt; i++) {
        bound[i] = iface_driver_is(usb_id, ifnames[i], "uvcvideo");
        if (bound[i]) currently_enabled = 1;
    }
    free(usb_id);

    if (enabled == currently_enabled) {
        cctl_stream_printf("  Webcam: already %s\n", enabled ? "ON" : "OFF");
        return 0;
    }

    char op_path[160];
    snprintf(op_path, sizeof(op_path), "/sys/bus/usb/drivers/uvcvideo/%s",
             enabled ? "bind" : "unbind");
    int fd = open(op_path, O_WRONLY);
    if (fd < 0) {
        cctl_stream_fprintf(stderr, "Error: Failed to open %s: %s\n", op_path, strerror(errno));
        if (errno == ENOENT)
            cctl_stream_fprintf(stderr, "       (uvcvideo kernel module not loaded?)\n");
        return -1;
    }

    int attempted = 0, done = 0, last_err = 0;
    for (int i = 0; i < cnt; i++) {
        if (enabled == bound[i]) continue; /* already in the wanted state */
        attempted++;
        if (write(fd, ifnames[i], strlen(ifnames[i])) < 0)
            last_err = errno;
        else
            done++;
    }
    close(fd);

    if (attempted > 0 && done == 0) {
        cctl_stream_fprintf(stderr, "Error: Failed to %s webcam: %s\n",
                enabled ? "bind" : "unbind", strerror(last_err));
        return -1;
    }

    cctl_stream_printf("  Webcam: %s (USB)%s\n", enabled ? "ON" : "OFF", snapshot_applied_tag());
    return 0;
}

static int webcam_toggle(void)
{
    int current = is_webcam_enabled();
    if (current < 0) {
        cctl_stream_fprintf(stderr, "Error: Cannot detect webcam state\n");
        return -1;
    }
    return webcam_set(!current);
}

/* ========================================================================
 * MICROPHONE (amixer Capture switch)
 * ======================================================================== */

/* Find the ALSA HDA Intel PCH card number from /proc/asound/cards.
 * Returns the card number (>= 0) on success, or -1 if not found. */
static int mic_find_card(void)
{
    FILE *fp = fopen("/proc/asound/cards", "r");
    if (!fp) return -1;
    char line[256];
    int card = -1;
    while (fgets(line, sizeof(line), fp)) {
        int num;
        /* Lines look like: " 1 [PCH            ]: HDA-Intel - HDA Intel PCH" */
        if (sscanf(line, " %d", &num) == 1 && strstr(line, "HDA-Intel") && strstr(line, "PCH")) {
            card = num;
            break;
        }
    }
    fclose(fp);
    return card;
}

/* Returns 1 = capture on, 0 = off, -1 = unknown (amixer missing or failed).
 * Never guesses: reporting a disabled/unknown mic as ON in `cctl status`
 * would silently mislead the privacy use-case. */
static int mic_is_enabled(void)
{
    if (!command_exists("amixer")) return -1;

    int card = mic_find_card();
    char card_str[16] = {0};
    char buf[1024] = {0};
    char *const args_card[] = { "amixer", "-c", card_str, "sget", "Capture", NULL };
    char *const args_def[] = { "amixer", "sget", "Capture", NULL };
    if (card >= 0)
        snprintf(card_str, sizeof(card_str), "%d", card);

    if (run(card >= 0 ? args_card : args_def, RUN_CAPTURE, buf, sizeof(buf)) != 0)
        return -1;

    char *p = strstr(buf, "Front Left:");
    if (!p) p = buf;
    if (strstr(p, "[on]")) return 1;
    if (strstr(p, "[off]")) return 0;
    return -1;
}

static int mic_set(int enabled)
{
    if (!command_exists("amixer")) {
        cctl_stream_fprintf(stderr, "Error: amixer not found (install alsa-utils)\n");
        return -1;
    }
    const char *verb = enabled ? "cap" : "nocap";
    int card = mic_find_card();
    int rc;

    /* Toggle master capture switch — this gates all mic inputs (internal +
     * headphone) regardless of which source the HDA codec mux has selected. */
    if (card >= 0) {
        char card_str[16];
        snprintf(card_str, sizeof(card_str), "%d", card);
        char *const args[] = { "amixer", "-c", card_str, "sset", "Capture", (char *)verb, NULL };
        rc = run(args, RUN_SILENT, NULL, 0);
    } else {
        char *const args[] = { "amixer", "sset", "Capture", (char *)verb, NULL };
        rc = run(args, RUN_SILENT, NULL, 0);
    }
    if (rc != 0) {
        cctl_stream_fprintf(stderr, "Error: amixer failed (is alsa installed?)\n");
        return -1;
    }
    cctl_stream_printf("  Laptop internal microphone: %s%s\n", enabled ? "ON" : "OFF", snapshot_applied_tag());
    return 0;
}

static int mic_toggle(void)
{
    int current = mic_is_enabled();
    if (current < 0) {
        cctl_stream_fprintf(stderr, "Error: Cannot determine microphone state (amixer missing or failed)\n");
        cctl_stream_fprintf(stderr, "Set it explicitly: cctl mic on  |  cctl mic off\n");
        return -1;
    }
    return mic_set(!current);
}

/* ========================================================================
 * REFRESH RATE (xrandr)
 * ======================================================================== */

/* Parsed per-output state from `xrandr --current` (one entry per connected
 * output, internal panel flagged separately). */
#define MAX_MONITORS 32
#define MAX_DISPLAY_RATES 32

struct display_monitor {
    char name[64];
    int active;                 /* a mode with '*' is currently scanned out */
    int internal;               /* the laptop panel (also when named DP-*) */
    char geometry[64];          /* "WxH" from the output line (framebuffer region) */
    char resolution[64];        /* active mode */
    char current_rate[16];
    char available_rates[MAX_DISPLAY_RATES][16];
    int rate_count;
};

struct display_info {
    /* Priority monitor (internal panel when active), kept for callers that only need one. */
    char output[64];
    int internal;
    char resolution[64];
    char current_resolution[64];
    char current_rate[16];
    char available_rates[MAX_DISPLAY_RATES][16];
    int rate_count;
    /* Every output xrandr reports, in server order. */
    struct display_monitor monitors[MAX_MONITORS];
    int monitor_count;
};

/* Framebuffer region ("WxH") from a connected output line, if one is set. */
static void display_parse_geometry(const char *line, char *out, size_t out_sz)
{
    if (!out_sz) return;
    out[0] = '\0';
    const char *p = strstr(line, " connected");
    if (!p) return;
    p += strlen(" connected");
    while (*p) {
        while (isspace((unsigned char)*p)) p++;
        if (!*p) break;
        char token[64];
        size_t n = 0;
        while (p[n] && !isspace((unsigned char)p[n]) && n + 1 < sizeof(token)) n++;
        memcpy(token, p, n);
        token[n] = '\0';
        int width, height, x, y;
        if (sscanf(token, "%dx%d%*[+-]%d%*[+-]%d", &width, &height, &x, &y) == 4 &&
            width > 0 && height > 0) {
            snprintf(out, out_sz, "%dx%d", width, height);
            return;
        }
        p += n;
    }
}

/* Accept only "<digits>[.<digits>][*|+]" tokens, so verbose mode blocks
 * ("135.000MHz", "(0x6b)", "h:") can never be mistaken for rates. */
static int display_rate_token(const char *tok, char *out, size_t out_sz, int *is_active)
{
    size_t n = 0;
    int digits = 0, dots = 0;
    *is_active = 0;
    while (tok[n]) {
        unsigned char c = (unsigned char)tok[n];
        if (isdigit(c)) {
            digits++;
        } else if (c == '.') {
            if (++dots > 1) return 0;
        } else if (c == '*') {
            *is_active = 1;
        } else if (c != '+') {
            return 0;
        }
        n++;
    }
    if (!digits || n >= out_sz) return 0;
    size_t o = 0;
    for (size_t i = 0; i < n && o + 1 < out_sz; i++) {
        if (isdigit((unsigned char)tok[i]) || tok[i] == '.')
            out[o++] = tok[i];
    }
    out[o] = '\0';
    return o > 0;
}

/* Internal laptop panel by connector name (eDP / LVDS / DSI). */
static int is_internal_panel(const char *output)
{
    if (!output) return 0;
    return strncmp(output, "eDP", 3) == 0 ||
           strncmp(output, "LVDS", 4) == 0 ||
           strncmp(output, "DSI", 3) == 0;
}

/* The NVIDIA proprietary driver exposes the laptop panel as DP-0 once the
 * MUX switches to dGPU-only. mux_running_mode() (from cctl_core.inc) tells us
 * which naming scheme xrandr is using. */
static int query_display_info(struct display_info *info)
{
    /* No fabricated fallbacks: every field must come from a real xrandr
     * parse. Hardcoded defaults (eDP-1 / 2560x1440 / 60.00) would make
     * `status`/`rr` show and act on invented values whenever parsing found
     * nothing — most visibly under XWayland. */
    memset(info, 0, sizeof(*info));

    char output[65536];
    char *const xrandr_args[] = { "xrandr", "--current", NULL };
    if (run(xrandr_args, RUN_CAPTURE, output, sizeof(output)) != 0)
        return -1;
    size_t output_len = strlen(output);
    if (output_len == 0) return -1;
    FILE *fp = fmemopen(output, output_len, "r");
    if (!fp) return -1;

    char line[512];
    int cur = -1;
    while (fgets(line, sizeof(line), fp)) {
        for (char *p = line; *p; p++) if (*p == '\n' || *p == '\r') *p = '\0';

        /* An output line ends the previous output's mode block. */
        if (line[0] != ' ') {
            cur = -1;
            if (strstr(line, " disconnected")) continue;
            if (!strstr(line, " connected")) continue;
            char name[64];
            if (sscanf(line, "%63s", name) != 1) continue;
            if (info->monitor_count >= MAX_MONITORS) {
                fclose(fp);
                cctl_stream_fprintf(stderr,
                                    "Error: xrandr reported more than %d connected displays; refusing an incomplete display list.\n",
                                    MAX_MONITORS);
                return -1;
            }
            cur = info->monitor_count++;
            snprintf(info->monitors[cur].name,
                     sizeof(info->monitors[cur].name), "%s", name);
            display_parse_geometry(line, info->monitors[cur].geometry,
                                   sizeof(info->monitors[cur].geometry));
            continue;
        }

        if (cur < 0) continue;
        struct display_monitor *m = &info->monitors[cur];

        const char *p = line;
        while (*p == ' ') p++;
        char res[64];
        if (sscanf(p, "%63s", res) != 1) continue;
        int w, h;
        if (sscanf(res, "%dx%d", &w, &h) != 2 || w <= 0 || h <= 0) continue;

        p += strlen(res);
        char rates[MAX_DISPLAY_RATES][16];
        int rc = 0, active = 0;
        char active_rate[16] = "";
        while (*p && rc < MAX_DISPLAY_RATES) {
            while (*p == ' ') p++;
            if (!*p) break;
            char tok[32];
            size_t n = 0;
            while (p[n] && p[n] != ' ' && n + 1 < sizeof(tok)) n++;
            memcpy(tok, p, n);
            tok[n] = '\0';
            p += n;
            char clean[16];
            int act = 0;
            if (!display_rate_token(tok, clean, sizeof(clean), &act))
                continue;
            memcpy(rates[rc], clean, strlen(clean) + 1);
            if (act) {
                active = 1;
                snprintf(active_rate, sizeof(active_rate), "%s", clean);
            }
            rc++;
        }
        while (*p == ' ') p++;
        if (rc == MAX_DISPLAY_RATES && *p) {
            fclose(fp);
            cctl_stream_fprintf(stderr,
                                "Error: xrandr reported more than %d refresh rates for one mode.\n",
                                MAX_DISPLAY_RATES);
            return -1;
        }
        /* Zero parses rates => not a mode line (verbose timing block). */
        if (rc == 0) continue;

        if (active) {
            m->active = 1;
            snprintf(m->resolution, sizeof(m->resolution), "%s", res);
            snprintf(m->current_rate, sizeof(m->current_rate), "%s", active_rate);
            m->rate_count = rc;
            for (int i = 0; i < rc; i++) {
                size_t rate_len = strlen(rates[i]);
                memcpy(m->available_rates[i], rates[i], rate_len + 1);
            }
        }
    }
    fclose(fp);

    if (info->monitor_count == 0) return -1;

    /* Which output is the laptop panel? Prefer an eDP/LVDS/DSI name; in dGPU
     * (MUX) mode the NVIDIA driver renames the panel to DP-0, so the first
     * DP-* output is the panel. The DP-* fallback is gated on the MUX efivar
     * existing (MUX-capable hardware only), so plain desktops or laptops with
     * external DP monitors are never mistaken for a panel. */
    int named_panel = 0;
    for (int i = 0; i < info->monitor_count; i++) {
        if (is_internal_panel(info->monitors[i].name)) {
            info->monitors[i].internal = 1;
            named_panel = 1;
        }
    }
    if (!named_panel && mux_running_mode() == MUX_VAL_DGPU &&
        access(MUX_VAR_PATH, F_OK) == 0) {
        for (int i = 0; i < info->monitor_count; i++) {
            if (strncmp(info->monitors[i].name, "DP-", 3) == 0) {
                info->monitors[i].internal = 1;
                break;
            }
        }
    }

    /* Priority: an active internal panel (even when not primary), else the
     * first active monitor. Inactive connected outputs are parsed but never
     * selected, so one panel's modes cannot leak into another's fields. */
    int pri = -1;
    for (int i = 0; i < info->monitor_count; i++) {
        if (info->monitors[i].active && info->monitors[i].internal) {
            pri = i;
            break;
        }
    }
    if (pri < 0) {
        for (int i = 0; i < info->monitor_count; i++) {
            if (info->monitors[i].active) {
                pri = i;
                break;
            }
        }
    }
    if (pri < 0) return -1;

    struct display_monitor *m = &info->monitors[pri];
    char name[64], resolution[64], geometry[64], rate[16];
    snprintf(name, sizeof(name), "%s", m->name);
    snprintf(resolution, sizeof(resolution), "%s", m->resolution);
    snprintf(geometry, sizeof(geometry), "%s", m->geometry);
    snprintf(rate, sizeof(rate), "%s", m->current_rate);
    int rate_count = m->rate_count;

    snprintf(info->output, sizeof(info->output), "%s", name);
    info->internal = m->internal;
    snprintf(info->resolution, sizeof(info->resolution), "%s", resolution);
    snprintf(info->current_resolution, sizeof(info->current_resolution),
             "%s", geometry[0] ? geometry : resolution);
    snprintf(info->current_rate, sizeof(info->current_rate), "%s", rate);
    info->rate_count = rate_count;
    for (int i = 0; i < rate_count; i++)
        memcpy(info->available_rates[i], m->available_rates[i],
               sizeof(info->available_rates[i]));
    return 0;
}

/* Stable numbering for `rr`: the active internal panel is always #1 (even
 * when another monitor is primary), remaining active outputs follow in
 * xrandr order. With no active panel the first active output becomes #1. */
static int display_numbered(struct display_info *info, int *idx, int max)
{
    int n = 0;
    for (int i = 0; i < info->monitor_count && n < max; i++) {
        if (info->monitors[i].active && info->monitors[i].internal)
            idx[n++] = i;
    }
    for (int i = 0; i < info->monitor_count && n < max; i++) {
        if (info->monitors[i].active && !info->monitors[i].internal)
            idx[n++] = i;
    }
    return n;
}

/* 1-based display number -> monitor index, or -1. */
static int display_monitor_by_number(struct display_info *info, int num)
{
    int idx[MAX_MONITORS];
    int n = display_numbered(info, idx, MAX_MONITORS);
    if (num < 1 || num > n) return -1;
    return idx[num - 1];
}

static int command_exists(const char *cmd)
{
    if (strchr(cmd, '/'))
        return access(cmd, X_OK) == 0;

    const char *path = getenv("PATH");
    if (!path) path = "/usr/bin:/bin:/usr/local/bin";

    char pbuf[PATH_MAX];
    strncpy(pbuf, path, sizeof(pbuf) - 1);
    pbuf[sizeof(pbuf) - 1] = '\0';

    char *dir = strtok(pbuf, ":");
    while (dir) {
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", dir, cmd);
        if (access(full, X_OK) == 0)
            return 1;
        dir = strtok(NULL, ":");
    }
    return 0;
}

/* Shared editor launcher for editconf and fan-curve create/edit. The editor
 * always runs as the invoking user, even when cctl itself was elevated with
 * sudo; only the parent process keeps root for validated installation. */
static const char *cctl_pick_editor(void)
{
    const char *editor = getenv("SUDO_EDITOR");
    if (!editor || !*editor) editor = getenv("VISUAL");
    if (!editor || !*editor) editor = getenv("EDITOR");
    if (!editor || !*editor) {
        if (command_exists("nano")) editor = "nano";
        else if (command_exists("micro")) editor = "micro";
    }
    return editor;
}

static int cctl_run_editor_as_user(const char *path, char *err, size_t err_sz)
{
    const char *editor = cctl_pick_editor();
    if (!editor || !*editor) {
        snprintf(err, err_sz,
                 "no editor configured and neither nano nor micro is installed; "
                 "set SUDO_EDITOR, VISUAL, or EDITOR");
        return -1;
    }

    wordexp_t we = {0};
    int wr = wordexp(editor, &we, WRDE_NOCMD);
    if (wr != 0 || we.we_wordc == 0) {
        if (wr == WRDE_NOSPACE) wordfree(&we);
        snprintf(err, err_sz, "invalid editor command");
        return -1;
    }

    char **args = calloc(we.we_wordc + 2, sizeof(*args));
    if (!args) {
        wordfree(&we);
        snprintf(err, err_sz, "out of memory");
        return -1;
    }
    for (size_t i = 0; i < we.we_wordc; i++)
        args[i] = we.we_wordv[i];
    args[we.we_wordc] = (char *)path;
    args[we.we_wordc + 1] = NULL;

    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (pid < 0) {
        snprintf(err, err_sz, "could not start editor: %s", strerror(errno));
        free(args);
        wordfree(&we);
        return -1;
    }
    if (pid == 0) {
        uid_t uid = cctl_invoking_uid();
        if (geteuid() == 0 && uid != 0) {
            gid_t gid = cctl_invoking_gid(uid);
            struct passwd *pw = getpwuid(uid);
            char home[PATH_MAX] = "";
            char name[256] = "";
            char shell[PATH_MAX] = "";
            if (pw) {
                if (pw->pw_dir)
                    snprintf(home, sizeof(home), "%s", pw->pw_dir);
                if (pw->pw_name)
                    snprintf(name, sizeof(name), "%s", pw->pw_name);
                if (pw->pw_shell)
                    snprintf(shell, sizeof(shell), "%s", pw->pw_shell);
            }
            if (setgroups(0, NULL) != 0 ||
                setresgid(gid, gid, gid) != 0 ||
                setresuid(uid, uid, uid) != 0)
                _exit(126);
            if (home[0]) setenv("HOME", home, 1);
            if (name[0]) {
                setenv("USER", name, 1);
                setenv("LOGNAME", name, 1);
            }
            if (shell[0]) setenv("SHELL", shell, 1);
        }
        execvp(args[0], args);
        _exit(127);
    }

    int status = 0;
    pid_t waited;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);

    free(args);
    wordfree(&we);

    if (waited < 0) {
        snprintf(err, err_sz, "could not wait for editor: %s", strerror(errno));
        return -1;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        snprintf(err, err_sz, "editor exited with status %d",
                 WIFEXITED(status) ? WEXITSTATUS(status) : 1);
        return -1;
    }
    return 0;
}

/* Fast check: native X11 only — DISPLAY set AND xrandr present AND not a
 * Wayland session (WAYLAND_DISPLAY stays set when Xwayland provides a fake
 * DISPLAY, which is how the README's "X11 only" rule is actually honored). */
static int has_display_support(void)
{
    const char *disp = getenv("DISPLAY");
    if (!disp || !*disp) return 0;
    if (getenv("WAYLAND_DISPLAY")) return 0;
    return command_exists("xrandr");
}

/* Returns 1 if running in an X11 session with xrandr working and an active rate detected. */
static int is_x11_xrandr_available(struct display_info *out_info)
{
    if (!has_display_support()) return 0;

    struct display_info info;
    if (query_display_info(&info) < 0) return 0;
    if (info.current_rate[0] == '\0') return 0;

    if (out_info) *out_info = info;
    return 1;
}

/* mon == 0 selects the priority display (#1); otherwise the numbered one. */
static int rr_set_ext_on(int mon, const char *rate, const char *extra_note)
{
    /* Validate rate: must be digits and at most one dot */
    for (const char *p = rate; *p; p++) {
        if (!isdigit((unsigned char)*p) && *p != '.') {
            cctl_stream_fprintf(stderr, "Error: Invalid refresh rate '%s'\n", rate);
            return -1;
        }
    }

    struct display_info info;
    if (query_display_info(&info) < 0) {
        cctl_stream_fprintf(stderr, "Error: failed to query display info\n");
        return -1;
    }

    int target = (mon > 0) ? mon : 1;
    int ti = display_monitor_by_number(&info, target);
    if (ti < 0) {
        cctl_stream_fprintf(stderr, "Error: no display #%d (run 'cctl rr' to list displays)\n",
                target);
        return -1;
    }

    char output[64], resolution[64];
    snprintf(output, sizeof(output), "%s", info.monitors[ti].name);
    snprintf(resolution, sizeof(resolution), "%s", info.monitors[ti].resolution);

    char *const args[] = {
        "xrandr", "--output", output, "--mode", resolution,
        "--rate", (char *)rate, NULL
    };
    if (run(args, RUN_SILENT, NULL, 0) != 0) {
        cctl_stream_fprintf(stderr, "Error: Failed to set display #%d (%s) to %sHz\n",
                target, output, rate);
        return -1;
    }

    const char *live_rate = rate;
    if (query_display_info(&info) == 0) {
        int ni = display_monitor_by_number(&info, target);
        if (ni >= 0 && info.monitors[ni].current_rate[0])
            live_rate = info.monitors[ni].current_rate;
    }
    if (extra_note && *extra_note)
        cctl_stream_printf("  Refresh rate: %sHz on %s %s%s\n", live_rate, output,
               extra_note, snapshot_applied_tag());
    else
        cctl_stream_printf("  Refresh rate: %sHz on %s%s\n", live_rate, output,
               snapshot_applied_tag());
    return 0;
}

static int rr_set_ext(const char *rate, const char *extra_note)
{
    return rr_set_ext_on(0, rate, extra_note);
}

static int rr_set(const char *rate)
{
    return rr_set_ext(rate, NULL);
}

static int rr_extreme_index(const struct display_info *info, int highest)
{
    int idx = -1;
    double value = 0.0;
    for (int i = 0; i < info->rate_count; i++) {
        double candidate = strtod(info->available_rates[i], NULL);
        if (!isfinite(candidate) || candidate <= 0.0) continue;
        if (idx < 0 || (highest ? candidate > value : candidate < value)) {
            value = candidate;
            idx = i;
        }
    }
    return idx >= 0 ? idx : 0;
}

/* Index of the supported rate closest to target (equivalent to midpoint
 * thresholds between sorted rates for any rate_count >= 1). */
static int rr_closest_index(const struct display_info *info, double target)
{
    int best_idx = -1;
    double best_diff = 0.0;
    for (int i = 0; i < info->rate_count; i++) {
        double candidate = strtod(info->available_rates[i], NULL);
        if (!isfinite(candidate) || candidate <= 0.0) continue;
        double diff = fabs(candidate - target);
        if (best_idx < 0 || diff < best_diff - 1e-9) {
            best_diff = diff;
            best_idx = i;
        }
    }
    return best_idx >= 0 ? best_idx : 0;
}

/* Resolve a plain numeric refresh rate against the internal display's live
 * xrandr rate list. Returns 1 and writes the nearest supported rate when it is
 * not an exact match; returns 0 when unchanged (exact match, keyword, or no panel). */
static int resolve_internal_refresh_rate_with_info(const struct display_info *info,
                                                   const char *rate_str,
                                                   char *out, size_t out_sz)
{
    if (!info || !info->internal || info->rate_count == 0)
        return 0;
    if (!rate_str || !*rate_str || strcmp(rate_str, "skip") == 0 ||
        strcmp(rate_str, "lowest") == 0 || strcmp(rate_str, "highest") == 0)
        return 0;

    char *end = NULL;
    errno = 0;
    double req = strtod(rate_str, &end);
    if (errno != 0 || end == rate_str || *end != '\0' || !isfinite(req) || req <= 0.0)
        return 0;

    int idx = rr_closest_index(info, req);
    const char *avail_str = info->available_rates[idx];
    double avail = strtod(avail_str, NULL);
    if (!isfinite(avail) || avail <= 0.0 || fabs(avail - req) < 0.05)
        return 0;

    int n = snprintf(out, out_sz, "%s", avail_str);
    return (n > 0 && (size_t)n < out_sz) ? 1 : 0;
}

static int profile_apply_refresh_rate(const struct profile_def *p)
{
    if (!p || !p->rr || !*p->rr || strcmp(p->rr, "skip") == 0)
        return 0;

    if (!has_display_support())
        return 0;

    struct display_info info;
    if (!is_x11_xrandr_available(&info) || info.rate_count == 0)
        return 0;

    /* Profiles only ever touch the internal panel, even in clamshell where
     * an external display would otherwise become the priority output. */
    if (!info.internal)
        return 0;

    int lowest = strcmp(p->rr, "lowest") == 0;
    int highest = strcmp(p->rr, "highest") == 0;
    if (lowest || highest) {
        int idx = rr_extreme_index(&info, highest);
        const char *note = (lowest && strcmp(p->name, "powersave") == 0)
            ? "(you can change refresh rate in this mode using cctl rr)"
            : NULL;
        return rr_set_ext(info.available_rates[idx], note);
    }

    return rr_set_ext(p->rr, NULL);
}

static int rr_list(void)
{
    struct display_info info;
    if (query_display_info(&info) < 0) {
        cctl_stream_fprintf(stderr, "Error: xrandr not available or failed to parse\n");
        return -1;
    }

    int idx[MAX_MONITORS];
    int n = display_numbered(&info, idx, MAX_MONITORS);

    cctl_stream_printf("%sDisplays:%s\n", C_YLW, C_RST);
    for (int k = 0; k < n; k++) {
        struct display_monitor *m = &info.monitors[idx[k]];
        char resbuf[96];
        if (m->geometry[0] && strcmp(m->geometry, m->resolution) != 0)
            snprintf(resbuf, sizeof(resbuf), "%s (scaled from %s)",
                     m->geometry, m->resolution);
        else
            snprintf(resbuf, sizeof(resbuf), "%s", m->resolution);
        cctl_stream_printf("  %s#%d%s  %s%-10s%s %-11s %s%sHz%s\n",
               C_BLD, k + 1, C_RST,
               C_CYN, m->name, C_RST,
               resbuf,
               C_GRN, m->current_rate, C_RST);
        cctl_stream_printf("       %sRates:%s", C_CYN, C_RST);
        for (int i = 0; i < m->rate_count; i++) {
            cctl_stream_printf("  %s%s%s%s", C_CYN, m->available_rates[i], C_RST,
                   strcmp(m->available_rates[i], m->current_rate) == 0
                       ? " (current)" : "");
        }
        cctl_stream_putchar('\n');
    }

    int inactive = 0;
    for (int i = 0; i < info.monitor_count; i++) {
        if (info.monitors[i].active) continue;
        if (!inactive++) cctl_stream_printf("\n%sConnected (inactive):%s\n", C_YLW, C_RST);
        cctl_stream_printf("  %s%-10s%s  %sno mode set%s\n", C_CYN, info.monitors[i].name,
               C_RST, C_DIM, C_RST);
    }

    cctl_stream_printf("\n%sUsage:%s %scctl rr <rate | toggle> [#N]%s\n",
           C_BLD, C_RST, C_CYN_BLD, C_RST);
    cctl_stream_printf("       %scctl rr 60 --2%s   (display #2, closest rate is applied)\n",
           C_CYN, C_RST);
    return 0;
}

/* Does a Linux CPU list ("0-3,8,10-11") contain cpu? */
static int cpu_list_contains(const char *list, int cpu)
{
    const char *p = list;
    while (p && *p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;

        char *end = NULL;
        long first = strtol(p, &end, 10);
        if (end == p) break;
        long last = first;
        p = end;

        while (*p == ' ' || *p == '\t') p++;
        if (*p == '-') {
            p++;
            last = strtol(p, &end, 10);
            if (end == p) break;
            p = end;
        }
        if (cpu >= first && cpu <= last) return 1;
        while (*p && *p != ',') p++;
    }
    return 0;
}

/* Detect E-cores from the kernel's hybrid CPU lists. Frequency-based
 * classification misclassifies low-clocked P-cores and non-hybrid systems. */
static int is_cpu_e_core(int cpu_num)
{
    static int8_t e_core_cache[256];
    static int cache_initialized = 0;

    if (!cache_initialized) {
        char list[1024];
        int have_list = read_sysfs_str("/sys/devices/cpu_atom/cpus",
                                       list, sizeof(list)) >= 0;
        if (!have_list)
            have_list = read_sysfs_str("/sys/devices/cpu_lowpower/cpus",
                                       list, sizeof(list)) >= 0;

        for (int i = 0; i < 256; i++)
            e_core_cache[i] = (have_list && cpu_list_contains(list, i)) ? 1 : 0;
        cache_initialized = 1;
    }

    if (cpu_num >= 0 && cpu_num < 256)
        return e_core_cache[cpu_num];
    return 0;
}

/* Pin current process to up to 2 E-cores (keeps off P-cores on hybrid CPUs).
 * Only useful for long-running worker loops (fan-curve worker, kbe daemon);
 * not every launch. */
static void pin_to_e_cores(void)
{
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    int pinned = 0;
    int max_cpus = (int)sysconf(_SC_NPROCESSORS_CONF);
    if (max_cpus <= 0) max_cpus = 64;

    for (int i = 0; i < max_cpus && pinned < 2; i++) {
        if (i >= CPU_SETSIZE) continue;
        if (is_cpu_e_core(i)) {
            CPU_SET((unsigned)i, &cpuset);
            pinned++;
        }
    }
    if (pinned > 0)
        sched_setaffinity(0, sizeof(cpuset), &cpuset);
}

/* ========================================================================
 * STATUS
 * ======================================================================== */

/* The EC profile code comes from the tuxedo_io cache first, and falls
 * back to cctl's self-recorded /run/cctl/mode entry when a non-custom or official driver
 * without the cache ioctl is loaded. The TCC offset is never used to
 * identify the EC code anywhere. Returns 0-3, or -1 when cleared or
 * unavailable; *cache_cleared (when given) is set only when tuxedo_io
 * succeeded and explicitly returned -1 (fresh boot/module reload). */
static int cctl_ec_code_lookup(int *cache_cleared, int *prochot_c,
                               int *from_self_record)
{
    if (cache_cleared) *cache_cleared = 0;
    if (prochot_c) *prochot_c = -1;
    if (from_self_record) *from_self_record = 0;

    int ec_code = -1;
    int io_cache_cleared = 0;
    int saved_errno = 0;
    int profile_fd = tuxedo_open_clevo_ro();
    if (profile_fd >= 0) {
        if (tuxedo_io_is_custom(profile_fd)) {
            /* R_CL_PERF_PROFILE encodes an 8-byte _IOR size while the driver
             * writes a 32-bit int; use 8-byte storage and a -2 sentinel so
             * drivers that leave the buffer untouched don't look cleared. */
            union {
                int32_t code;
                uint64_t raw;
            } last_profile = { .raw = 0 };
            last_profile.code = -2;
            if (ioctl(profile_fd, R_CL_PERF_PROFILE, &last_profile) == 0) {
                if (last_profile.code >= 0 && last_profile.code <= 3)
                    ec_code = last_profile.code;
                else if (last_profile.code == -1)
                    io_cache_cleared = 1;
            } else {
                saved_errno = errno;
            }
        } else {
            saved_errno = errno;
        }
        close(profile_fd);
    } else {
        saved_errno = errno;
    }

    if (io_cache_cleared) {
        if (cache_cleared) *cache_cleared = 1;
        return -1;
    }

    if (ec_code < 0) {
        struct mode_runtime_data mode_state;
        if (mode_runtime_read(&mode_state) == 0 &&
            mode_state.ec_code >= 0 && mode_state.ec_code <= 3) {
            ec_code = mode_state.ec_code;
            if (from_self_record) *from_self_record = 1;
        }
    }

    if (ec_code >= 0 && prochot_c)
        *prochot_c = status_prochot_temp_from_ec_code(ec_code);
    if (ec_code < 0 && saved_errno) errno = saved_errno;
    return ec_code;
}

int cctl_ec_code_from_cache(int *cache_cleared, int *prochot_c)
{
    return cctl_ec_code_lookup(cache_cleared, prochot_c, NULL);
}

static const char *status_inferred_mode(int ec_code,
                                        const struct cpu_profile_state *cpu)
{
    if ((ec_code == 3 || ec_code == 2) && cpu->have_governor && cpu->have_epp &&
        strcmp(cpu->governor, "powersave") == 0 &&
        (strcmp(cpu->epp, "power") == 0 || strcmp(cpu->epp, "balance_power") == 0))
        return "powersave (epp induced)";

    if (ec_code == 2 && cpu->have_governor && cpu->have_epp &&
        strcmp(cpu->governor, "performance") == 0 &&
        strcmp(cpu->epp, "performance") == 0)
        return "max (high performance - aggressive)";
    if (ec_code == 2 && cpu->have_governor && cpu->have_epp &&
        strcmp(cpu->governor, "powersave") == 0 &&
        strcmp(cpu->epp, "performance") == 0)
        return "max (high performance - non aggressive)";
    if (ec_code == 2) return "max (high performance)";
    if (ec_code == 1) return "powersave";
    if (ec_code == 0) return "silent";
    if (ec_code == 3 && cpu->have_governor && cpu->have_epp &&
        strcmp(cpu->governor, "performance") == 0 &&
        strcmp(cpu->epp, "performance") == 0)
        return "cpuperf (aggressive)";
    if (ec_code == 3 && cpu->have_governor && cpu->have_epp &&
        strcmp(cpu->governor, "powersave") == 0 &&
        strcmp(cpu->epp, "performance") == 0)
        return "cpuperf (non-aggressive)";
    if (ec_code == 3 && cpu->have_governor && cpu->have_epp &&
        strcmp(cpu->governor, "powersave") == 0 &&
        strcmp(cpu->epp, "balance_performance") == 0)
        return "balanced";
    return "standard mode (profile unclear)";
}

static void row(const char *label, const char *fmt, ...)
{
    char val[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(val, sizeof(val), fmt, ap);
    va_end(ap);
    if (json_output) {
        char key[64];
        snprintf(key, sizeof(key), "%s", label);
        size_t len = strlen(key);
        if (len && key[len - 1] == ':') key[len - 1] = '\0';
        json_field(key, val);
        return;
    }
    int ec_code_row = strcmp(label, "EC Code:") == 0;
    cctl_stream_printf("  %-14s %s%s\n", label, val, ec_code_row ? " **" : "");
}

static void json_field(const char *key, const char *value)
{
    if (!json_output) return;
    if (!json_first_field) cctl_stream_putchar(',');
    json_first_field = 0;
    json_string(key);
    cctl_stream_putchar(':');
    json_string(value);
}

static void json_key(const char *key)
{
    if (!json_output) return;
    if (!json_first_field) cctl_stream_putchar(',');
    json_first_field = 0;
    json_string(key);
    cctl_stream_putchar(':');
}

static void json_field_null(const char *key)
{
    if (!json_output) return;
    json_key(key);
    cctl_stream_puts("null");
}

static void json_field_bool(const char *key, int value)
{
    if (!json_output) return;
    json_key(key);
    cctl_stream_puts(value ? "true" : "false");
}

static void json_field_int(const char *key, long value)
{
    if (!json_output) return;
    json_key(key);
    cctl_stream_printf("%ld", value);
}

static void json_field_num(const char *key, double value, int precision)
{
    if (!json_output) return;
    json_key(key);
    if (precision <= 0)
        cctl_stream_printf("%.0f", value);
    else
        cctl_stream_printf("%.*f", precision, value);
}

static void json_field_rgb(const char *key, int r, int g, int b)
{
    if (!json_output) return;
    json_key(key);
    cctl_stream_printf("[%d,%d,%d]", r, g, b);
}

static void json_field_str_or_null(const char *key, const char *value)
{
    if (!json_output) return;
    if (value)
        json_field(key, value);
    else
        json_field_null(key);
}

static void format_gpu_fan(char *buf, size_t sz, int pct, int rpm)
{
    if (pct == 0 && rpm == 0) {
        snprintf(buf, sz, "%s%3d%%%s duty, %s%4d RPM%s  %s(GPU in D3cold state)%s",
                 C_DIM, pct, C_RST, C_DIM, rpm, C_RST, C_DIM, C_RST);
    } else {
        snprintf(buf, sz, "%s%3d%%%s duty, %s%4d RPM%s",
                 C_CYN, pct, C_RST, C_CYN, rpm, C_RST);
    }
}

static void query_cpu_max_freqs(int *p_max_mhz, int *e_max_mhz)
{
    int p_max = 0, e_max = 0;
    int max_cpus = (int)sysconf(_SC_NPROCESSORS_CONF);
    if (max_cpus <= 0) max_cpus = 64;
    for (int i = 0; i < max_cpus; i++) {
        char path[128];
        if (cpu_sysfs_path(path, sizeof(path), i, "cpufreq/scaling_max_freq") < 0)
            continue;
        long khz = read_sysfs_long(path, -1);
        if (khz <= 0) {
            if (cpu_sysfs_path(path, sizeof(path), i, "cpufreq/cpuinfo_max_freq") < 0)
                continue;
            khz = read_sysfs_long(path, -1);
        }
        if (khz > 0) {
            int mhz = (int)(khz / 1000);
            if (!is_cpu_e_core(i)) {
                if (mhz > p_max) p_max = mhz;
            } else {
                if (mhz > e_max) e_max = mhz;
            }
        }
    }
    *p_max_mhz = p_max;
    *e_max_mhz = e_max;
}

static int s_status_mode_has_aggressive = 0;
static int s_status_ec_fallback_mode = 0;

static void status_system(void)
{
    char buf[128] = {0};

    /* EC code only from the tuxedo_io cache; never from the TCC offset
     * (manually changeable via cctl tcc). The live TCC offset is read
     * solely for the TCC Target display below. A -1 cache reply means
     * fresh boot/module reload (cache cleared): Mode shows EC default
     * and the EC code stays unknown. */
    struct mode_runtime_data mode_state;
    int have_mode_state = mode_runtime_read(&mode_state) == 0;
    int live_tcc_offset = -1;
    (void)read_tcc_offset(&live_tcc_offset);
    struct cpu_profile_state cpu_profile;
    read_cpu_profile(&cpu_profile);

    int cache_cleared = 0, from_self_record = 0;
    int cache_code = cctl_ec_code_lookup(&cache_cleared, NULL, &from_self_record);
    int status_ec_code = cache_code;
    s_status_ec_fallback_mode = from_self_record || (status_ec_code < 0 && !cache_cleared);
    if (status_ec_code >= 0) {
        const char *mode = status_inferred_mode(status_ec_code, &cpu_profile);
        if (strstr(mode, "aggressive"))
            s_status_mode_has_aggressive = 1;
        if (json_output) {
            json_field("mode", mode);
            json_field_int("ec_code", status_ec_code);
            json_field("ec_profile", gpu_profile_name(status_ec_code));
            if (live_tcc_offset >= 0) {
                json_field_int("tcc_offset_c", live_tcc_offset);
                json_field_int("tcc_target_c", TCC_TARGET_MAX_C - live_tcc_offset);
            } else {
                json_field_null("tcc_offset_c");
                json_field_null("tcc_target_c");
            }
            json_field("ec_code_source",
                       from_self_record ? "cctl_record" : "tuxedo_io_cache");
        } else {
            row("Mode:", "%s%s%s", C_CYN, mode, C_RST);
            row("EC Code:", "%s%s%s (%d; %s)", C_CYN,
                gpu_profile_name(cache_code), C_RST, cache_code,
                from_self_record ? "cctl record" : "tuxedo_io cache");
        }
    } else {
        if (json_output) {
            if (cache_cleared)
                json_field("mode", "EC default");
            else
                json_field_null("mode");
            json_field_null("ec_code");
            json_field_null("ec_profile");
            if (live_tcc_offset >= 0) {
                json_field_int("tcc_offset_c", live_tcc_offset);
                json_field_int("tcc_target_c", TCC_TARGET_MAX_C - live_tcc_offset);
            } else {
                json_field_null("tcc_offset_c");
                json_field_null("tcc_target_c");
            }
            if (cache_cleared)
                json_field("ec_code_source", "tuxedo_io_cache_cleared");
            else
                json_field_null("ec_code_source");
        } else if (cache_cleared) {
            row("Mode:", "%sEC default%s", C_CYN, C_RST);
            row("EC Code:", "%sunknown (fresh boot: tuxedo_io cache cleared)%s", C_DIM, C_RST);
        } else {
            row("Mode:", "%sunknown (no tuxedo_io cache or cctl record)%s", C_DIM, C_RST);
            row("EC Code:", "%sunknown (no tuxedo_io cache or cctl record)%s", C_DIM, C_RST);
        }
    }

    char core_clock[64], mem_clock[64];
    if (have_mode_state && mode_state.core_clock_known) {
        if (mode_state.core_clock_set)
            snprintf(core_clock, sizeof(core_clock), "%d-%d MHz",
                     mode_state.core_clock_min, mode_state.core_clock_max);
        else
            snprintf(core_clock, sizeof(core_clock), "reset/unlocked");
    } else {
        snprintf(core_clock, sizeof(core_clock), "--");
    }
    if (have_mode_state && mode_state.mem_clock_known) {
        if (mode_state.mem_clock_set)
            snprintf(mem_clock, sizeof(mem_clock), "%d-%d MHz",
                     mode_state.mem_clock_min, mode_state.mem_clock_max);
        else
            snprintf(mem_clock, sizeof(mem_clock), "reset/unlocked");
    } else {
        snprintf(mem_clock, sizeof(mem_clock), "--");
    }
    /* 2. Turbo + Governor + EPP */
    int turbo_val = -1;
    if (read_sysfs_str(TURBO_PATH, buf, sizeof(buf)) >= 0)
        turbo_val = atoi(buf);

    if (json_output) {
        if (turbo_val == 0 || turbo_val == 1)
            json_field_bool("turbo_enabled", turbo_val == 0);
        else
            json_field_null("turbo_enabled");
        json_field_str_or_null("governor", cpu_profile.have_governor ? cpu_profile.governor : NULL);
        json_field_str_or_null("epp", cpu_profile.have_epp ? cpu_profile.epp : NULL);
    } else {
        row("CPU Profile:", "Turbo %s%s%s, gov: %s%s%s, epp: %s%s%s",
            turbo_val == 0 ? C_GRN : (turbo_val == 1 ? C_RED : C_DIM),
            turbo_val == 0 ? "ON" : (turbo_val == 1 ? "OFF" : "N/A"), C_RST,
            cpu_profile.have_governor ? C_CYN : C_DIM,
            cpu_profile.have_governor ? cpu_profile.governor : "N/A", C_RST,
            cpu_profile.have_epp ? C_CYN : C_DIM,
            cpu_profile.have_epp ? cpu_profile.epp : "N/A", C_RST);
    }

    /* 3. RAPL PL1 and PL2 */
    long pl1_uw = read_sysfs_long("/sys/class/powercap/intel-rapl:0/constraint_0_power_limit_uw", -1);
    long pl2_uw = read_sysfs_long("/sys/class/powercap/intel-rapl:0/constraint_1_power_limit_uw", -1);
    if (json_output) {
        if (pl1_uw >= 0) json_field_int("pl1_w", pl1_uw / 1000000);
        else json_field_null("pl1_w");
        if (pl2_uw >= 0) json_field_int("pl2_w", pl2_uw / 1000000);
        else json_field_null("pl2_w");
    } else if (pl1_uw >= 0 && pl2_uw >= 0)
        row("RAPL Limits:", "PL1 %s%ldW%s, PL2 %s%ldW%s", C_CYN, pl1_uw / 1000000, C_RST, C_CYN, pl2_uw / 1000000, C_RST);
    else if (pl1_uw >= 0)
        row("RAPL Limits:", "PL1 %s%ldW%s, PL2 %sN/A%s", C_CYN, pl1_uw / 1000000, C_RST, C_DIM, C_RST);
    else if (pl2_uw >= 0)
        row("RAPL Limits:", "PL1 %sN/A%s, PL2 %s%ldW%s", C_DIM, C_RST, C_CYN, pl2_uw / 1000000, C_RST);
    else
        row("RAPL Limits:", "%sN/A%s", C_DIM, C_RST);

    /* 3b. TCC target temperature (target = 100 - live TCC offset) */
    if (!json_output) {
        if (live_tcc_offset >= 0)
            row("TCC Target:", "%s%d°C%s (offset %d)", C_CYN,
                TCC_TARGET_MAX_C - live_tcc_offset, C_RST, live_tcc_offset);
        else
            row("TCC Target:", "%sN/A%s", C_DIM, C_RST);
    }

    /* 4. Current max CPU frequency for P-Core and E-Core */
    int p_max = 0, e_max = 0;
    query_cpu_max_freqs(&p_max, &e_max);
    if (json_output) {
        if (p_max > 0) json_field_int("p_core_max_mhz", p_max);
        else json_field_null("p_core_max_mhz");
        if (e_max > 0) json_field_int("e_core_max_mhz", e_max);
        else json_field_null("e_core_max_mhz");
    } else if (p_max > 0 && e_max > 0)
        row("CPU Max Freq:", "P-Core %s%d MHz%s, E-Core %s%d MHz%s", C_CYN, p_max, C_RST, C_CYN, e_max, C_RST);
    else if (p_max > 0)
        row("CPU Max Freq:", "P-Core %s%d MHz%s", C_CYN, p_max, C_RST);
    else if (e_max > 0)
        row("CPU Max Freq:", "E-Core %s%d MHz%s", C_CYN, e_max, C_RST);
    else
        row("CPU Max Freq:", "%sN/A%s", C_DIM, C_RST);

    if (json_output) {
        if (have_mode_state && mode_state.core_clock_known && mode_state.core_clock_set) {
            json_field_int("gpu_core_clock_min_mhz", mode_state.core_clock_min);
            json_field_int("gpu_core_clock_max_mhz", mode_state.core_clock_max);
        } else {
            json_field_null("gpu_core_clock_min_mhz");
            json_field_null("gpu_core_clock_max_mhz");
        }
        json_field("gpu_core_clock_state",
                   !have_mode_state || !mode_state.core_clock_known ? "unknown" :
                   mode_state.core_clock_set ? "set" : "reset");
        if (have_mode_state && mode_state.mem_clock_known && mode_state.mem_clock_set) {
            json_field_int("gpu_memory_clock_min_mhz", mode_state.mem_clock_min);
            json_field_int("gpu_memory_clock_max_mhz", mode_state.mem_clock_max);
        } else {
            json_field_null("gpu_memory_clock_min_mhz");
            json_field_null("gpu_memory_clock_max_mhz");
        }
        json_field("gpu_memory_clock_state",
                   !have_mode_state || !mode_state.mem_clock_known ? "unknown" :
                   mode_state.mem_clock_set ? "set" : "reset");
    } else {
        row("GPU Clocks:", "Core %s, memory %s %s(self-recorded)**%s",
            core_clock, mem_clock, C_DIM, C_RST);
    }

    /* 5. dGPU Power State */
    char pci_path[512];
    if (nvidia_find_pci_address(pci_path, sizeof(pci_path)) == 0) {
        char state_path[576];
        snprintf(state_path, sizeof(state_path), "%s/power_state", pci_path);
        char state[16] = "unknown";
        read_sysfs_str(state_path, state, sizeof(state));
        if (json_output)
            json_field("dgpu_power_state", state);
        else
            row("dGPU Power:", "%s%s%s", (strcmp(state, "D0") == 0) ? C_GRN : C_DIM, state, C_RST);
    } else {
        if (json_output)
            json_field_null("dgpu_power_state");
        else
            row("dGPU Power:", "%sN/A (no dGPU found)%s", C_DIM, C_RST);
    }

#ifdef CCTL_NVIDIA
    /* Nvidia GPU */
    int nv_blacklisted = nvidia_is_blacklisted();
    int nv_loaded = nvidia_is_loaded();
    if (json_output) {
        json_field_bool("nvidia_blacklisted", nv_blacklisted);
        json_field_bool("nvidia_driver_loaded", nv_loaded);
    } else {
        row("Nvidia GPU:", "%s%s%s (modules %s%s%s)",
            nv_blacklisted ? C_RED : C_GRN, nv_blacklisted ? "BLACKLISTED" : "ENABLED", C_RST,
            nv_loaded ? C_GRN : C_DIM, nv_loaded ? "LOADED" : "NOT LOADED", C_RST);
    }
#endif

    /* 6. GPU MUX */
    mux_show();

    /* 7. Refresh Rate & Display Scale (only shown if xrandr is present) */
    struct display_info disp_info = {0};
    int have_disp_info = is_x11_xrandr_available(&disp_info);
    if (json_output) {
        if (have_disp_info) {
            char *end = NULL;
            double refresh = strtod(disp_info.current_rate, &end);
            if (disp_info.current_rate[0] && end && *end == '\0' && isfinite(refresh))
                json_field_num("display_refresh_hz", refresh, 2);
            else
                json_field_null("display_refresh_hz");
            json_field_str_or_null("display_output",
                                   disp_info.output[0] ? disp_info.output : NULL);
            json_field_str_or_null("display_resolution",
                                   disp_info.resolution[0] ? disp_info.resolution : NULL);
            json_field_str_or_null("display_framebuffer_resolution",
                                   disp_info.current_resolution[0] ? disp_info.current_resolution : NULL);
            if (disp_info.current_resolution[0] && disp_info.resolution[0])
                json_field_bool("display_scale_native",
                                strcmp(disp_info.current_resolution,
                                       disp_info.resolution) == 0);
            else
                json_field_null("display_scale_native");
        } else {
            json_field_null("display_refresh_hz");
            json_field_null("display_output");
            json_field_null("display_resolution");
            json_field_null("display_framebuffer_resolution");
            json_field_null("display_scale_native");
        }
    } else if (have_disp_info) {
        int idx[MAX_MONITORS];
        int n = display_numbered(&disp_info, idx, MAX_MONITORS);
        if (n <= 1) {
            row("Refresh Rate:", "%s%s Hz%s (%s)", C_CYN,
                disp_info.current_rate, C_RST, disp_info.output);
        } else {
            /* One line per active display, internal panel first. */
            for (int k = 0; k < n; k++) {
                struct display_monitor *m = &disp_info.monitors[idx[k]];
                cctl_stream_printf("  %-14s %s%s%s (%s) %s%s Hz%s\n",
                       k == 0 ? "Displays:" : "",
                       C_CYN, m->name, C_RST, m->resolution,
                       C_CYN, m->current_rate, C_RST);
            }
        }

        if (disp_info.current_resolution[0] && disp_info.resolution[0]) {
            if (strcmp(disp_info.current_resolution, disp_info.resolution) == 0)
                row("Display Scale:", "%snative (1x1)%s", C_CYN, C_RST);
            else
                row("Display Scale:", "%s%s%s (from xrandr)", C_CYN,
                    disp_info.current_resolution, C_RST);
        } else {
            row("Display Scale:", "%sN/A (live X11 dimensions unavailable)%s", C_DIM, C_RST);
        }
    }
}

static void fc_print_status_row(void);

static void status_fans(void)
{
    if (!json_output) cctl_stream_printf("\n%s--- Fan Telemetry ---%s\n", C_YLW, C_RST);
    struct cctl_fan_telemetry fan;
    int have_fans = cctl_read_fan_telemetry(&fan, -1) == 0;
    int cpu_pct = (int)fan.cpu_duty_pct, gpu_pct = (int)fan.gpu_duty_pct;
    int cpu_rpm = fan.cpu_rpm, gpu_rpm = fan.gpu_rpm;
    if (have_fans) {
        if (json_output) {
            json_field_bool("fan_telemetry_available", 1);
            if (fan.cpu_duty_valid) json_field_int("cpu_fan_duty_pct", cpu_pct);
            else json_field_null("cpu_fan_duty_pct");
            if (fan.rpm_valid) json_field_int("cpu_fan_rpm", cpu_rpm);
            else json_field_null("cpu_fan_rpm");
            if (fan.gpu_duty_valid) json_field_int("gpu_fan_duty_pct", gpu_pct);
            else json_field_null("gpu_fan_duty_pct");
            if (fan.rpm_valid) json_field_int("gpu_fan_rpm", gpu_rpm);
            else json_field_null("gpu_fan_rpm");
        } else {
            row("CPU Fan:", "%s%3d%%%s duty, %s%4d RPM%s", C_CYN, cpu_pct, C_RST, C_CYN, cpu_rpm, C_RST);
            char gfan[128];
            format_gpu_fan(gfan, sizeof(gfan), gpu_pct, gpu_rpm);
            row("GPU Fan:", "%s", gfan);
        }
    } else {
        if (json_output) {
            json_field_bool("fan_telemetry_available", 0);
            json_field_null("cpu_fan_duty_pct");
            json_field_null("cpu_fan_rpm");
            json_field_null("gpu_fan_duty_pct");
            json_field_null("gpu_fan_rpm");
        } else {
            row("Fans:", "%sN/A (ec_sys or tuxedo_io not available)%s", C_DIM, C_RST);
        }
    }
    fc_print_status_row();
}

static void status_keyboard_color(const char *label, int r, int g, int b)
{
    char value[128];
    const char *preset = kbd_find_preset_name(r, g, b);
    if (preset)
        snprintf(value, sizeof(value), "%s RGB(%d, %d, %d)", preset, r, g, b);
    else
        snprintf(value, sizeof(value), "custom RGB(%d, %d, %d)", r, g, b);
    row(label, "%s%s%s", preset ? C_CYN : C_YLW, value, C_RST);
}

static void status_keyboard(void)
{
    if (!json_output) cctl_stream_printf("\n%s--- Keyboard ---%s\n", C_YLW, C_RST);
    int cur_r = 0, cur_g = 0, cur_b = 0;
    int have_current_color = kbd_get_color(&cur_r, &cur_g, &cur_b) == 0;
    struct kbe_state ks;
    int effect_active = kbe_is_running(&ks);

    int base_r = effect_active ? ks.orig_r : cur_r;
    int base_g = effect_active ? ks.orig_g : cur_g;
    int base_b = effect_active ? ks.orig_b : cur_b;
    int have_base = effect_active || have_current_color;

    if (json_output) {
        if (have_base)
            json_field_rgb("keyboard_color_rgb", base_r, base_g, base_b);
        else
            json_field_null("keyboard_color_rgb");
        json_field_str_or_null("keyboard_color_preset",
                               have_base ? kbd_find_preset_name(base_r, base_g, base_b) : NULL);
        if (effect_active && have_current_color)
            json_field_rgb("keyboard_current_color_rgb", cur_r, cur_g, cur_b);
        else
            json_field_null("keyboard_current_color_rgb");
    } else if (effect_active) {
        status_keyboard_color("Color (base):", ks.orig_r, ks.orig_g, ks.orig_b);
        if (have_current_color)
            status_keyboard_color("Current Color:", cur_r, cur_g, cur_b);
        else
            row("Current Color:", "%sN/A%s", C_DIM, C_RST);
    } else if (have_current_color) {
        status_keyboard_color("Color:", cur_r, cur_g, cur_b);
    } else {
        row("Color:", "%sN/A (tuxedo_keyboard not loaded)%s", C_DIM, C_RST);
    }

    int bri = kbd_get_brightness();
    if (json_output) {
        if (bri >= 0) json_field_int("keyboard_brightness_pct", bri);
        else json_field_null("keyboard_brightness_pct");
    } else if (bri >= 0) {
        row("Brightness:", "%s%d%%%s", C_CYN, bri, C_RST);
    } else {
        row("Brightness:", "%sN/A%s", C_DIM, C_RST);
    }

    if (json_output) {
        if (effect_active) {
            char shown[32];
            kbe_effective_effect(&ks, shown, sizeof(shown));
            json_field("keyboard_effect", shown);
            json_field_int("keyboard_effect_pid", ks.pid);
        } else {
            json_field_null("keyboard_effect");
            json_field_null("keyboard_effect_pid");
        }
    } else if (effect_active) {
        char shown[32];
        kbe_effective_effect(&ks, shown, sizeof(shown));
        row("Effect:", "%s%s%s %s(PID %d)%s", C_CYN, shown, C_RST, C_DIM, (int)ks.pid, C_RST);
    } else {
        row("Effect:", "%snone%s", C_DIM, C_RST);
    }

    char buf[128];
    if (read_sysfs_str(FNLOCK_PATH, buf, sizeof(buf)) >= 0) {
        int val = atoi(buf);
        if (json_output)
            json_field_bool("fn_lock", val != 0);
        else
            row("Fn Lock:", "%s%s%s", val ? C_GRN : C_RED, val ? "ON" : "OFF", C_RST);
    } else {
        if (json_output)
            json_field_null("fn_lock");
        else
            row("Fn Lock:", "%sN/A (tuxedo_keyboard not loaded)%s", C_DIM, C_RST);
    }
}

static void status_privacy(void)
{
    if (!json_output) cctl_stream_printf("\n%s--- Privacy ---%s\n", C_YLW, C_RST);
    int cam = is_webcam_enabled();
    if (json_output) {
        if (cam < 0) json_field_null("webcam_enabled");
        else json_field_bool("webcam_enabled", cam != 0);
    } else if (cam < 0) {
        row("Webcam:", "%sNot detected%s", C_DIM, C_RST);
    } else {
        row("Webcam:", "%s%s%s", cam ? C_GRN : C_RED, cam ? "ON" : "OFF", C_RST);
    }

    int mic = mic_is_enabled();
    if (json_output) {
        if (mic < 0) json_field_null("microphone_enabled");
        else json_field_bool("microphone_enabled", mic != 0);
    } else if (mic < 0) {
        row("Microphone:", "%sN/A (amixer not available)%s", C_DIM, C_RST);
    } else {
        row("Microphone:", "%s%s%s", mic ? C_GRN : C_RED, mic ? "ON" : "OFF", C_RST);
    }
}

static void status_battery(void)
{
    if (!json_output) cctl_stream_printf("\n%s--- Battery Info ---%s\n", C_YLW, C_RST);
    char bat_status[32] = {0};
    bat_read_str("status", bat_status, sizeof(bat_status));
    long cap      = bat_read_long("capacity", -1);
    long full     = bat_read_long("charge_full", -1);
    long full_dsn = bat_read_long("charge_full_design", -1);
    long now      = bat_read_long("charge_now", -1);
    long current  = bat_read_long("current_now", LONG_MIN);
    long cycles   = bat_read_long("cycle_count", -1);
    long volt     = bat_read_long("voltage_now", -1);
    int bat_start = bat_read_start();
    int bat_end   = bat_read_end();
    char charge_type[32] = {0};
    int have_charge_type = (bat_read_charge_type(charge_type, sizeof(charge_type)) >= 0 && charge_type[0]);
    int is_standard = (have_charge_type && strcasecmp(charge_type, "Standard") == 0);

    if (json_output) {
        json_field_bool("battery_present", cap >= 0);
        if (cap >= 0) json_field_int("battery_capacity_pct", cap);
        else json_field_null("battery_capacity_pct");
        json_field_str_or_null("battery_status", bat_status[0] ? bat_status : NULL);
        json_field_str_or_null("battery_charge_type", have_charge_type ? charge_type : NULL);
        if (bat_start >= 0) json_field_int("battery_charge_start_threshold_pct", bat_start);
        else json_field_null("battery_charge_start_threshold_pct");
        if (bat_end >= 0) json_field_int("battery_charge_end_threshold_pct", bat_end);
        else json_field_null("battery_charge_end_threshold_pct");
        if (full > 0 && full_dsn > 0)
            json_field_int("battery_health_pct", (full * 100L) / full_dsn);
        else
            json_field_null("battery_health_pct");
        if (full > 0) json_field_int("battery_charge_full_mah", full / 1000);
        else json_field_null("battery_charge_full_mah");
        if (full_dsn > 0) json_field_int("battery_charge_full_design_mah", full_dsn / 1000);
        else json_field_null("battery_charge_full_design_mah");
        if (cycles > 0) json_field_int("battery_cycle_count", cycles);
        else json_field_null("battery_cycle_count");
        if (now > 0) json_field_int("battery_charge_now_mah", now / 1000);
        else json_field_null("battery_charge_now_mah");
        if (current != LONG_MIN) json_field_int("battery_current_ma", current / 1000);
        else json_field_null("battery_current_ma");
        if (volt > 0) json_field_int("battery_voltage_mv", volt / 1000);
        else json_field_null("battery_voltage_mv");
        return;
    }

    if (cap < 0) {
        row("Battery:", "%sN/A (no battery)%s", C_DIM, C_RST);
    } else {
        const char *tcol = is_standard ? C_RED : "";
        const char *trst = is_standard ? C_RST : "";
        if (bat_start > 0 && bat_end > 0) {
            if (have_charge_type)
                row("Battery:", "%ld%% %s (%s) %s[threshold: %d%%→%d%%]%s",
                    cap, bat_status, charge_type, tcol, bat_start, bat_end, trst);
            else
                row("Battery:", "%ld%% %s  [threshold: %d%%→%d%%]",
                    cap, bat_status, bat_start, bat_end);
        } else {
            if (have_charge_type)
                row("Battery:", "%ld%% %s (%s)", cap, bat_status, charge_type);
            else
                row("Battery:", "%ld%% %s", cap, bat_status);
        }
    }

    if (full > 0 && full_dsn > 0) {
        int health = (int)((full * 100L) / full_dsn);
        const char *hcol = health > 100 ? C_GRN : (health < 80 ? C_RED : C_YLW);
        row("Health:", "%s%d%%%s (%ld / %ld mAh)", hcol, health, C_RST, full / 1000, full_dsn / 1000);
    }
    if (cycles > 0)
        row("Cycles:", "%s%ld%s", C_CYN, cycles, C_RST);
    if (now > 0 && full > 0)
        row("Charge:", "%ld mAh / %ld mAh", now / 1000, full / 1000);
    if (current != LONG_MIN && current != 0) {
        long ma = current / 1000;
        row("Rate:", "%s%+ld mA%s", current > 0 ? C_RED : C_GRN, ma, C_RST);
    }
    if (volt > 0)
        row("Voltage:", "%ld mV", volt / 1000);
}

static void show_status(void)
{
    s_status_mode_has_aggressive = 0;
    s_status_ec_fallback_mode = 0;
    if (json_output) {
        json_first_field = 1;
        cctl_stream_putchar('{');
    } else {
        cctl_stream_printf("%s=== System Status ===%s\n\n", C_YLW, C_RST);
    }
    status_system();
    status_fans();
    status_keyboard();
    status_privacy();
    status_battery();
    if (json_output) cctl_stream_puts("}");
    else {
        cctl_stream_printf("\n");
        if (s_status_mode_has_aggressive) {
            cctl_stream_printf("%sNote: Aggressive locks CPU clocks near max constantly; non-aggressive scales dynamically on demand (cool & quiet at idle).%s\n",
                   C_DIM, C_RST);
        }
        if (s_status_ec_fallback_mode) {
            cctl_stream_printf("%s** EC Code reports the last settings applied through cctl, not direct live readings.%s\n",
                   C_DIM, C_RST);
        } else {
            cctl_stream_printf("%s** EC Code uses the tuxedo_io cache from custom drivers (self-recorded, not direct reads).%s\n",
                   C_DIM, C_RST);
        }
        cctl_stream_printf("%sOn fresh boot, the laptop defaults to EC code 3 (standard).%s\n",
               C_DIM, C_RST);
        cctl_stream_printf("%sNVIDIA clock values show the last settings applied through cctl, not live readings.%s\n\n",
               C_DIM, C_RST);
    }
}

/* ========================================================================
 * BATTERY CHARGE THRESHOLDS
 * ======================================================================== */

/* Battery threshold path helpers — use auto-detected battery device. */
static void bat_start_path(char *out, size_t sz) { bat_sysfs(out, sz, "charge_control_start_threshold"); }
static void bat_end_path(char *out, size_t sz)   { bat_sysfs(out, sz, "charge_control_end_threshold"); }
static void bat_start_avail_path(char *out, size_t sz) { bat_sysfs(out, sz, "charge_control_start_available_thresholds"); }
static void bat_end_avail_path(char *out, size_t sz)   { bat_sysfs(out, sz, "charge_control_end_available_thresholds"); }
static void bat_charge_type_path(char *out, size_t sz) { bat_sysfs(out, sz, "charge_type"); }

static int bat_read_charge_type(char *out, size_t sz)
{
    char path[256];
    bat_charge_type_path(path, sizeof(path));
    return read_sysfs_str(path, out, sz);
}

static int bat_set_charge_type(const char *type)
{
    char path[256];
    bat_charge_type_path(path, sizeof(path));
    if (write_sysfs(path, type) < 0) {
        cctl_stream_fprintf(stderr, "Error: Failed to set battery charge mode to %s\n", type);
        return -1;
    }
    return 0;
}

/* Read available threshold values into an array. Returns count or -1. */
static int read_avail_thresholds(const char *path, int *out, int max)
{
    char buf[128];
    if (read_sysfs_str(path, buf, sizeof(buf)) < 0)
        return -1;
    int count = 0;
    char *p = buf;
    while (*p && count < max) {
        while (*p == ' ') p++;
        if (!*p) break;
        char *end;
        long v = strtol(p, &end, 10);
        if (end == p) break;
        out[count++] = (int)v;
        p = end;
    }
    return count;
}

/* Check if a value is in the available threshold list. */
static int is_valid_threshold(const int *avail, int count, int val)
{
    for (int i = 0; i < count; i++)
        if (avail[i] == val) return 1;
    return 0;
}

/* Print available threshold values to stderr. */
static void print_avail_thresholds(const char *label, const int *avail, int count)
{
    cctl_stream_fprintf(stderr, "  %s available: ", label);
    for (int i = 0; i < count; i++)
        cctl_stream_fprintf(stderr, "%d%c", avail[i], i < count - 1 ? ' ' : '\n');
}

/* Read current charge control start threshold. Returns value or -1. */
static int bat_read_start(void)
{
    char p[256];
    bat_start_path(p, sizeof(p));
    long v = read_sysfs_long(p, -1);
    return (v >= 0) ? (int)v : -1;
}

/* Read current charge control end threshold. Returns value or -1. */
static int bat_read_end(void)
{
    char p[256];
    bat_end_path(p, sizeof(p));
    long v = read_sysfs_long(p, -1);
    return (v >= 0) ? (int)v : -1;
}

/* Select Custom before applying thresholds; thresholds have no effect in
 * Standard mode, and changing to Custom alone may not re-evaluate charging. */
static int bat_set(int start, int end)
{
    char pa[256];
    /* Validate start threshold */
    int start_avail[16], start_count;
    bat_start_avail_path(pa, sizeof(pa));
    start_count = read_avail_thresholds(pa, start_avail, 16);
    if (start_count > 0 && !is_valid_threshold(start_avail, start_count, start)) {
        cctl_stream_fprintf(stderr, "Error: Start threshold %d%% is not valid\n", start);
        print_avail_thresholds("Start", start_avail, start_count);
        return -1;
    }

    /* Validate end threshold */
    int end_avail[16], end_count;
    bat_end_avail_path(pa, sizeof(pa));
    end_count = read_avail_thresholds(pa, end_avail, 16);
    if (end_count > 0 && !is_valid_threshold(end_avail, end_count, end)) {
        cctl_stream_fprintf(stderr, "Error: End threshold %d%% is not valid\n", end);
        print_avail_thresholds("End", end_avail, end_count);
        return -1;
    }

    if (start >= end) {
        cctl_stream_fprintf(stderr, "Error: Start threshold (%d%%) must be less than end threshold (%d%%)\n", start, end);
        return -1;
    }

    /* Set Custom first, then rewrite both limits so the EC re-evaluates the
     * threshold policy even when switching from Standard mode. */
    if (bat_set_charge_type("Custom") < 0)
        return -1;

    bat_start_path(pa, sizeof(pa));
    if (write_sysfs_int(pa, start) < 0) {
        cctl_stream_fprintf(stderr, "Error: Failed to set start threshold to %d%%\n", start);
        return -1;
    }

    bat_end_path(pa, sizeof(pa));
    if (write_sysfs_int(pa, end) < 0) {
        cctl_stream_fprintf(stderr, "Error: Failed to set end threshold to %d%%\n", end);
        return -1;
    }

    cctl_stream_printf("  Set charge thresholds: start %d%% → stop %d%%%s\n",
           start, end, snapshot_applied_tag());
    return 0;
}
