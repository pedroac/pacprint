#define _GNU_SOURCE
#include "options.h"
#include "config_file.h"
#include "i18n.h"
#include "print.h"
#include "setting.h"
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const char *const app_name;

static bool parse_name(const char *value, char *out, size_t size) {
    size_t n = strlen(value);
    if (n == 0 || n >= size || value[0] == '-') return false;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)value[i] < ' ' || value[i] == ' ' || value[i] == '/') return false;   /* a CUPS name has none of these */
    memcpy(out, value, n + 1);
    return true;
}

static bool parse_copies(const char *value, int *out) {
    char *end;
    long v = strtol(value, &end, 10);
    if (end == value || *end != '\0' || v < 1 || v > COPIES_MAX) return false;
    *out = (int)v;
    return true;
}

/* The settings every pac tool shares go to pac_setting(); pacprint's own are read here. */
bool options_config(const char *key, const char *value, void *data) {
    Options *o = data;
    if (strcmp(key, "printer") == 0) return parse_name(value, o->printer, sizeof(o->printer));
    if (strcmp(key, "copies") == 0) return parse_copies(value, &o->copies);
    if (strcmp(key, "contrast") == 0) {
        if (strcmp(value, "normal") != 0 && strcmp(value, "high") != 0) return false;
        return pac_setting_set(key, value);
    }
    if (strcmp(key, "text_scale") == 0) {
        double scale;
        return pac_text_scale_parse(value, &scale) && pac_setting_set(key, value);
    }
    if (strcmp(key, "text_size_min") == 0 || strcmp(key, "text_size_max") == 0) {
        PacLength len;
        if (!pac_length_parse(value, &len)) return false;
        if (strcmp(key, "text_size_min") == 0) { o->text_size_min = len; o->has_min = true; }
        else { o->text_size_max = len; o->has_max = true; }
        return true;
    }
    if (strcmp(key, "landscape") == 0) return pac_config_bool(value, &o->landscape);
    if (strcmp(key, "speech") == 0) return pac_config_bool(value, &o->speech);
    if (strcmp(key, "font") == 0 || strcmp(key, "language") == 0) return pac_setting_set(key, value);
    return false;
}

ArgsResult options_args(Options *o, int argc, char **argv) {
    enum { OPT_DUPLEX_ARG = 256 };
    static const struct option longopts[] = {
        { "printer", required_argument, NULL, 'd' }, { "copies", required_argument, NULL, 'n' }, { "pages", required_argument, NULL, 'P' },
        { "duplex", required_argument, NULL, OPT_DUPLEX_ARG }, { "gray", no_argument, NULL, 'g' }, { "landscape", no_argument, NULL, 'L' }, { "now", no_argument, NULL, 'y' }, { "wait", no_argument, NULL, 'w' },
        { "help", no_argument, NULL, 'h' }, { 0, 0, 0, 0 },
    };
    int c;
    optind = 1;
    while ((c = getopt_long(argc, argv, "d:n:P:gLywh", longopts, NULL)) != -1) {
        switch (c) {
        case 'h': return ARGS_HELP;
        case 'd':
            if (!parse_name(optarg, o->printer, sizeof(o->printer))) {
                fprintf(stderr, _("%s: \"%s\" is not a printer name\n"), app_name, optarg);
                return ARGS_BAD;
            }
            break;
        case 'n':
            if (!parse_copies(optarg, &o->copies)) {
                fprintf(stderr, _("%s: copies is a number from 1 to %d\n"), app_name, COPIES_MAX);
                return ARGS_BAD;
            }
            break;
        case 'P':
            if (!print_pages_ok(optarg) || strlen(optarg) >= sizeof(o->pages)) {
                fprintf(stderr, _("%s: pages is like 1-3,5\n"), app_name);
                return ARGS_BAD;
            }
            snprintf(o->pages, sizeof(o->pages), "%s", optarg);
            break;
        case OPT_DUPLEX_ARG:
            if (strcmp(optarg, "off") == 0) o->duplex = DUPLEX_OFF;
            else if (strcmp(optarg, "long") == 0) o->duplex = DUPLEX_LONG;
            else if (strcmp(optarg, "short") == 0) o->duplex = DUPLEX_SHORT;
            else {
                fprintf(stderr, _("%s: --duplex is off, long or short\n"), app_name);
                return ARGS_BAD;
            }
            break;
        case 'g': o->gray = true; break;
        case 'L': o->landscape = true; break;
        case 'y': o->now = true; break;
        case 'w': o->wait = true; break;
        default: return ARGS_BAD;
        }
    }
    return ARGS_RUN;
}
