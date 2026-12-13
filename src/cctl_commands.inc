/* ========================================================================
 * DISPLAY SCALING (xrandr --scale-from)
 * ======================================================================== */

/* Defined in cctl_drivers_cli.inc, which is included after this file;
 * declared here for cmd_install(). */
static int drivers_cache_warm(const char *binary_path, int *stale_cache);

static int scale_set(const char *resolution)
{
    struct display_info info;
    if (query_display_info(&info) < 0)
        return fail("failed to query display info");
    if (!info.internal)
        return fail("the internal laptop panel is not active (scaling is internal-only)");

    char *const args[] = {
        "xrandr", "--output", info.output, "--mode", info.resolution,
        "--rate", info.current_rate, "--scale-from", (char *)resolution, NULL
    };
    if (run(args, RUN_SILENT, NULL, 0) != 0)
        return fail("Failed to set scale to %s", resolution);
    cctl_stream_printf("  Display scale: %s → %s%s\n", resolution, info.resolution, snapshot_applied_tag());
    return 0;
}

static int scale_reset(void)
{
    struct display_info info;
    if (query_display_info(&info) < 0)
        return fail("failed to query display info");
    if (!info.internal)
        return fail("the internal laptop panel is not active (scaling is internal-only)");

    char *const args[] = {
        "xrandr", "--output", info.output, "--mode", info.resolution,
        "--rate", info.current_rate, "--scale", "1x1", NULL
    };
    if (run(args, RUN_SILENT, NULL, 0) != 0)
        return fail("Failed to reset scale");
    cctl_stream_printf("  Scale: native (1x1)%s\n", snapshot_applied_tag());
    return 0;
}

static void scale_show_details(void)
{
    cctl_stream_printf("%sUsage:%s %scctl scale <factor | resolution | off>%s\n\n", C_BLD, C_RST, C_CYN_BLD, C_RST);
    cctl_stream_printf("The internal display does not offer these lower resolutions as native modes.\n"
           "cctl uses X11 display scaling to show the desktop at a requested size\n"
           "while keeping the panel at its native resolution.\n\n");

    struct display_info info;
    if (has_display_support() && query_display_info(&info) == 0 && info.resolution[0]) {
        cctl_stream_printf("%sCurrent Display:%s\n", C_YLW, C_RST);
        cctl_stream_printf("  %sOutput:%s %s  |  %sNative Resolution:%s %s  |  %sCurrent Rate:%s %sHz\n\n",
               C_CYN, C_RST, info.output, C_CYN, C_RST, info.resolution, C_CYN, C_RST, info.current_rate);
        cctl_stream_printf("  %sCurrent Desktop Size:%s %s (from xrandr)\n\n",
               C_CYN, C_RST, info.current_resolution[0] ? info.current_resolution : "N/A");
    }

    cctl_stream_printf("%sOptions:%s\n", C_YLW, C_RST);
    cctl_stream_printf("  %s%-15s%s Fraction between 0.01 and 1.0 (e.g. 0.75 for 75%%, 0.5 for 50%%)\n", C_CYN, "<factor>", C_RST);
    cctl_stream_printf("  %s%-15s%s Explicit WIDTHxHEIGHT (e.g. 1920x1080, 1600x900, 1280x720)\n", C_CYN, "<resolution>", C_RST);
    cctl_stream_printf("  %s%-15s%s Restore native 1:1 display resolution\n\n", C_CYN, "off | reset", C_RST);

    cctl_stream_printf("%sExamples:%s\n", C_YLW, C_RST);
    cctl_stream_printf("  %scctl scale 0.75%s         Set display scale to 75%% (1080p area on a 1440p panel)\n", C_CYN, C_RST);
    cctl_stream_printf("  %scctl scale 1920x1080%s    Set display scale using a 1920x1080 area\n", C_CYN, C_RST);
    cctl_stream_printf("  %scctl scale 0.5%s          Set display scale to 50%%\n", C_CYN, C_RST);
    cctl_stream_printf("  %scctl scale off%s          Reset back to native display resolution\n", C_CYN, C_RST);
}

static int cmd_scale(int argc, char **argv)
{
    if (argc < 3 || args_has_help(argc, argv, 2)) {
        int prev = g_stream_mode;
        g_stream_mode = STREAM_MODE_LINE;
        g_stream_line = 0;
        scale_show_details();
        g_stream_mode = prev;
        return 0;
    }

    if (argc > 3)
        return fail("Unexpected extra argument '%s'", argv[3]);

    const char *arg = argv[2];
    if (strcmp(arg, "off") == 0 || strcmp(arg, "reset") == 0)
        return scale_reset();

    /* Check if argument is a number (factor) or a resolution string */
    char *end = NULL;
    errno = 0;
    double factor = strtod(arg, &end);
    if (end != arg && *end == '\0') {
        if (factor < 0.01 || factor > 1.0)
            return fail("Scale factor must be between 0.01 and 1.0");
        struct display_info info;
        if (query_display_info(&info) < 0)
            return fail("failed to query display info");
        /* Parse native resolution */
        int w, h;
        if (sscanf(info.resolution, "%dx%d", &w, &h) != 2 || w <= 0 || h <= 0)
            return fail("cannot parse native resolution '%s'", info.resolution);
        int sw = (int)(w * factor);
        int sh = (int)(h * factor);
        /* Keep even numbers to avoid xrandr issues */
        if (sw % 2) sw--;
        if (sh % 2) sh--;
        if (sw < 640 || sh < 360)
            return fail("Scaled resolution %dx%d is too small (minimum 640x360)", sw, sh);
        char res[32];
        snprintf(res, sizeof(res), "%dx%d", sw, sh);
        cctl_stream_printf("  Factor: %.2f → %s (from %s)\n", factor, res, info.resolution);
        int rc = scale_set(res);
        if (rc == 0) print_done();
        return rc;
    }

    /* Resolution string (contains 'x') */
    int rw = 0, rh = 0;
    char extra = 0;
    if (sscanf(arg, "%dx%d%c", &rw, &rh, &extra) != 2 || rw < 640 || rh < 360)
        return fail("Invalid or too small resolution '%s' (minimum 640x360)", arg);
    int rc = scale_set(arg);
    if (rc == 0) print_done();
    return rc;
}

static int cmd_options(int argc, char **argv)
{
    if (argc == 2) {
        struct cctl_settings settings;
        (void)cctl_settings_read(&settings);
        int prev_mode = g_stream_mode;
        int prev_line = g_stream_line;
        g_stream_mode = STREAM_MODE_LINE;
        g_stream_line = 0;
        cctl_stream_printf("%sCCTL-specific settings:%s\n", C_YLW, C_RST);
        cctl_stream_printf("  %s%-18s%s %s%-6s%s  Stream output character-by-character or by line\n",
               C_CYN, "streamtext", C_RST,
               settings.streamtext_enabled ? C_GRN : C_DIM,
               settings.streamtext_enabled ? "on" : "off", C_RST);
        cctl_stream_printf("  %s%-18s%s %s%-6s%s  What bare 'cctl' shows: help or status\n",
               C_CYN, "default", C_RST, C_GRN,
               settings.default_is_status ? "status" : "help", C_RST);
        cctl_stream_printf("  %s%-18s%s %s%-6s%s  Enable experimental fan controls and show in help\n",
               C_CYN, "experimental-fan", C_RST,
               settings.experimental_fan_enabled ? C_GRN : C_DIM,
               settings.experimental_fan_enabled ? "on" : "off", C_RST);
        cctl_stream_printf("\n%sUsage:%s %scctl options streamtext <on|off>%s\n",
               C_BLD, C_RST, C_CYN, C_RST);
        cctl_stream_printf("       %scctl options default <help|status>%s\n",
               C_CYN, C_RST);
        cctl_stream_printf("       %scctl options experimental-fan <on|off>%s\n",
               C_CYN, C_RST);
        g_stream_mode = prev_mode;
        g_stream_line = prev_line;
        return 0;
    }

    const char *opt_name = NULL;
    const char *opt_val = NULL;
    if (argc == 4) {
        opt_name = argv[2];
        opt_val = argv[3];
    } else if (argc == 3 && (strcmp(argv[2], "status") == 0 || strcmp(argv[2], "help") == 0)) {
        opt_name = "default";
        opt_val = argv[2];
    } else {
        return fail_line("Usage: cctl options streamtext <on|off>\n"
                         "       cctl options default <help|status>\n"
                         "       cctl options experimental-fan <on|off>");
    }

    require_root(argc, argv);

    struct cctl_settings settings;
    (void)cctl_settings_read(&settings);

    if (strcmp(opt_name, "streamtext") == 0) {
        if (strcmp(opt_val, "on") != 0 && strcmp(opt_val, "off") != 0)
            return fail("Usage: cctl options streamtext <on|off>");
        settings.streamtext_enabled = (strcmp(opt_val, "on") == 0);
        if (cctl_settings_write(&settings) != 0)
            return fail("Could not save settings to %s", CCTL_SETTINGS_FILE);
        g_stream_text_enabled = settings.streamtext_enabled;
        cctl_stream_printf("Text streaming %s.\n", settings.streamtext_enabled ? "enabled" : "disabled");
        return 0;
    }

    if (strcmp(opt_name, "default") == 0 || strcmp(opt_name, "default_action") == 0 ||
        strcmp(opt_name, "default_cmd") == 0 || strcmp(opt_name, "action") == 0) {
        if (strcmp(opt_val, "help") != 0 && strcmp(opt_val, "status") != 0)
            return fail("Usage: cctl options default <help|status>");
        settings.default_is_status = (strcmp(opt_val, "status") == 0);
        if (cctl_settings_write(&settings) != 0)
            return fail("Could not save settings to %s", CCTL_SETTINGS_FILE);
        cctl_stream_printf("Default action on bare 'cctl' set to %s.\n",
               settings.default_is_status ? "status" : "help");
        return 0;
    }

    if (strcmp(opt_name, "experimental-fan") == 0) {
        int enable;
        if (strcmp(opt_val, "on") == 0)
            enable = 1;
        else if (strcmp(opt_val, "off") == 0)
            enable = 0;
        else
            return fail("Usage: cctl options experimental-fan <on|off>");

        /* Leaving experimental mode must not strand the fans on a fixed
         * manual duty. A running fan curve owns the fans, so leave it be. */
        if (!enable) {
            struct fancurve_state curve;
            if (fc_is_running(&curve)) {
                cctl_stream_printf("Fan curve '%s' is running; leaving fan control to the curve.\n",
                                   curve.name);
            } else {
                cctl_stream_printf("Restoring both fans to AUTO before disabling experimental fan controls...\n");
                if (fan_auto_all() != 0)
                    return fail("Could not restore both fans to AUTO; experimental fan controls remain enabled");
                cctl_stream_printf("Both fans are back on EC automatic control.\n");
            }
        }

        settings.experimental_fan_enabled = enable;
        if (cctl_settings_write(&settings) != 0)
            return fail("Could not save settings to %s", CCTL_SETTINGS_FILE);
        cctl_stream_printf("Experimental fan controls %s and %s in help.\n",
               settings.experimental_fan_enabled ? "enabled" : "disabled",
               settings.experimental_fan_enabled ? "shown" : "hidden");
        return 0;
    }

    return fail("Unknown setting '%s'. Available: streamtext, default, experimental-fan", opt_name);
}

static int cmd_mic(int argc, char **argv)
{
    int rc;
    if (argc >= 3 && strcmp(argv[2], "on") == 0)
        rc = mic_set(1);
    else if (argc >= 3 && strcmp(argv[2], "off") == 0)
        rc = mic_set(0);
    else
        rc = mic_toggle();
    if (rc == 0) print_done();
    return rc;
}

static int cmd_gpumon(int argc, char **argv)
{
    return cctl_gpumon(argc, argv);
}

static int cmd_cpumon(int argc, char **argv)
{
    return cctl_cpumon(argc, argv);
}

static int experimental_fan_controls_enabled(void)
{
    struct cctl_settings settings;
    (void)cctl_settings_read(&settings);
    return settings.experimental_fan_enabled;
}

static int editconf_write_all(int fd, const char *buf, size_t len)
{
    size_t offset = 0;
    while (offset < len) {
        ssize_t n = write(fd, buf + offset, len - offset);
        if (n > 0) offset += (size_t)n;
        else if (n < 0 && errno == EINTR) continue;
        else return -1;
    }
    return 0;
}

static int editconf_install_helper(const char *src, uid_t owner)
{
    static const char prefix[] = "/tmp/cctl-profiles-edit-";
    if (strncmp(src, prefix, sizeof(prefix) - 1) != 0 ||
        strchr(src + sizeof(prefix) - 1, '/') != NULL)
        return fail("Invalid temporary custom-profile path");

    char err[256];
    char *text = fc_read_owned_text(src, owner, err, sizeof(err));
    if (!text) return fail("%s", err);
    if (validate_user_profiles_text(text, err, sizeof(err)) < 0) {
        free(text);
        return fail("Invalid custom profile: %s", err);
    }

    const char *dir = "/var/lib/cctl";
    if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
        free(text);
        return fail("Could not create %s: %s", dir, strerror(errno));
    }
    struct stat dst;
    if (lstat(dir, &dst) != 0 || !S_ISDIR(dst.st_mode) || S_ISLNK(dst.st_mode) ||
        dst.st_uid != 0 || (dst.st_mode & 0022) != 0) {
        free(text);
        return fail("Refusing to write profiles through an unsafe %s directory", dir);
    }

    char temp[PATH_MAX];
    int n = snprintf(temp, sizeof(temp), "%s/.profiles.conf.XXXXXX", dir);
    if (n < 0 || (size_t)n >= sizeof(temp)) {
        free(text);
        return fail("Custom-profile path is too long");
    }
    int fd = mkstemp(temp);
    if (fd < 0) {
        free(text);
        return fail("Could not create a temporary profile file: %s", strerror(errno));
    }
    int rc = 0;
    if (fchmod(fd, 0644) != 0 ||
        editconf_write_all(fd, text, strlen(text)) != 0 || fsync(fd) != 0)
        rc = -1;
    free(text);
    if (close(fd) != 0) rc = -1;
    if (rc == 0 && rename(temp, USER_PROFILE_FILE) != 0) rc = -1;
    if (rc != 0) {
        int saved_errno = errno;
        unlink(temp);
        return fail("Could not save %s: %s", USER_PROFILE_FILE, strerror(saved_errno));
    }
    return 0;
}

#define EDITCONF_RULES \
    "# Custom profiles: one profile per line; use 'skip' to leave a setting unchanged.\n" \
    "# Fields: name ec_profile_code turbo governor epp [pl1_watts pl2_watts [refresh_rate [tcc_target_c]]]\n" \
    "# name: letters, numbers, hyphen, or underscore; max 31; unique; not a built-in profile.\n" \
    "# ec_profile_code: 0-3 or 'skip'. turbo: 0, 1, or 'skip'.\n" \
    "# governor/epp: a value from 'cctl gov'/'cctl epp', or 'skip'.\n" \
    "# pl1_watts: 1-45 W (90 W with EC code 2 or EC 'skip'), or 'skip' to leave unchanged.\n" \
    "# pl2_watts: 1-115 W, greater than PL1, or 'skip'.\n" \
    "# refresh_rate: a rate such as 165, lowest, highest, or 'skip' (non-exact rates save as the nearest supported rate).\n" \
    "# tcc_target_c: desired max CPU temperature in °C, 37-100 (e.g. 85 for 85°C — not the TCC offset; cctl writes offset 100 - target), or 'skip'.\n" \
    "# Rows have 5, 7, 8, or 9 fields; at most 32 custom profiles; # comments are allowed.\n" \
    "# Agent mode:\n" \
    "#   cctl editconf --am\n" \
    "#   cctl editconf --am --create <name> <ec> <turbo> <gov> <epp> <pl1> <pl2> <refresh> <tcc>\n" \
    "#   cctl editconf --am --delete <name> [<ec> <turbo> <gov> <epp> <pl1> <pl2> <refresh> <tcc>]\n" \
    "# Invalid rows are reported as: Invalid custom profile: line N: <reason>\n"

static char *editconf_read_existing(char *err, size_t err_sz)
{
    errno = 0;
    char *text = fc_read_text(USER_PROFILE_FILE, err, err_sz);
    if (text) return text;
    if (errno != ENOENT) return NULL;
    text = strdup("");
    if (!text) snprintf(err, err_sz, "out of memory");
    return text;
}

/* Determine whether EDITCONF_RULES should be written at the top, and set
 * *body_out to the preserved user content (stripping any outdated generated
 * rules header so upgraded installs get the current comment block without
 * losing user comments or existing profiles). */
static int editconf_rules_body(const char *text, const char **body_out)
{
    static const char prefix[] = "# Custom profiles: one profile per line";
    static const char end_v5[] = "# Invalid rows are reported as:";
    static const char end_v4[] = "# example 3 1 powersave performance 40 60 144";

    const char *p = text;
    while (*p && isspace((unsigned char)*p)) p++;

    if (strncmp(p, EDITCONF_RULES, sizeof(EDITCONF_RULES) - 1) == 0) {
        *body_out = text;
        return 0;
    }
    if (strncmp(p, prefix, sizeof(prefix) - 1) != 0) {
        *body_out = text;
        return 1;
    }

    const char *cur = p;
    for (int i = 0; i < 24 && *cur == '#'; i++) {
        const char *nl = strchr(cur, '\n');
        const char *next = nl ? nl + 1 : cur + strlen(cur);
        if (strncmp(cur, end_v5, sizeof(end_v5) - 1) == 0 ||
            strncmp(cur, end_v4, sizeof(end_v4) - 1) == 0) {
            *body_out = next;
            return 1;
        }
        cur = next;
    }

    /* User-customized header starting with prefix: leave it untouched. */
    *body_out = text;
    return 0;
}

static int editconf_make_temp(char *tmp_path, size_t path_size)
{
    if (path_size < sizeof("/tmp/cctl-profiles-edit-XXXXXX")) return -1;
    snprintf(tmp_path, path_size, "/tmp/cctl-profiles-edit-XXXXXX");
    int out = mkstemp(tmp_path);
    if (out < 0) return -1;

    /* The editor runs as the invoking user, so hand the temporary file to
     * that user even when cctl itself is root. Root only reads the result
     * back for validation and installation. */
    uid_t editor_uid = cctl_invoking_uid();
    if (geteuid() == 0 && editor_uid != 0) {
        gid_t editor_gid = cctl_invoking_gid(editor_uid);
        if (fchown(out, editor_uid, editor_gid) != 0) goto fail;
    }
    if (fchmod(out, 0600) != 0) goto fail;

    char read_err[256];
    char *old = editconf_read_existing(read_err, sizeof(read_err));
    if (!old) goto fail;

    const char *body = old;
    int write_err = 0;
    if (editconf_rules_body(old, &body))
        write_err |= editconf_write_all(out, EDITCONF_RULES, sizeof(EDITCONF_RULES) - 1) != 0;
    if (*body)
        write_err |= editconf_write_all(out, body, strlen(body)) != 0;
    int saved_errno = errno;
    free(old);
    if (write_err) {
        errno = saved_errno;
        goto fail;
    }

    if (close(out) != 0) {
        unlink(tmp_path);
        return -1;
    }
    return 0;

fail:
    {
        int e = errno;
        close(out);
        unlink(tmp_path);
        errno = e;
    }
    return -1;
}

static int editconf_agent_error(const char *fmt, ...)
{
    va_list ap;
    cctl_stream_fprintf(stderr, "Invalid custom profile: ");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    return 1;
}

static int editconf_agent_write(const char *text)
{
    char tmp[] = "/tmp/cctl-profiles-edit-XXXXXX";
    int fd = mkstemp(tmp);
    if (fd < 0)
        return fail("Could not create a temporary custom-profile file: %s", strerror(errno));
    int rc = 0;
    if (fchmod(fd, 0600) != 0 || editconf_write_all(fd, text, strlen(text)) != 0)
        rc = -1;
    if (close(fd) != 0) rc = -1;
    if (rc != 0) {
        unlink(tmp);
        return fail("Could not write a temporary custom-profile file");
    }
    rc = editconf_install_helper(tmp, getuid());
    unlink(tmp);
    return rc;
}



static int editconf_agent_field_safe(const char *value)
{
    if (!value || !*value)
        return 0;
    for (const unsigned char *p = (const unsigned char *)value; *p; p++)
        if (isspace(*p) || iscntrl(*p))
            return 0;
    return 1;
}

static int editconf_finish_combined(FILE *out, char **combined, char **old,
                                    int write_failed)
{
    if (fclose(out) != 0 || write_failed || !*combined) {
        free(*combined);
        *combined = NULL;
        free(*old);
        *old = NULL;
        return -1;
    }
    free(*old);
    *old = NULL;
    return 0;
}

static int editconf_make_agent_line(int argc, char **argv, char *line, size_t line_sz)
{
    /* 9 fields (… <refresh> <tcc>), or the legacy 8-field form without
     * <tcc>, which is stored with tcc 'skip'. */
    if (argc != 12 && argc != 13)
        return fail("Usage: cctl editconf --am --create <name> <ec> <turbo> <gov> <epp> <pl1> <pl2> <refresh> <tcc>");
    for (int i = 4; i < argc; i++) {
        if (!editconf_agent_field_safe(argv[i]))
            return editconf_agent_error("arguments must be non-empty single fields without whitespace");
    }
    int n;
    if (argc == 13)
        n = snprintf(line, line_sz, "%s %s %s %s %s %s %s %s %s\n",
                     argv[4], argv[5], argv[6], argv[7], argv[8], argv[9], argv[10], argv[11], argv[12]);
    else
        n = snprintf(line, line_sz, "%s %s %s %s %s %s %s %s skip\n",
                     argv[4], argv[5], argv[6], argv[7], argv[8], argv[9], argv[10], argv[11]);
    if (n < 0 || (size_t)n >= line_sz)
        return editconf_agent_error("profile row is too long");
    return 0;
}

static int user_profile_fields_equal(const struct user_profile_fields *a,
                                     const struct user_profile_fields *b)
{
    return strcmp(a->name, b->name) == 0 &&
           a->gpu_profile == b->gpu_profile && a->turbo == b->turbo &&
           strcmp(a->governor, b->governor) == 0 &&
           strcmp(a->epp, b->epp) == 0 &&
           a->pl1 == b->pl1 && a->pl2 == b->pl2 &&
           strcmp(a->refresh, b->refresh) == 0 &&
           a->tcc_target == b->tcc_target;
}

/* Locate the 0-based field_idx whitespace-delimited token in line. */
static int editconf_find_token(const char *line, int field_idx,
                               const char **start_out, const char **end_out)
{
    const char *p = line;
    for (int t = 0; t <= field_idx; t++) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) return -1;
        const char *start = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (t == field_idx) {
            *start_out = start;
            *end_out = p;
            return 0;
        }
    }
    return -1;
}

/* Resolve any non-exact numeric refresh rates against the active internal
 * panel once at save time, replacing "<rate>" with "<nearest>" in place.
 * When notes_out is non-NULL, allocates a newline-terminated summary of each
 * resolved change. Returns a newly allocated string if any line changed, or NULL. */
static char *editconf_resolve_profiles_text(const char *text, char **notes_out)
{
    if (notes_out) *notes_out = NULL;
    if (!text || !*text || !has_display_support())
        return NULL;

    int checked_x11 = 0, x11_ok = 0;
    struct display_info dinfo;
    char *out_buf = NULL;
    size_t out_len = 0;
    FILE *out = open_memstream(&out_buf, &out_len);
    if (!out) return NULL;

    char *notes_buf = NULL;
    size_t notes_len = 0;
    FILE *notes = notes_out ? open_memstream(&notes_buf, &notes_len) : NULL;

    int changed = 0, write_failed = 0;
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t raw_len = nl ? (size_t)(nl - p) : strlen(p);
        size_t len = raw_len;
        int has_cr = (len > 0 && p[len - 1] == '\r');
        if (has_cr) len--;

        int replaced = 0;
        if (len > 0 && len <= 255) {
            char line[256];
            memcpy(line, p, len);
            line[len] = '\0';
            struct user_profile_fields pf;
            char reason[256];
            if (parse_user_profile_line(line, &pf, reason, sizeof(reason)) == 1 &&
                pf.field_count >= 8 &&
                strcmp(pf.refresh, "skip") != 0 &&
                strcmp(pf.refresh, "lowest") != 0 &&
                strcmp(pf.refresh, "highest") != 0) {
                if (!checked_x11) {
                    checked_x11 = 1;
                    x11_ok = is_x11_xrandr_available(&dinfo) &&
                             dinfo.internal && dinfo.rate_count > 0;
                }
                char resolved[32];
                const char *tok_start = NULL, *tok_end = NULL;
                if (x11_ok &&
                    resolve_internal_refresh_rate_with_info(&dinfo, pf.refresh,
                                                            resolved, sizeof(resolved)) == 1 &&
                    editconf_find_token(line, 7, &tok_start, &tok_end) == 0) {
                    size_t prefix_len = (size_t)(tok_start - line);
                    size_t suffix_len = len - (size_t)(tok_end - line);
                    size_t res_len = strlen(resolved);
                    if (prefix_len + res_len + suffix_len <= 255) {
                        if (fwrite(line, 1, prefix_len, out) != prefix_len ||
                            fwrite(resolved, 1, res_len, out) != res_len ||
                            fwrite(tok_end, 1, suffix_len, out) != suffix_len)
                            write_failed = 1;
                        if (has_cr && fputc('\r', out) == EOF)
                            write_failed = 1;
                        if (notes &&
                            fprintf(notes,
                                    "Refresh rate for '%s' changed to device supported value: %sHz -> %sHz\n",
                                    pf.name, pf.refresh, resolved) < 0)
                            write_failed = 1;
                        replaced = 1;
                        changed = 1;
                    }
                }
            }
        }
        if (!replaced && raw_len > 0 && fwrite(p, 1, raw_len, out) != raw_len)
            write_failed = 1;
        if (nl && fputc('\n', out) == EOF)
            write_failed = 1;
        if (!nl) break;
        p = nl + 1;
    }

    if (notes && fclose(notes) != 0)
        write_failed = 1;
    if (fclose(out) != 0 || write_failed || !changed || !out_buf) {
        free(out_buf);
        free(notes_buf);
        return NULL;
    }
    if (notes_out)
        *notes_out = notes_buf;
    else
        free(notes_buf);
    return out_buf;
}

static int editconf_agent_create(int argc, char **argv)
{
    char line[512], reason[256];
    if (editconf_make_agent_line(argc, argv, line, sizeof(line)) != 0)
        return 1;
    if (validate_user_profiles_text(line, reason, sizeof(reason)) < 0)
        return editconf_agent_error("%s", reason);

    /* Resolve non-exact refresh rate before sudo elevation strips DISPLAY. */
    char resolved_rr[32];
    char *notes = NULL;
    char *resolved_line = editconf_resolve_profiles_text(line, &notes);
    if (resolved_line) {
        snprintf(line, sizeof(line), "%s", resolved_line);
        free(resolved_line);
        if (validate_user_profiles_text(line, reason, sizeof(reason)) < 0) {
            free(notes);
            return editconf_agent_error("%s", reason);
        }
        struct user_profile_fields tmp_pf;
        if (parse_user_profile_line(line, &tmp_pf, reason, sizeof(reason)) == 1) {
            snprintf(resolved_rr, sizeof(resolved_rr), "%s", tmp_pf.refresh);
            argv[11] = resolved_rr;
        }
    }

    if (geteuid() != 0 && notes) {
        cctl_stream_printf("%s", notes);
        free(notes);
        notes = NULL;
    }

    require_root(argc, argv);

    char err[256];
    char *old = editconf_read_existing(err, sizeof(err));
    if (!old) {
        free(notes);
        return fail("%s", err);
    }

    char *combined = NULL;
    size_t combined_len = 0;
    FILE *out = open_memstream(&combined, &combined_len);
    if (!out) {
        free(old);
        free(notes);
        return fail("Could not prepare custom profiles");
    }
    int write_failed = 0;
    const char *body = old;
    if (editconf_rules_body(old, &body) && fputs(EDITCONF_RULES, out) == EOF)
        write_failed = 1;
    if (fputs(body, out) == EOF) write_failed = 1;
    if (body[0] && body[strlen(body) - 1] != '\n' && fputc('\n', out) == EOF)
        write_failed = 1;
    if (fputs(line, out) == EOF) write_failed = 1;
    if (editconf_finish_combined(out, &combined, &old, write_failed) != 0) {
        free(notes);
        return fail("Could not prepare custom profiles");
    }

    if (validate_user_profiles_text(combined, reason, sizeof(reason)) < 0) {
        free(combined);
        free(notes);
        return editconf_agent_error("%s", reason);
    }

    int rc = editconf_agent_write(combined);
    free(combined);
    if (rc != 0) {
        free(notes);
        return rc;
    }
    cctl_stream_printf("Created custom profile '%s'.\n", argv[4]);
    if (notes) {
        cctl_stream_printf("%s", notes);
        free(notes);
    }
    return 0;
}

static int editconf_agent_delete(int argc, char **argv)
{
    int full = argc == 12 || argc == 13;
    int name_only = argc == 5;
    if (!full && !name_only)
        return fail("Usage: cctl editconf --am --delete <name> [<ec> <turbo> <gov> <epp> <pl1> <pl2> <refresh> <tcc>]");

    char target_line[512];
    struct user_profile_fields target;
    memset(&target, 0, sizeof(target));
    int target_parsed = 0;
    if (full) {
        char reason[256];
        if (editconf_make_agent_line(argc, argv, target_line, sizeof(target_line)) != 0)
            return 1;
        if (validate_user_profiles_text(target_line, reason, sizeof(reason)) < 0)
            return editconf_agent_error("%s", reason);
        if (parse_user_profile_line(target_line, &target, reason, sizeof(reason)) != 1)
            return editconf_agent_error("%s", reason);
        target_parsed = 1;
    } else {
        if (!profile_name_valid(argv[4]))
            return editconf_agent_error("profile name must use only letters, numbers, hyphens, or underscores (max 31 characters)");
        snprintf(target.name, sizeof(target.name), "%s", argv[4]);
    }

    require_root(argc, argv);

    char err[256];
    char *old = editconf_read_existing(err, sizeof(err));
    if (!old)
        return fail("%s", err);

    char *combined = NULL;
    size_t combined_len = 0;
    FILE *out = open_memstream(&combined, &combined_len);
    if (!out) {
        free(old);
        return fail("Could not prepare custom profiles");
    }

    int found = 0, mismatch = 0, write_failed = 0;
    const char *body = old;
    if (editconf_rules_body(old, &body) && fputs(EDITCONF_RULES, out) == EOF)
        write_failed = 1;
    const char *p = body;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        struct user_profile_fields current;
        int parsed = 0;
        if (len <= 255) {
            char line[256];
            memcpy(line, p, len);
            if (len > 0 && line[len - 1] == '\r') len--;
            line[len] = '\0';
            parsed = parse_user_profile_line(line, &current, err, sizeof(err));
        }
        int remove = 0;
        if (parsed == 1 && strcmp(current.name, target.name) == 0) {
            found = 1;
            if (!target_parsed || user_profile_fields_equal(&current, &target))
                remove = 1;
            else
                mismatch = 1;
        }
        if (!remove) {
            if (fwrite(p, 1, len, out) != len) write_failed = 1;
            if (nl && fputc('\n', out) == EOF) write_failed = 1;
        }
        if (!nl) break;
        p = nl + 1;
    }
    if (editconf_finish_combined(out, &combined, &old, write_failed) != 0)
        return fail("Could not prepare custom profiles");

    if (!found) {
        free(combined);
        return editconf_agent_error("profile '%s' does not exist", argv[4]);
    }
    if (mismatch) {
        free(combined);
        return editconf_agent_error("profile '%s' does not match the supplied fields", argv[4]);
    }

    char reason[256];
    if (validate_user_profiles_text(combined, reason, sizeof(reason)) < 0) {
        free(combined);
        return editconf_agent_error("%s", reason);
    }

    int rc = editconf_agent_write(combined);
    free(combined);
    if (rc != 0) return rc;
    cctl_stream_printf("Deleted custom profile '%s'.\n", argv[4]);
    return 0;
}

static int cmd_editconf(int argc, char **argv)
{
    if (argc >= 3 && strcmp(argv[2], "--am") == 0) {
        if (argc == 3) {
            fputs(EDITCONF_RULES, stdout);
            fflush(stdout);
            return 0;
        }
        if (argc >= 4 && strcmp(argv[3], "--create") == 0)
            return editconf_agent_create(argc, argv);
        if (argc >= 4 && strcmp(argv[3], "--delete") == 0)
            return editconf_agent_delete(argc, argv);
        return fail("Usage: cctl editconf --am [--create ... | --delete ...]");
    }
    if (argc == 4 && strcmp(argv[2], "__install") == 0) {
        if (geteuid() != 0)
            return fail("Internal profile installer must run as root");
        return editconf_install_helper(argv[3], cctl_invoking_uid());
    }
    if (argc > 2)
        return fail("Unexpected extra argument '%s'", argv[2]);

    char temp[PATH_MAX];
    if (editconf_make_temp(temp, sizeof(temp)) != 0)
        return fail("Could not prepare a temporary custom-profile file: %s", strerror(errno));

    int rc;
    char *edited = NULL;
    for (;;) {
        char edit_err[256];
        rc = cctl_run_editor_as_user(temp, edit_err, sizeof(edit_err));
        if (rc != 0) {
            unlink(temp);
            return fail("%s", edit_err);
        }

        char read_err[256];
        edited = fc_read_text(temp, read_err, sizeof(read_err));
        if (!edited) {
            unlink(temp);
            return fail("Could not validate custom profiles: %s", read_err);
        }
        char profile_err[256];
        if (validate_user_profiles_text(edited, profile_err,
                                        sizeof(profile_err)) == 0)
            break;

        cctl_stream_fprintf(stderr, "%sInvalid custom profile:%s %s\n",
                            C_RED, C_RST, profile_err);
        cctl_stream_printf("Reopen the editor? [Y/n] ");
        fflush(stdout);
        char answer[16];
        int got_answer = fgets(answer, sizeof(answer), stdin) != NULL;
        cctl_stream_putchar('\n');
        if (!got_answer || answer[0] == 'n' || answer[0] == 'N') {
            free(edited);
            unlink(temp);
            return fail("No changes saved.");
        }
        free(edited);
        edited = NULL;
    }

    char *notes = NULL;
    char *resolved = editconf_resolve_profiles_text(edited, &notes);
    free(edited);
    if (resolved) {
        char profile_err[256];
        if (validate_user_profiles_text(resolved, profile_err, sizeof(profile_err)) == 0) {
            int tfd = open(temp, O_WRONLY | O_TRUNC | O_NOFOLLOW);
            if (tfd < 0 || editconf_write_all(tfd, resolved, strlen(resolved)) != 0 ||
                close(tfd) != 0) {
                if (tfd >= 0) close(tfd);
                free(resolved);
                free(notes);
                unlink(temp);
                return fail("Could not write resolved custom profiles");
            }
        } else {
            free(notes);
            notes = NULL;
        }
        free(resolved);
    }

    if (geteuid() == 0) {
        rc = editconf_install_helper(temp, cctl_invoking_uid());
        unlink(temp);
        if (rc == 0) {
            cctl_stream_printf("Saved custom profiles to %s\n", USER_PROFILE_FILE);
            if (notes) cctl_stream_printf("%s", notes);
        }
        free(notes);
        return rc;
    }

    char exe[PATH_MAX];
    if (get_self_exe(exe, sizeof(exe)) < 0) {
        free(notes);
        unlink(temp);
        return fail("Could not determine the cctl binary path");
    }
    char *const install_args[] = { "sudo", exe, "editconf", "__install", temp, NULL };
    rc = run(install_args, RUN_RAW, NULL, 0);
    unlink(temp);
    if (rc != 0) {
        free(notes);
        return fail("Could not save custom profiles (installer exited with status %d)", rc);
    }
    cctl_stream_printf("Saved custom profiles to %s\n", USER_PROFILE_FILE);
    if (notes) {
        cctl_stream_printf("%s", notes);
        free(notes);
    }
    return 0;
}

static void print_max_profile_note(void)
{
    cctl_stream_printf("\n%sNote:%s 'max' can sustain 60–90W and reach ~98°C; use for demanding workloads.\n",
           C_YLW, C_RST);
}

static int cmd_set_impl(int argc, char **argv)
{
    int nosafe = 0;
    const char *pos[1] = {NULL};
    int npos = parse_flags(argc, argv, &nosafe, pos, 1);
    if (npos < 0) return 1;

    if (npos == 0) {
        int prev = g_stream_mode;
        g_stream_mode = STREAM_MODE_LINE;
        g_stream_line = 0;
        cctl_stream_printf("%sUsage:%s %scctl %s <profile> [--nosafe]%s\n\n",
               C_BLD, C_RST, C_CYN_BLD, "set", C_RST);
        cctl_stream_printf("%sValid Profiles:%s\n", C_YLW, C_RST);
        print_profile_table();
        cctl_stream_printf("      %sSetting EC codes 2/3 or enabling Turbo (while in EC code 2/3) will set fans to auto unless a fan curve is active; bypass with --nosafe.%s\n\n",
               C_DIM, C_RST);
        g_stream_mode = prev;
        return 0;
    }

    const char *profile = pos[0];
    const struct profile_def *p = find_profile(profile);
    if (!p) {
        cctl_stream_fprintf(stderr, "Error: Unknown profile '%s'\n", profile);
        cctl_stream_fprintf(stderr, "Valid profiles: ");
        for (size_t i = 0; i < sizeof(PROFILES) / sizeof(PROFILES[0]); i++) {
            cctl_stream_fprintf(stderr, "%s%s", PROFILES[i].name,
                    i + 1 < sizeof(PROFILES) / sizeof(PROFILES[0]) ? ", " : "\n");
        }
        for (int i = 0; i < user_profile_count; i++)
            cctl_stream_fprintf(stderr, "%s%s", user_profiles[i].name,
                    i + 1 < user_profile_count ? ", " : "\n");
        return 1;
    }

    if (dry_run) {
        stream_printf(STREAM_DELAY_US, "Dry run: profile %s\n", p->name);
        if (p->gpu_profile >= 0)
            stream_printf(STREAM_DELAY_US, "  EC profile code: %s (%d)\n", gpu_profile_name(p->gpu_profile), p->gpu_profile);
        else stream_printf(STREAM_DELAY_US, "  EC profile code: --\n");
        stream_printf(STREAM_DELAY_US, "  Turbo: %s; governor: %s; EPP: %s\n",
               p->turbo < 0 ? "--" : (p->turbo ? "on" : "off"),
               strcmp(p->gov, "skip") == 0 ? "--" : p->gov,
               strcmp(p->epp, "skip") == 0 ? "--" : p->epp);
        if (p->rapl_pl1 > 0 || p->rapl_pl2 > 0) {
            char pl1[16], pl2[16];
            if (p->rapl_pl1 > 0) snprintf(pl1, sizeof(pl1), "%dW", p->rapl_pl1);
            else snprintf(pl1, sizeof(pl1), "unchanged");
            if (p->rapl_pl2 > 0) snprintf(pl2, sizeof(pl2), "%dW", p->rapl_pl2);
            else snprintf(pl2, sizeof(pl2), "unchanged");
            stream_printf(STREAM_DELAY_US, "  RAPL limits: PL1 %s; PL2 %s (preview only)\n", pl1, pl2);
        } else {
            stream_printf(STREAM_DELAY_US, "  RAPL limits: unchanged (use cctl rapl to change them)\n");
        }
        if (tcc_target_valid(p->tcc_target_c)) {
            stream_printf(STREAM_DELAY_US, "  TCC target: %d°C (offset %d) (preview only)\n",
                   p->tcc_target_c, tcc_offset_from_target(p->tcc_target_c));
            tcc_warn_target(p->tcc_target_c);
        } else if (p->gpu_profile >= 0) {
            int ec_tcc = status_prochot_temp_from_ec_code(p->gpu_profile);
            if (ec_tcc > 0)
                stream_printf(STREAM_DELAY_US, "  TCC target: reset to EC profile default (%d°C) (use cctl tcc afterwards to override)\n", ec_tcc);
            else
                stream_printf(STREAM_DELAY_US, "  TCC target: reset to EC profile default (use cctl tcc afterwards to override)\n");
        } else {
            stream_printf(STREAM_DELAY_US, "  TCC target: unchanged (use cctl tcc to change it)\n");
        }
        if (p->rr && *p->rr && strcmp(p->rr, "skip") != 0 && has_display_support()) {
            int lowest = strcmp(p->rr, "lowest") == 0;
            int highest = strcmp(p->rr, "highest") == 0;
            if (lowest || highest) {
                struct display_info dinfo;
                if (is_x11_xrandr_available(&dinfo) && dinfo.rate_count > 0 &&
                    dinfo.internal) {
                    int idx = rr_extreme_index(&dinfo, highest);
                    if (lowest && strcmp(p->name, "powersave") == 0)
                        stream_printf(STREAM_DELAY_US, "  Refresh rate: %sHz (you can change refresh rate in this mode using cctl rr) (preview only)\n", dinfo.available_rates[idx]);
                    else
                        stream_printf(STREAM_DELAY_US, "  Refresh rate: %sHz (preview only)\n", dinfo.available_rates[idx]);
                }
            } else {
                char rr_label[48];
                profile_rr_label(p->rr, rr_label, sizeof(rr_label));
                stream_printf(STREAM_DELAY_US, "  Refresh rate: %s (preview only)\n", rr_label);
            }
        }
        struct fancurve_state curve_st;
        int curve_active = fc_any_active(&curve_st);
        if (!nosafe) {
            errno = 0;
            int needs_auto = profile_requires_fan_auto(p);
            int ec_perm_denied = !needs_auto && p->gpu_profile < 0 && p->turbo == 1 &&
                                 (errno == EACCES || errno == EPERM);
            if (needs_auto) {
                if (curve_active)
                    stream_printf(STREAM_DELAY_US, "  Fans: left to the active fan curve (auto safety skipped)\n");
                else
                    stream_printf(STREAM_DELAY_US, "  Fans: restore automatic control (safety default)\n");
            } else if (ec_perm_denied) {
                stream_printf(STREAM_DELAY_US, "  Fans: automatic fan-safety check unavailable without root (run with sudo to check EC code)\n");
            }
        }
        if (strcmp(p->name, "max") == 0) {
            int prev = g_stream_mode;
            g_stream_mode = STREAM_MODE_LINE;
            g_stream_line = 0;
            print_max_profile_note();
            g_stream_mode = prev;
        }
        return 0;
    }

    require_root(argc, argv);

    struct fancurve_state curve_st;
    int curve_active = fc_is_running(&curve_st);
    int wants_auto = profile_requires_fan_auto(p) && !nosafe;

    if (curve_active && wants_auto)
        fc_warn_active(&curve_st);

    if (wants_auto && !curve_active) {
        cctl_stream_printf("Setting fans to AUTO...\n");
        fan_auto_all();
    }
    int rc = profile_apply(p);

    ec_release_ports();
    if (rc == 0) {
        kbe_profile_pulse(profile);
        if (strcmp(profile, "max") == 0) {
            int prev = g_stream_mode;
            g_stream_mode = STREAM_MODE_LINE;
            g_stream_line = 0;
            print_max_profile_note();
            print_done();
            g_stream_mode = prev;
        } else {
            print_done();
        }
    }
    return rc;
}

static int cmd_set(int argc, char **argv)
{
    int prev_mode = g_stream_mode;
    int prev_line = g_stream_line;
    int prev_error_mode = g_stream_error_mode;
    int prev_error_line = g_stream_error_line;

    g_stream_mode = STREAM_MODE_LINE;
    g_stream_line = 0;
    g_stream_error_mode = STREAM_MODE_LINE;
    g_stream_error_line = 0;

    int rc = cmd_set_impl(argc, argv);

    g_stream_mode = prev_mode;
    g_stream_line = prev_line;
    g_stream_error_mode = prev_error_mode;
    g_stream_error_line = prev_error_line;
    return rc;
}

static int cmd_fan(int argc, char **argv)
{
    int nosafe = 0;
    int admin_mode = 0;
    const char *pos[2] = {NULL, NULL};
    int npos = 0;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--nosafe") == 0) {
            nosafe = 1;
        } else if (strcmp(argv[i], "--am") == 0) {
            admin_mode = 1;
        } else if (npos < 2) {
            pos[npos++] = argv[i];
        } else {
            return fail("Unexpected extra argument '%s'", argv[i]);
        }
    }

    int experimental_enabled = experimental_fan_controls_enabled();
    if (npos == 0) {
        int prev = g_stream_mode;
        g_stream_mode = STREAM_MODE_LINE;
        g_stream_line = 0;
        cctl_stream_printf("%sUsage:%s %scctl fan <mode> [pct] [--nosafe]%s\n\n",
               C_BLD, C_RST, C_CYN_BLD, C_RST);
        cctl_stream_printf("%sValid Modes:%s\n", C_YLW, C_RST);
        cctl_stream_printf("  %s%-18s%s Automatic EC fan control for both fans\n", C_CYN, "auto", C_RST);
        cctl_stream_printf("  %s%-18s%s Full 100%% fan speed\n", C_CYN, "max", C_RST);
        if (experimental_enabled) {
            cctl_stream_printf("  %s%-18s%s Quiet mode (forces silent profile; bypass with --nosafe)\n", C_CYN, "silent", C_RST);
            cctl_stream_printf("  %s%-18s%s Set both fans to duty 25-100%% (requires --nosafe)\n", C_CYN, "<pct>", C_RST);
            cctl_stream_printf("  %s%-18s%s Set CPU fan duty (25-100%% --nosafe) or 'auto'\n", C_CYN, "cpu <pct|auto>", C_RST);
            cctl_stream_printf("  %s%-18s%s Set GPU fan duty (25-100%% --nosafe) or 'auto'\n", C_CYN, "gpu <pct|auto>", C_RST);
            cctl_stream_printf("  %sManual fan control is experimental and can ignore temperature safeguards.%s\n",
                   C_YLW, C_RST);
        } else {
            cctl_stream_printf("  %sExperimental fan controls are hidden. Enable with:%s cctl options experimental-fan on\n",
                   C_DIM, C_RST);
        }
        g_stream_mode = prev;
        return 0;
    }

    const char *mode = pos[0];
    const char *val_str = (npos >= 2) ? pos[1] : NULL;

    int experimental_request = strcmp(mode, "silent") == 0;
    if ((strcmp(mode, "cpu") == 0 || strcmp(mode, "gpu") == 0) && val_str) {
        int pct;
        experimental_request = strcmp(val_str, "auto") == 0 ||
                               safe_atoi(val_str, &pct) == 0;
    } else if (strcmp(mode, "auto") == 0 && val_str) {
        experimental_request = strcmp(val_str, "cpu") == 0 || strcmp(val_str, "gpu") == 0;
    } else {
        int pct;
        if (safe_atoi(mode, &pct) == 0)
            experimental_request = 1;
    }
    if (experimental_request && !experimental_enabled)
        return fail("Experimental fan controls are disabled. Enable them with 'cctl options experimental-fan on'.");

    require_root(argc, argv);

    int plain_auto = strcmp(mode, "auto") == 0 && !val_str;
    int changes_fans = 0;
    if (strcmp(mode, "auto") == 0 || strcmp(mode, "max") == 0 ||
        strcmp(mode, "silent") == 0) {
        changes_fans = 1;
    } else if ((strcmp(mode, "cpu") == 0 || strcmp(mode, "gpu") == 0) && val_str) {
        changes_fans = 1;
    } else {
        int pct;
        if (safe_atoi(mode, &pct) == 0 && pct >= 0 && pct <= 100)
            changes_fans = 1;
    }

    struct fancurve_state curve_st;
    if (fc_is_running(&curve_st)) {
        if (plain_auto) {
            stream_printf(STREAM_DELAY_US, "Stopping fan curve '%s' and restoring EC auto...\n",
                          curve_st.name);
            fc_stop_worker(1, 0);
        } else if (changes_fans) {
            fc_warn_fan_change(&curve_st);
            return 1;
        }
    }

    int rc = 0;

    if (strcmp(mode, "auto") == 0) {
        if (val_str && strcmp(val_str, "cpu") == 0) {
            stream_printf(STREAM_DELAY_US, "Setting CPU fan to AUTO...\n");
            rc = legacy_fan_auto(FAN_CPU);
        } else if (val_str && strcmp(val_str, "gpu") == 0) {
            stream_printf(STREAM_DELAY_US, "Setting GPU fan to AUTO...\n");
            rc = legacy_fan_auto(FAN_GPU);
        } else {
            stream_printf(STREAM_DELAY_US, "Setting both fans to AUTO...\n");
            rc = fan_auto_all();
        }
    } else if (strcmp(mode, "max") == 0) {
        stream_printf(STREAM_DELAY_US, "Setting both fans to MAX...\n");
        rc = fan_max_all();
    } else if (strcmp(mode, "silent") == 0) {
        if (!nosafe) {
            stream_printf(STREAM_DELAY_US, "Applying: silent profile (safety default for silent fans; use --nosafe to bypass)...\n");
            profile_silent();
        }
        stream_printf(STREAM_DELAY_US, "Setting both fans to SILENT...\n");
        rc = fan_silent_all();
    } else if (strcmp(mode, "cpu") == 0) {
        if (!val_str)
            return fail("Missing duty percentage or 'auto'");
        if (strcmp(val_str, "auto") == 0) {
            stream_printf(STREAM_DELAY_US, "Setting CPU fan to AUTO...\n");
            rc = legacy_fan_auto(FAN_CPU);
        } else {
            int pct;
            if (safe_atoi(val_str, &pct) < 0)
                return fail("Invalid duty percentage '%s' (use 25-100 or 'auto')", val_str);
            if (pct > 100)
                return fail("Fan duty %d%% is above the maximum allowed 100%%", pct);
            if (pct < 25 && !admin_mode)
                return fail("Fan duty %d%% is below the minimum allowed 25%%", pct);
            if (!nosafe)
                return fail_line("Manual fan duty requires --nosafe (e.g. cctl fan cpu %d --nosafe)\n"
                                 "       Fixed duty ignores temperature and may cause overheating or damage.\n"
                                 "       Use manual fan duty for experimental purposes only.", pct);
            rc = fan_set_duty(FAN_CPU, pct, admin_mode);
        }
    } else if (strcmp(mode, "gpu") == 0) {
        if (!val_str)
            return fail("Missing duty percentage or 'auto'");
        if (strcmp(val_str, "auto") == 0) {
            stream_printf(STREAM_DELAY_US, "Setting GPU fan to AUTO...\n");
            rc = legacy_fan_auto(FAN_GPU);
        } else {
            int pct;
            if (safe_atoi(val_str, &pct) < 0)
                return fail("Invalid duty percentage '%s' (use 25-100 or 'auto')", val_str);
            if (pct > 100)
                return fail("Fan duty %d%% is above the maximum allowed 100%%", pct);
            if (pct < 25 && !admin_mode)
                return fail("Fan duty %d%% is below the minimum allowed 25%%", pct);
            if (!nosafe)
                return fail_line("Manual fan duty requires --nosafe (e.g. cctl fan gpu %d --nosafe)\n"
                                 "       Fixed duty ignores temperature and may cause overheating or damage.\n"
                                 "       Use manual fan duty for experimental purposes only.", pct);
            rc = fan_set_duty(FAN_GPU, pct, admin_mode);
        }
    } else {
        /* Try as a plain number — apply to both fans */
        int pct;
        if (safe_atoi(mode, &pct) >= 0) {
            if (pct > 100)
                return fail("Fan duty %d%% is above the maximum allowed 100%%", pct);
            if (pct < 0)
                return fail("Fan duty %d%% is out of range (0-100)", pct);
            if (pct < 25 && !admin_mode)
                return fail("Fan duty %d%% is below the minimum allowed 25%%", pct);
            if (!nosafe)
                return fail_line("Manual fan duty requires --nosafe (e.g. cctl fan %d --nosafe)\n"
                                 "       Fixed duty ignores temperature and may cause overheating or damage.\n"
                                 "       Use manual fan duty for experimental purposes only.", pct);
            stream_printf(STREAM_DELAY_US, "Setting both fans to %d%%...\n", pct);
            rc = fan_set_duty(0, pct, admin_mode);
        } else {
            fail("Unknown fan mode '%s'", mode);
            cctl_stream_fprintf(stderr, "Valid modes: auto [cpu|gpu], max, silent, cpu <pct|auto>, gpu <pct|auto>, or <pct> --nosafe\n");
            return 1;
        }
    }

    ec_release_ports();
    if (rc == 0) print_done();
    return rc;
}

static int cmd_turbo(int argc, char **argv)
{
    int nosafe = 0;
    const char *pos[1] = {NULL};
    int npos = parse_flags(argc, argv, &nosafe, pos, 1);
    if (npos < 0) return 1;

    if (npos == 0) {
        long no_turbo = read_sysfs_long(TURBO_PATH, -1);
        if (no_turbo >= 0)
            stream_printf(STREAM_DELAY_US, "%sCurrent Turbo:%s %s%s%s\n\n",
                   C_YLW, C_RST,
                   no_turbo == 0 ? C_GRN : C_RED,
                   no_turbo == 0 ? "ON" : "OFF",
                   C_RST);
        cctl_stream_printf("%sUsage:%s %scctl turbo <on|off> [--nosafe]%s\n",
               C_BLD, C_RST, C_CYN_BLD, C_RST);
        return 0;
    }

    const char *action = pos[0];
    int enabled;
    if (strcmp(action, "on") == 0)
        enabled = 1;
    else if (strcmp(action, "off") == 0)
        enabled = 0;
    else
        return fail("Invalid turbo action '%s' (use on or off)", action);

    require_root(argc, argv);

    int cache_ec_code = enabled ? cctl_ec_code_from_cache(NULL, NULL) : -1;
    if (enabled && !nosafe && ec_profile_needs_fan_auto(cache_ec_code)) {
        struct fancurve_state curve_st;
        if (fc_is_running(&curve_st)) {
            fc_warn_active(&curve_st);
        } else {
            stream_printf(STREAM_DELAY_US, "Setting fans to AUTO...\n");
            fan_auto_all();
        }
    }

    int rc = set_turbo(enabled);
    ec_release_ports();
    if (rc == 0) print_done();
    return rc;
}

static int cmd_fnlock(int argc, char **argv)
{
    int rc;
    if (argc >= 3) {
        if (strcmp(argv[2], "lock") == 0 || strcmp(argv[2], "on") == 0)
            rc = set_fnlock(1);
        else if (strcmp(argv[2], "unlock") == 0 || strcmp(argv[2], "off") == 0)
            rc = set_fnlock(0);
        else if (strcmp(argv[2], "toggle") == 0)
            rc = fnlock_toggle();
        else
            return fail("Invalid fn action '%s' (use lock, unlock, on, off, or omit arg to toggle)", argv[2]);
    } else {
        rc = fnlock_toggle();
    }
    if (rc == 0) print_done();
    return rc;
}

static int cmd_gov(int argc, char **argv)
{
    if (argc < 3) {
        int prev = g_stream_mode;
        g_stream_mode = STREAM_MODE_LINE;
        g_stream_line = 0;
        struct cpu_profile_state cpu_profile;
        read_cpu_profile(&cpu_profile);
        if (cpu_profile.have_governor)
            cctl_stream_printf("%sCurrent Governor:%s %s%s%s\n\n", C_YLW, C_RST, C_CYN,
                   cpu_profile.governor, C_RST);
        cctl_stream_printf("%sUsage:%s %scctl gov <governor>%s\n\n", C_BLD, C_RST, C_CYN_BLD, C_RST);
        print_cpu_policy_values("Available Governors", CPU_AVAILABLE_GOVERNORS_PATH);
        g_stream_mode = prev;
        return 0;
    }
    const char *gov = argv[2];
    int available = cpu_policy_value_available(CPU_AVAILABLE_GOVERNORS_PATH, gov);
    if (available < 0)
        return fail("Cannot read available CPU governors from %s",
                    CPU_AVAILABLE_GOVERNORS_PATH);
    if (!available)
        return fail("Governor '%s' is not available; run 'cctl gov' to see available values", gov);

    require_root(argc, argv);
    int rc = set_governor(gov);
    if (rc == 0) print_done();
    return rc;
}

static int cmd_epp(int argc, char **argv)
{
    if (argc < 3) {
        int prev = g_stream_mode;
        g_stream_mode = STREAM_MODE_LINE;
        g_stream_line = 0;
        struct cpu_profile_state cpu_profile;
        read_cpu_profile(&cpu_profile);
        if (cpu_profile.have_epp)
            cctl_stream_printf("%sCurrent EPP:%s %s%s%s\n", C_YLW, C_RST, C_CYN,
                   cpu_profile.epp, C_RST);
        if (cpu_profile.have_governor && strcmp(cpu_profile.governor, "performance") == 0)
            cctl_stream_printf("%sNote:%s Governor is %sperformance%s — manual EPP control is locked in this mode.\n"
                   "      Change governor to %spowersave%s ('cctl gov powersave') to configure EPP.\n\n",
                   C_YLW, C_RST, C_CYN, C_RST, C_CYN, C_RST);
        else
            cctl_stream_printf("\n");
        cctl_stream_printf("%sUsage:%s %scctl epp <value>%s\n\n", C_BLD, C_RST, C_CYN_BLD, C_RST);
        print_cpu_policy_values("Available EPP Values", CPU_AVAILABLE_EPP_PATH);
        g_stream_mode = prev;
        return 0;
    }
    const char *epp = argv[2];
    int available = cpu_policy_value_available(CPU_AVAILABLE_EPP_PATH, epp);
    if (available < 0)
        return fail("Cannot read available EPP values from %s",
                    CPU_AVAILABLE_EPP_PATH);
    if (!available)
        return fail("EPP value '%s' is not available; run 'cctl epp' to see available values", epp);

    char cur_gov[64] = {0};
    if (read_sysfs_str(CPU_GOVERNOR_PATH, cur_gov, sizeof(cur_gov)) >= 0) {
        if (strcmp(cur_gov, "performance") == 0 && strcmp(epp, "performance") != 0) {
            cctl_stream_fprintf(stderr, "Error: CPU governor is currently 'performance' — manual EPP control is only supported in 'powersave' mode.\n");
            cctl_stream_fprintf(stderr, "       Change the governor first: cctl gov powersave\n");
            return 1;
        }
    }

    require_root(argc, argv);
    int rc = set_epp(epp);
    if (rc == 0) print_done();
    return rc;
}

static int cmd_rapl(int argc, char **argv)
{
    if (argc < 3) {
        int prev = g_stream_mode;
        g_stream_mode = STREAM_MODE_LINE;
        g_stream_line = 0;
        int cur_pl1 = -1, cur_pl2 = -1;
        if (read_rapl_current(&cur_pl1, &cur_pl2) == 0 && cur_pl1 > 0 && cur_pl2 > 0) {
            cctl_stream_printf("%sCurrent RAPL Limits:%s\n", C_YLW, C_RST);
            cctl_stream_printf("  %sPL1:%s %s%dW%s\n", C_CYN, C_RST, C_CYN, cur_pl1, C_RST);
            cctl_stream_printf("  %sPL2:%s %s%dW%s\n\n", C_CYN, C_RST, C_CYN, cur_pl2, C_RST);
        }
        cctl_stream_printf("%sUsage:%s %scctl rapl <pl1_watts> <pl2_watts>%s\n", C_BLD, C_RST, C_CYN_BLD, C_RST);
        cctl_stream_printf("       %scctl rapl skip <pl2>%s      (set PL2 only)\n", C_CYN_BLD, C_RST);
        cctl_stream_printf("       %scctl rapl <pl1> skip%s      (set PL1 only)\n", C_CYN_BLD, C_RST);
        cctl_stream_printf("       %scctl rapl <pl2>%s           (one value = PL2 only)\n\n", C_CYN_BLD, C_RST);
        cctl_stream_printf("  %sLimits:%s PL1 1-%dW (up to %dW with EC profile code 2), PL2 up to %dW (must be > PL1)\n",
                C_DIM, C_RST, RAPL_PL1_MAX_WATTS, RAPL_PL1_MAX_WATTS_MAX, RAPL_PL2_MAX_WATTS);
        g_stream_mode = prev;
        return 0;
    }

    if (argc > 4)
        return fail("Unexpected extra argument '%s'", argv[4]);

    require_root(argc, argv);

    int cur_pl1 = -1, cur_pl2 = -1;
    read_rapl_current(&cur_pl1, &cur_pl2);

    int pl1 = 0, pl2 = 0;
    int skip_pl1 = 0, skip_pl2 = 0;
    int pl1_cap = rapl_pl1_ceiling(); /* 45W; 90W only while EC profile code 2 */

    /* A single argument is PL2-only (`cctl rapl 110`), so the PL1 ceiling
     * must not be applied to it. Two arguments parse as PL1 then PL2;
     * "skip" omits one side. */
    if (argc < 4) {
        if (strcmp(argv[2], "skip") == 0)
            return fail("Nothing to set — give a PL2 wattage");
        if (safe_atoi(argv[2], &pl2) < 0 || pl2 < 1 || pl2 > RAPL_PL2_MAX_WATTS)
            return fail("Invalid PL2 value '%s' (use a wattage up to %d, must be > PL1)", argv[2], RAPL_PL2_MAX_WATTS);
        if (cur_pl1 > 0 && pl2 <= cur_pl1)
            return fail("PL2 (%dW) must be greater than current PL1 (%dW)", pl2, cur_pl1);
        skip_pl1 = 1;
    } else {
        /* Parse PL1 */
        if (strcmp(argv[2], "skip") == 0) {
            skip_pl1 = 1;
        } else {
            if (safe_atoi(argv[2], &pl1) < 0 || pl1 < 1)
                return fail("Invalid PL1 value '%s' (use a wattage 1-%d or 'skip')", argv[2], pl1_cap);
            if (pl1 > pl1_cap) {
                cctl_stream_fprintf(stderr, "Error: PL1 %dW exceeds the %dW limit for the current mode\n",
                        pl1, pl1_cap);
                if (pl1_cap == RAPL_PL1_MAX_WATTS)
                    cctl_stream_fprintf(stderr, "       90W PL1 is supported only in 'max' mode (EC profile code 2) "
                                    "(see Mode in 'cctl status')\n");
                return 1;
            }
        }

        /* Parse PL2 */
        if (strcmp(argv[3], "skip") == 0) {
            skip_pl2 = 1;
        } else {
            if (safe_atoi(argv[3], &pl2) < 0 || pl2 < 1)
                return fail("Invalid PL2 value '%s' (use a wattage up to %d or 'skip')", argv[3], RAPL_PL2_MAX_WATTS);
            if (pl2 > RAPL_PL2_MAX_WATTS)
                return fail("PL2 %dW exceeds the %dW platform limit", pl2, RAPL_PL2_MAX_WATTS);
        }

        /* Enforce PL2 > PL1 rule */
        if (!skip_pl1 && !skip_pl2) {
            if (pl2 <= pl1)
                return fail("PL2 (%dW) must be greater than PL1 (%dW)", pl2, pl1);
        } else if (skip_pl1 && !skip_pl2) {
            if (cur_pl1 > 0 && pl2 <= cur_pl1)
                return fail("PL2 (%dW) must be greater than current PL1 (%dW)", pl2, cur_pl1);
        } else if (!skip_pl1 && skip_pl2) {
            if (cur_pl2 > 0 && pl1 >= cur_pl2)
                return fail("PL1 (%dW) must be less than current PL2 (%dW)", pl1, cur_pl2);
        }
    }

    /* Must set at least one limit */
    if (skip_pl1 && skip_pl2)
        return fail("Nothing to set — both PL1 and PL2 are skipped");

    /* Pass ≤ 0 to skip (set_rapl_limits treats pl1_w ≤ 0 as skip) */
    int rc = set_rapl_limits(skip_pl1 ? -1 : pl1, skip_pl2 ? -1 : pl2,
                             pl1_cap);
    if (rc == 0) print_done();
    return rc;
}

static int cmd_tcc(int argc, char **argv)
{
    if (argc < 3) {
        int prev = g_stream_mode;
        g_stream_mode = STREAM_MODE_LINE;
        g_stream_line = 0;
        int target_c = -1;
        if (read_tcc_target(&target_c) == 0)
            cctl_stream_printf("%sCurrent TCC target:%s %s%d°C%s (offset %d)\n\n",
                   C_YLW, C_RST, C_CYN, target_c, C_RST,
                   tcc_offset_from_target(target_c));
        cctl_stream_printf("%sUsage:%s %scctl tcc <target_c>%s\n",
               C_BLD, C_RST, C_CYN_BLD, C_RST);
        cctl_stream_printf("  %sEnter the desired max CPU temperature in °C (e.g. 85 for 85°C) — not the TCC offset.\n"
               "  cctl calculates and writes the hardware offset (%d - target) automatically.\n"
               "  Supported range: %d–%d°C; recommended range: %d–%d°C.%s\n",
               C_DIM, TCC_TARGET_MAX_C,
               TCC_TARGET_MIN_C, TCC_TARGET_MAX_C,
               TCC_TARGET_RECOMMENDED_MIN_C, TCC_TARGET_RECOMMENDED_MAX_C, C_RST);
        g_stream_mode = prev;
        return 0;
    }

    if (argc > 3)
        return fail("Unexpected extra argument '%s'", argv[3]);

    int target_c;
    if (safe_atoi(argv[2], &target_c) < 0 || !tcc_target_valid(target_c))
        return fail("Invalid TCC target '%s' (use a temperature %d-%d)",
                    argv[2], TCC_TARGET_MIN_C, TCC_TARGET_MAX_C);

    char path[PATH_MAX];
    if (find_tcc_offset_path(path, sizeof(path)) < 0)
        return fail("TCC offset not available on this system (no %s sysfs file)",
                    TCC_OFFSET_ATTR);

    require_root(argc, argv);
    int rc = set_tcc_target(target_c);
    if (rc == 0) print_done();
    return rc;
}

static int cmd_kbc(int argc, char **argv)
{
    if (argc < 3) {
        int prev = g_stream_mode;
        g_stream_mode = STREAM_MODE_LINE;
        g_stream_line = 0;
        kbd_show_presets();
        g_stream_mode = prev;
        return 0;
    }

    require_root(argc, argv);
    kbe_stop(1);
    /* If 3 numeric args → RGB mode */
    if (argc >= 5) {
        int r, g, b;
        if (safe_atoi(argv[2], &r) == 0 && safe_atoi(argv[3], &g) == 0 && safe_atoi(argv[4], &b) == 0) {
            int rc = kbd_set_color(r, g, b);
            if (rc == 0) print_done();
            return rc;
        }
    }
    /* Single arg → preset */
    int rc = kbd_set_preset(argv[2]);
    if (rc == 0) print_done();
    return rc;
}

static int cmd_kbb(int argc, char **argv)
{
    if (argc < 3) {
        int prev = g_stream_mode;
        g_stream_mode = STREAM_MODE_LINE;
        g_stream_line = 0;
        int cur_bri = kbd_get_brightness();
        if (cur_bri >= 0)
            cctl_stream_printf("%sCurrent Brightness:%s %s%d%%%s\n\n", C_YLW, C_RST, C_CYN, cur_bri, C_RST);
        cctl_stream_printf("%sUsage:%s %scctl kbb <0-100>%s\n", C_BLD, C_RST, C_CYN_BLD, C_RST);
        g_stream_mode = prev;
        return 0;
    }
    int pct;
    if (safe_atoi(argv[2], &pct) < 0 || pct < 0 || pct > 100)
        return fail("Brightness must be 0-100%%");

    require_root(argc, argv);
    kbe_stop(1);
    int rc = kbd_set_brightness(pct);
    if (rc == 0) print_done();
    return rc;
}

static int cmd_kbe(int argc, char **argv)
{
    if (argc < 3 || strcmp(argv[2], "status") == 0) {
        /* State file is root-only (0600): if it exists but we can't read
         * it, re-run elevated so `cctl kbe` status stays correct for plain
         * users too (seamless via the NOPASSWD rule when installed).
         * No file at all → plain "none", no elevation. */
        if (geteuid() != 0 && access(KBE_STATE_PATH, F_OK) == 0 &&
            access(KBE_STATE_PATH, R_OK) != 0)
            self_elevate(argc, argv);
        int prev = g_stream_mode;
        g_stream_mode = STREAM_MODE_LINE;
        g_stream_line = 0;
        struct kbe_state ks;
        if (kbe_is_running(&ks)) {
            char shown[32];
            kbe_effective_effect(&ks, shown, sizeof(shown));
            cctl_stream_printf("%sKeyboard Backlight Effect:%s\n", C_YLW, C_RST);
            cctl_stream_printf("  %sStatus:%s              %s%s%s (active, PID %d)\n", C_CYN, C_RST, C_GRN, shown, C_RST, (int)ks.pid);
            const struct kbe_effect_def *cur = kbe_find_effect(shown);
            if (cur && strcmp(cur->name, "temp") == 0) {
                int t = read_cpu_temp();
                if (t > 0)
                    cctl_stream_printf("  %sLive CPU Temp:%s       %s%d°C%s\n", C_CYN, C_RST, t >= 85 ? C_RED : (t >= 70 ? C_YLW : C_GRN), t, C_RST);
            }
            cctl_stream_printf("  %sOriginal Color:%s      RGB(%d, %d, %d)\n", C_CYN, C_RST, ks.orig_r, ks.orig_g, ks.orig_b);
            int bri_pct = (ks.orig_bri * 100 + 127) / 255;
            cctl_stream_printf("  %sOriginal Brightness:%s %d%% (raw %d)\n\n", C_CYN, C_RST, bri_pct, ks.orig_bri);
        } else {
            cctl_stream_printf("%sKeyboard Backlight Effect:%s\n", C_YLW, C_RST);
            cctl_stream_printf("  %sStatus:%s              %snone%s (stopped)\n\n", C_CYN, C_RST, C_DIM, C_RST);
        }
        cctl_stream_printf("%sAvailable Effects:%s\n", C_YLW, C_RST);
        for (size_t i = 0; i < sizeof(kbe_effects) / sizeof(kbe_effects[0]); i++) {
            cctl_stream_printf("  %s%-16s%s %s\n", C_CYN, kbe_effects[i].name, C_RST, kbe_effects[i].desc);
        }
        cctl_stream_printf("\n%sUsage:%s %scctl kbe <effect>  |  cctl kbe stop%s\n", C_BLD, C_RST, C_CYN_BLD, C_RST);
        g_stream_mode = prev;
        return 0;
    }

    require_root(argc, argv);

    const char *sub = argv[2];
    if (strcmp(sub, "stop") == 0 || strcmp(sub, "off") == 0) {
        return kbe_stop(0);
    }

    const struct kbe_effect_def *fx = kbe_find_effect(sub);
    if (!fx) {
        cctl_stream_fprintf(stderr, "Error: Unknown keyboard effect '%s'\n", sub);
        cctl_stream_fprintf(stderr, "Available effects: ");
        for (size_t i = 0; i < sizeof(kbe_effects) / sizeof(kbe_effects[0]); i++) {
            cctl_stream_fprintf(stderr, "%s%s", kbe_effects[i].name,
                    i + 1 < sizeof(kbe_effects) / sizeof(kbe_effects[0]) ? ", " : "\n");
        }
        return 1;
    }

    return kbe_start(fx->name);
}

static void kbn_print_usage(void)
{
    int prev_mode = g_stream_mode;
    int prev_line = g_stream_line;
    g_stream_mode = STREAM_MODE_LINE;
    g_stream_line = 0;

    cctl_stream_printf("%sUsage:%s %scctl kbn <effect> <color> [times]%s\n\n",
           C_BLD, C_RST, C_CYN_BLD, C_RST);
    cctl_stream_printf("%sEffects:%s\n", C_YLW, C_RST);
    cctl_stream_printf("  %sflash%s    <color> [times]  Brief on/off flash\n", C_CYN, C_RST);
    cctl_stream_printf("  %spulse%s    <color> [times]  Heartbeat pulse\n", C_CYN, C_RST);
    cctl_stream_printf("  %ssos%s      <color> [times]  SOS signal\n", C_CYN, C_RST);
    cctl_stream_printf("  %spolice%s   [<color1> <color2> [times]]\n", C_CYN, C_RST);
    cctl_stream_printf("           Alternating lights (red/blue by default)\n");
    cctl_stream_printf("\n%sColors:%s azure, blue, coral, cyan, green, lime, orange, pink,\n",
           C_YLW, C_RST);
    cctl_stream_printf("        purple, red, white, yellow, or a hex color such as '#ff3040'\n");
    cctl_stream_printf("%sTimes:%s 1-20 repeats (default: 1)\n\n", C_YLW, C_RST);
    cctl_stream_printf("%sExamples:%s\n", C_YLW, C_RST);
    cctl_stream_printf("  cctl kbn pulse red 2\n");
    cctl_stream_printf("  cctl kbn police\n");
    cctl_stream_printf("  cctl kbn police orange pink 2\n");

    g_stream_mode = prev_mode;
    g_stream_line = prev_line;
}

static int cmd_kbn(int argc, char **argv)
{
    if (argc < 3) {
        kbn_print_usage();
        return 0;
    }
    const char *effect = argv[2];
    int r = 255, g = 0, b = 0, alt_r = 0, alt_g = 0, alt_b = 255;
    int times = 1;
    int police = strcmp(effect, "police") == 0;

    if (police) {
        if (argc == 3) {
            /* Default police colors: red and blue. */
        } else if (argc == 5 || argc == 6) {
            if (kbn_parse_color(argv[3], &r, &g, &b) < 0)
                return fail("Unknown color '%s'; use a kbc preset or #RRGGBB", argv[3]);
            if (kbn_parse_color(argv[4], &alt_r, &alt_g, &alt_b) < 0)
                return fail("Unknown color '%s'; use a kbc preset or #RRGGBB", argv[4]);
            if (argc == 6 &&
                (safe_atoi(argv[5], &times) < 0 || times < 1 || times > 20))
                return fail("Times must be a whole number from 1 to 20");
        } else {
            kbn_print_usage();
            return 1;
        }
    } else {
        if (strcmp(effect, "flash") != 0 && strcmp(effect, "pulse") != 0 &&
            strcmp(effect, "sos") != 0)
            return fail("Unknown notification effect '%s'; use flash, pulse, sos, or police", effect);
        if (argc != 4 && argc != 5) {
            kbn_print_usage();
            return 1;
        }
        if (kbn_parse_color(argv[3], &r, &g, &b) < 0)
            return fail("Unknown color '%s'; use a kbc preset or #RRGGBB", argv[3]);
        if (argc == 5 &&
            (safe_atoi(argv[4], &times) < 0 || times < 1 || times > 20))
            return fail("Times must be a whole number from 1 to 20");
    }

    if ((r == 0 && g == 0 && b == 0) ||
        (police && alt_r == 0 && alt_g == 0 && alt_b == 0))
        return fail("Notification colors must be visible; 'off' and #000000 cannot be used");

    require_root(argc, argv);
    return kbn_notify(effect, r, g, b, alt_r, alt_g, alt_b, times);
}

static int cmd_webcam(int argc, char **argv)
{
    int rc;
    if (argc >= 3 && strcmp(argv[2], "on") == 0)
        rc = webcam_set(1);
    else if (argc >= 3 && strcmp(argv[2], "off") == 0)
        rc = webcam_set(0);
    else
        rc = webcam_toggle();
    if (rc == 0) print_done();
    return rc;
}

static int cmd_bat(int argc, char **argv)
{
    if (argc < 3) {
        int prev = g_stream_mode;
        g_stream_mode = STREAM_MODE_LINE;
        g_stream_line = 0;
        /* Show current charge mode and thresholds. */
        char charge_type[32] = {0};
        if (bat_read_charge_type(charge_type, sizeof(charge_type)) >= 0)
            cctl_stream_printf("%sCharge mode:%s %s\n", C_CYN, C_RST, charge_type);
        else
            cctl_stream_printf("%sCharge mode:%s unavailable\n", C_CYN, C_RST);
        int start = bat_read_start();
        int end = bat_read_end();
        if (start < 0 || end < 0) {
            cctl_stream_fprintf(stderr, "Error: Cannot read battery thresholds\n");
            g_stream_mode = prev;
            return 1;
        }
        cctl_stream_printf("%sCurrent Thresholds:%s\n", C_YLW, C_RST);
        if (strcasecmp(charge_type, "Standard") == 0) {
            cctl_stream_printf("  %sCharge thresholds:%s      start %d%% → stop %d%% %s(disabled)%s\n",
                   C_CYN, C_RST, start, end, C_RED, C_RST);
        } else {
            cctl_stream_printf("  %sCharge thresholds:%s      start %d%% → stop %d%%\n", C_CYN, C_RST, start, end);
        }

        /* Show available values */
        int avail[16], cnt;
        char ap[256];
        bat_start_avail_path(ap, sizeof(ap));
        cnt = read_avail_thresholds(ap, avail, 16);
        if (cnt > 0) {
            cctl_stream_printf("  %sAvailable start values:%s ", C_CYN, C_RST);
            for (int i = 0; i < cnt; i++) {
                cctl_stream_printf("%s%d%s%s", avail[i] == start ? C_GRN : "", avail[i], C_RST,
                       i < cnt - 1 ? " " : "\n");
            }
        }
        bat_end_avail_path(ap, sizeof(ap));
        cnt = read_avail_thresholds(ap, avail, 16);
        if (cnt > 0) {
            cctl_stream_printf("  %sAvailable stop values:%s  ", C_CYN, C_RST);
            for (int i = 0; i < cnt; i++) {
                cctl_stream_printf("%s%d%s%s", avail[i] == end ? C_GRN : "", avail[i], C_RST,
                       i < cnt - 1 ? " " : "\n");
            }
        }
        cctl_stream_printf("\n%sUsage:%s %scctl bat <start> <stop>  |  cctl bat standard%s\n", C_BLD, C_RST, C_CYN_BLD, C_RST);
        g_stream_mode = prev;
        return 0;
    }

    /* Standard mode ignores custom charge thresholds. */
    if (strcmp(argv[2], "standard") == 0 && argc == 3) {
        require_root(argc, argv);
        int rc = bat_set_charge_type("Standard");
        if (rc == 0)
            cctl_stream_printf("  Set battery charge mode: Standard\n");
        if (rc == 0) print_done();
        return rc;
    }

    /* set <start> <stop>; bat_set selects Custom before writing limits. */
    if (argc < 4)
        return fail("Usage: bat <start> <stop> or bat standard");

    require_root(argc, argv);
    int start, end;
    if (safe_atoi(argv[2], &start) < 0 || safe_atoi(argv[3], &end) < 0)
        return fail("Invalid threshold values");
    int rc = bat_set(start, end);
    if (rc == 0) print_done();
    return rc;
}

static int get_installed_microversion(void)
{
    if (access("/usr/local/bin/cctl", X_OK) != 0)
        return -1; /* Not installed */

    char buf[32] = {0};
    char *const args[] = { "/usr/local/bin/cctl", "--microversion", NULL };
    if (run(args, RUN_CAPTURE, buf, sizeof(buf)) != 0)
        return 0;

    int ver = 0;
    safe_atoi(buf, &ver);
    return ver;
}

/* Username safe to embed in a sudoers rule: ^[A-Za-z_][A-Za-z0-9_-]*$.
 * The username is written verbatim into /etc/sudoers.d/cctl — a stray
 * space, newline or metacharacter would produce an unparseable rule and
 * lock sudo out system-wide, so refuse anything outside this set.
 * Uppercase is allowed (legal on Linux); the security property comes from
 * excluding whitespace and every metacharacter, not from case. */
static int sudoers_user_is_safe(const char *s)
{
    if (!s || !*s) return 0;
    if (!(isalpha((unsigned char)s[0]) || s[0] == '_')) return 0;
    for (const char *p = s + 1; *p; p++) {
        if (!(isalpha((unsigned char)*p) || isdigit((unsigned char)*p) ||
              *p == '_' || *p == '-'))
            return 0;
    }
    return 1;
}

/* Build the passwordless-sudo rule for the chosen scope. Returns -1 when the
 * buffer is too small instead of silently truncating a sudoers line. */
static int sudoers_rule_for(const char *user, int all_users,
                            char *out, size_t out_sz)
{
    int n;
    if (all_users)
        n = snprintf(out, out_sz,
                     "ALL ALL=(ALL) NOPASSWD: /usr/local/bin/cctl\n");
    else
        n = snprintf(out, out_sz,
                     "%s ALL=(ALL) NOPASSWD: /usr/local/bin/cctl\n", user);
    return (n < 0 || (size_t)n >= out_sz) ? -1 : 0;
}

/* Ask whether the sudoers rule covers only the invoking user or every
 * account. Blank input and EOF keep the safe default: the current user. */
static int install_choose_sudo_scope(const char *user)
{
    int prev_mode = g_stream_mode;
    int prev_line = g_stream_line;
    g_stream_mode = STREAM_MODE_LINE;
    g_stream_line = 0;

    char ans[32];
    int rc = 0;
    for (;;) {
        stream_printf(STREAM_DELAY_US,
                      "Passwordless sudo scope:\n"
                      "  1) Current user only (%s) [default]\n"
                      "  2) All users (every account can run cctl as root)\n"
                      "Choice [1/2]: ", user);
        fflush(stdout);
        if (!fgets(ans, sizeof(ans), stdin)) {
            stream_printf(STREAM_DELAY_US, "\nUsing current user only.\n");
            rc = 0;
            break;
        }
        ans[strcspn(ans, "\r\n")] = '\0';
        if (ans[0] == '\0' || strcmp(ans, "1") == 0) {
            rc = 0;
            break;
        }
        if (strcmp(ans, "2") == 0) {
            rc = 1;
            break;
        }
        stream_printf(STREAM_DELAY_US, "Please enter 1 or 2.\n");
    }

    g_stream_mode = prev_mode;
    g_stream_line = prev_line;
    return rc;
}

static int cctl_uninstall_yes(const char *prompt)
{
    char answer[64];
    cctl_stream_printf("%s", prompt);
    fflush(stdout);
    if (!fgets(answer, sizeof(answer), stdin)) {
        cctl_stream_puts("Cancelled.");
        return 0;
    }
    answer[strcspn(answer, "\r\n")] = '\0';
    if (strcmp(answer, "yes") != 0) {
        cctl_stream_puts("Cancelled; type the full word 'yes' to confirm.");
        return 0;
    }
    return 1;
}

/* Uninstall only files owned by cctl. Refuse symlinks, non-regular files,
 * non-root-owned files, and directories that could redirect cleanup. */
static int cctl_uninstall_check_file(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0)
        return errno == ENOENT ? 0 : -1;
    if (!S_ISREG(st.st_mode) || st.st_uid != 0) {
        errno = EPERM;
        return -1;
    }
    return 0;
}

static int cctl_uninstall_check_dir(const char *path, struct stat *out)
{
    struct stat st;
    if (lstat(path, &st) != 0)
        return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode) || st.st_uid != 0 || (st.st_mode & 0022) != 0) {
        errno = EPERM;
        return -1;
    }
    if (out) *out = st;
    return 1;
}

static int cctl_uninstall_validate_tree(const char *path, dev_t device)
{
    struct stat st;
    if (lstat(path, &st) != 0) return -1;
    if (st.st_dev != device || st.st_uid != 0) { errno = EPERM; return -1; }
    if (S_ISLNK(st.st_mode) || S_ISREG(st.st_mode)) return 0;
    if (!S_ISDIR(st.st_mode) || (st.st_mode & 0022) != 0) {
        errno = EPERM;
        return -1;
    }

    DIR *dir = opendir(path);
    if (!dir) return -1;
    int failed = 0;
    struct dirent *entry;
    for (;;) {
        errno = 0;
        entry = readdir(dir);
        if (!entry) {
            if (errno != 0) failed = 1;
            break;
        }
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;
        char child[PATH_MAX];
        int n = snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        if (n < 0 || (size_t)n >= sizeof(child) ||
            cctl_uninstall_validate_tree(child, device) != 0) {
            failed = 1;
            break;
        }
    }
    closedir(dir);
    if (failed && errno == 0) errno = EPERM;
    return failed ? -1 : 0;
}

static int cctl_uninstall_remove_tree(const char *path, dev_t device)
{
    DIR *dir = opendir(path);
    if (!dir) return -1;
    int failed = 0;
    struct dirent *entry;
    for (;;) {
        errno = 0;
        entry = readdir(dir);
        if (!entry) {
            if (errno != 0) failed = 1;
            break;
        }
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;
        char child[PATH_MAX];
        int n = snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) { errno = ENAMETOOLONG; failed = 1; break; }
        struct stat st;
        if (lstat(child, &st) != 0) { failed = 1; break; }
        if (st.st_dev != device) { errno = EPERM; failed = 1; break; }
        if (S_ISDIR(st.st_mode)) {
            if (cctl_uninstall_remove_tree(child, device) != 0) {
                failed = 1;
                break;
            }
        } else if (unlink(child) != 0) {
            failed = 1;
            break;
        }
    }
    closedir(dir);
    if (failed) return -1;
    return rmdir(path);
}

static int cctl_uninstall_remove_file(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0)
        return errno == ENOENT ? 0 : -1;
    if (!S_ISREG(st.st_mode) || st.st_uid != 0) { errno = EPERM; return -1; }
    return unlink(path);
}

/* Both install and uninstall replace or remove the on-disk binary, so stop
 * the long-lived workers first. The fan worker restores EC auto on exit;
 * repeat the request explicitly in case it was killed without doing so. */
static void warn_managed_daemons(void)
{
    struct fancurve_state fc;
    struct kbe_state kb;
    int fc_on = fc_is_running(&fc);
    int kbe_on = kbe_is_running(&kb);
    if (!fc_on && !kbe_on)
        return;
    cctl_stream_printf("%sNote:%s running fan-curve/keyboard effects will be stopped.\n",
                       C_YLW, C_RST);
}

static int stop_managed_daemons(void)
{
    struct fancurve_state fc;
    int had_curve = fc_is_running(&fc);

    if (fc_stop_worker(1, 0) != 0)
        return -1;

    /* Prefer tuxedo_io; fall back to direct EC control. Only touch the fans
     * when a curve was active, so machines without fan hardware are left
     * alone. */
    if (had_curve && fc_auto_all_quiet() != 0)
        fc_auto_direct();

    kbe_stop(1);
    return 0;
}

static int cmd_uninstall(int argc, char **argv)
{
    (void)argv;
    if (argc != 2)
        return fail("'cctl uninstall' does not accept arguments");
    if (!is_installed_systemwide())
        return fail("'cctl uninstall' is available only from the installed /usr/local/bin/cctl binary");

    int module_stack_loaded = drivers_loaded();

    static const char *const files[] = {
        USER_PROFILE_FILE,
        CCTL_SETTINGS_FILE,
        LEGACY_USER_PROFILE_FILE,
        "/etc/sudoers.d/cctl",
        "/etc/sudoers.d/cctl.bak",
        "/etc/sudoers.d/.cctl.tmp",
        "/usr/local/bin/cctl"
    };
    static const char *const parent_dirs[] = {
        "/etc", "/etc/sudoers.d", "/usr", "/usr/local",
        "/usr/local/bin", "/var", "/var/lib"
    };
    for (size_t i = 0; i < sizeof(parent_dirs) / sizeof(parent_dirs[0]); i++) {
        if (cctl_uninstall_check_dir(parent_dirs[i], NULL) != 1)
            return fail("Refusing uninstall because %s is missing or unsafe", parent_dirs[i]);
    }
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        if (cctl_uninstall_check_file(files[i]) != 0)
            return fail("Refusing to remove unexpected file at %s", files[i]);
    }

    int have_etc_cctl = cctl_uninstall_check_dir("/etc/cctl", NULL);
    if (have_etc_cctl < 0)
        return fail("Refusing to remove unexpected directory at /etc/cctl");

    struct stat data_dir;
    int have_data_dir = cctl_uninstall_check_dir("/var/lib/cctl", &data_dir);
    if (have_data_dir < 0)
        return fail("Refusing to remove unexpected directory at /var/lib/cctl");
    struct stat varlib_dir;
    if (have_data_dir &&
        (cctl_uninstall_check_dir("/var/lib", &varlib_dir) != 1 ||
         data_dir.st_dev != varlib_dir.st_dev))
        return fail("Refusing to remove /var/lib/cctl because it is on a different filesystem");
    if (have_data_dir && cctl_uninstall_validate_tree("/var/lib/cctl", data_dir.st_dev) != 0)
        return fail("Refusing to remove unsafe contents under /var/lib/cctl");

    warn_managed_daemons();
    if (module_stack_loaded) {
        cctl_stream_fprintf(stderr,
                "TUXEDO/Clevo drivers are loaded. Use 'cctl drivers-manage' to uninstall them first.\n");
        if (!cctl_uninstall_yes("Proceed anyway and uninstall cctl only, leaving the drivers installed? Type 'yes' to continue: "))
            return 0;
    } else if (!cctl_uninstall_yes(
                   "This removes cctl, its profiles, sudo rule, and saved data. Type 'yes' to continue: ")) {
        return 0;
    }

    /* Stop workers before removing the binary so they cannot keep running
     * from a deleted executable and holding hardware state. */
    if (stop_managed_daemons() != 0) {
        cctl_stream_fprintf(stderr,
                "Error: could not stop the active fan-curve worker; uninstall aborted.\n");
        return 1;
    }

    static const char *const runtime_files[] = {
        "/run/cctl_curve.state",
        "/run/cctl_curve.lock",
        "/run/cctl_curve.fifo",
        "/run/cctl_kbe.state",
        "/run/cctl_kbe.lock",
        "/run/cctl/mode"
    };
    for (size_t i = 0; i < sizeof(runtime_files) / sizeof(runtime_files[0]); i++)
        unlink(runtime_files[i]);
    rmdir("/run/cctl");

    for (size_t i = 0; i < 3; i++) {
        if (cctl_uninstall_remove_file(files[i]) != 0) {
            cctl_stream_perror("Error removing cctl profiles or settings");
            return 1;
        }
    }
    if (have_etc_cctl) {
        if (rmdir("/etc/cctl") != 0) {
            if (errno == ENOTEMPTY || errno == EEXIST)
                cctl_stream_fprintf(stderr, "Keeping /etc/cctl because it contains other files.\n");
            else {
                cctl_stream_perror("Error removing /etc/cctl");
                return 1;
            }
        }
    }

    for (size_t i = 3; i < 6; i++) {
        if (cctl_uninstall_remove_file(files[i]) != 0) {
            cctl_stream_perror("Error removing cctl sudoers files");
            return 1;
        }
    }
    if (cctl_uninstall_remove_file(files[6]) != 0) {
        cctl_stream_perror("Error removing /usr/local/bin/cctl");
        return 1;
    }
    if (have_data_dir && cctl_uninstall_remove_tree("/var/lib/cctl", data_dir.st_dev) != 0) {
        cctl_stream_perror("Error removing /var/lib/cctl data");
        return 1;
    }

    stream_text("cctl was uninstalled. TUXEDO/Clevo drivers, if installed, were left untouched.", STREAM_DELAY_US);
    return 0;
}

static int cmd_install(int argc, char **argv)
{
    int force = 0;
    int noconfirm = 0;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--force") == 0)
            force = 1;
        else if (strcmp(argv[i], "--noconfirm") == 0)
            noconfirm = 1;
        else
            return fail("Usage: cctl install [--force] [--noconfirm]");
    }

    /* needs_root=0 in the command table: main() does NOT pre-elevate.
     * The readlink/microversion checks below run unprivileged;
     * require_root() re-execs us as root only after they pass — do not
     * assume EUID==0 at this point. */
    char src[PATH_MAX];
    if (get_self_exe(src, sizeof(src)) < 0) {
        cctl_stream_perror("Error: cannot determine running binary path");
        return 1;
    }

    /* If running from /usr/local/bin/cctl directly, it's already installed */
    if (strcmp(src, "/usr/local/bin/cctl") == 0) {
        stream_printf(STREAM_DELAY_US, "cctl is already installed at /usr/local/bin/cctl\n");
        return 0;
    }

    /* Check microversion of currently installed binary */
    int installed_ver = get_installed_microversion();
    if (!force && installed_ver > CCTL_MICROVERSION) {
        stream_printf(STREAM_DELAY_US, "Installed cctl is newer (build %d > build %d). Use --force to downgrade.\n",
               installed_ver, CCTL_MICROVERSION);
        return 0;
    }

    require_root(argc, argv);

    /* Confirmation prompt: simple enter is not allowed, must type y or n.
     * --noconfirm skips both this and the sudoers-scope prompt. */
    warn_managed_daemons();
    if (!noconfirm) {
        if (installed_ver == CCTL_MICROVERSION)
            stream_printf(STREAM_DELAY_US, "Reinstall cctl at /usr/local/bin/cctl (build %d)? [y/n] ", CCTL_MICROVERSION);
        else if (installed_ver > 0)
            stream_printf(STREAM_DELAY_US, "Upgrade cctl at /usr/local/bin/cctl (build %d → build %d)? [y/n] ",
                   installed_ver, CCTL_MICROVERSION);
        else
            stream_printf(STREAM_DELAY_US, "Install cctl to /usr/local/bin/cctl with passwordless sudo? [y/n] ");
        fflush(stdout);

        char ans[32] = {0};
        if (!fgets(ans, sizeof(ans), stdin) ||
            (ans[0] != 'y' && ans[0] != 'Y') ||
            (ans[1] != '\n' && strcasecmp(ans, "yes\n") != 0)) {
            stream_printf(STREAM_DELAY_US, "Aborted.\n");
            return 0;
        }
    }

    /* Determine the human user (prefer the sudo invoker) before configuring
     * the sudoers rule. */
    const char *user = getenv("SUDO_USER");
    if (!user || !*user) user = getenv("USER");
    if (!user || !*user) {
        struct passwd *pw = getpwuid(getuid());
        user = (pw && pw->pw_name) ? pw->pw_name : "root";
    }

    int all_users = noconfirm ? 0 : install_choose_sudo_scope(user);

    /* Stop the old binary's workers before replacing it on disk. */
    if (stop_managed_daemons() != 0) {
        cctl_stream_fprintf(stderr,
                "Error: could not stop the active fan-curve worker; install aborted.\n");
        return 1;
    }

    /* Keep the interactive confirmation prompt character-streamed, then
     * present install progress and completion one line at a time. */
    g_stream_mode = STREAM_MODE_LINE;
    g_stream_line = 0;

    if (installed_ver > 0)
        stream_printf(STREAM_DELAY_US, "%sUpgrading cctl...%s\n", C_CYN, C_RST);
    else
        stream_printf(STREAM_DELAY_US, "%sInstalling cctl...%s\n", C_CYN, C_RST);

    /* Cache the matching driver archive when possible, but keep cctl
     * installation independent of network availability. */
    int stale_driver_cache = 0;
    int drivers_cached = drivers_cache_warm(src, &stale_driver_cache) == 0;

    /* 1. Copy binary to /usr/local/bin/cctl with mode 0755 */
    char *const args[] = { "install", "-m", "755", src, "/usr/local/bin/cctl", NULL };
    if (run(args, 0, NULL, 0) != 0) {
        cctl_stream_fprintf(stderr, "Error: failed to install binary to /usr/local/bin/cctl\n");
        return 1;
    }
    stream_printf(STREAM_DELAY_US, "Installed: /usr/local/bin/cctl (from %s)\n", src);

    /* 2. Write sudoers.d/cctl granting passwordless sudo.
     *    Order matters:
     *      a) validate the username charset before it goes near the file,
     *      b) back up the existing rule (cctl.bak — sudo's includedir skips
     *         names containing '.', so the backup can never be auto-loaded),
     *      c) write the new rule to a 0440 temp file,
     *      d) validate it with `visudo -c -f`,
     *      e) rename it into place ONLY if it parses cleanly.
     *    A rejected rule never replaces a working one, and sudo can never
     *    be locked out by a bad install. */
    if (!all_users && !sudoers_user_is_safe(user)) {
        cctl_stream_fprintf(stderr, "Error: username '%s' is not safe to write into sudoers.\n", user);
        cctl_stream_fprintf(stderr, "       Allowed: first character [A-Za-z_], then [A-Za-z0-9_-].\n");
        cctl_stream_fprintf(stderr, "       Create the rule manually with mode 0440:\n");
        cctl_stream_fprintf(stderr, "         echo '<user> ALL=(ALL) NOPASSWD: /usr/local/bin/cctl' "
                        "| sudo EDITOR=tee visudo -f /etc/sudoers.d/cctl\n");
        return 1;
    }

    const char *sudoers     = "/etc/sudoers.d/cctl";
    const char *sudoers_tmp = "/etc/sudoers.d/.cctl.tmp";
    const char *sudoers_bak = "/etc/sudoers.d/cctl.bak";

    if (access(sudoers, R_OK) == 0) {
        char *const bak_args[] = { "/bin/cp", "-p",
                                   (char *)sudoers, (char *)sudoers_bak, NULL };
        if (run(bak_args, 0, NULL, 0) != 0)
            cctl_stream_fprintf(stderr, "Warning: could not back up existing sudoers rule to %s\n",
                    sudoers_bak);
    }

    unlink(sudoers_tmp); /* stale temp from an earlier failed run */
    int sfd = open(sudoers_tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0440);
    if (sfd < 0) {
        cctl_stream_perror("Error: cannot create sudoers temp file");
        return 1;
    }
    char rule[320];
    if (sudoers_rule_for(user, all_users, rule, sizeof(rule)) != 0) {
        cctl_stream_fprintf(stderr, "Error: generated sudoers rule is too long.\n");
        close(sfd);
        unlink(sudoers_tmp);
        return 1;
    }
    int rule_len = (int)strlen(rule);
    ssize_t w = write(sfd, rule, (size_t)rule_len);
    int close_rc = close(sfd);
    if (w != rule_len || close_rc != 0) {
        cctl_stream_perror("Error: cannot write sudoers temp file");
        unlink(sudoers_tmp);
        return 1;
    }

    const char *visudo_path = NULL;
    if (access("/usr/sbin/visudo", X_OK) == 0)     visudo_path = "/usr/sbin/visudo";
    else if (access("/usr/bin/visudo", X_OK) == 0) visudo_path = "/usr/bin/visudo";
    else if (access("/sbin/visudo", X_OK) == 0)    visudo_path = "/sbin/visudo";

    if (visudo_path) {
        char *const v_args[] = { (char *)visudo_path, "-c", "-f",
                                 (char *)sudoers_tmp, NULL };
        if (run(v_args, 0, NULL, 0) != 0) {
            cctl_stream_fprintf(stderr,
                    "Error: visudo rejected the generated sudoers rule — "
                    "keeping the existing one.\n");
            unlink(sudoers_tmp);
            return 1;
        }
    } else {
        cctl_stream_fprintf(stderr,
                "Warning: visudo not found — installing rule without syntax validation.\n");
    }

    if (rename(sudoers_tmp, sudoers) != 0) {
        cctl_stream_perror("Error: cannot move sudoers rule into place");
        unlink(sudoers_tmp);
        return 1;
    }
    chmod(sudoers, 0440); /* rename preserves 0440; enforce explicitly anyway */
    stream_printf(STREAM_DELAY_US, "%sSudoers:%s %s (passwordless sudo for %s)\n", C_GRN, C_RST,
           sudoers, all_users ? "all users" : user);
    if (all_users)
        stream_printf(STREAM_DELAY_US, "%sWarning:%s every local account can now run cctl as root without a password.\n",
               C_YLW, C_RST);

    stream_printf(STREAM_DELAY_US, "\n%sDone.%s cctl is installed to /usr/local/bin/cctl and passwordless sudo is configured.\n",
           C_GRN, C_RST);
    stream_printf(STREAM_DELAY_US, "Privileged commands will auto-elevate seamlessly without needing any shell alias.\n");
    if (drivers_cached && stale_driver_cache)
        stream_printf(STREAM_DELAY_US, "%sNote:%s A new drivers cache was downloaded (replacing the old one). Reinstalling the drivers is recommended; use 'cctl drivers-manage' to reinstall.\n",
               C_YLW, C_RST);
    else if (!drivers_cached && stale_driver_cache)
        stream_printf(STREAM_DELAY_US, "%sNote:%s An older driver package remains in the cache. Run 'cctl drivers-manage' to refresh it; if its checksum does not match, update cctl first.\n",
               C_YLW, C_RST);
    else if (!drivers_cached)
        stream_printf(STREAM_DELAY_US, "%sNote:%s Driver package was not cached. Run 'cctl drivers-manage' when online; if its checksum does not match, update cctl first.\n",
               C_YLW, C_RST);
    return 0;
}
