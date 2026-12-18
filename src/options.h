#ifndef OPTIONS_H
#define OPTIONS_H

#include "length.h"
#include "tunables.h"
#include <stdbool.h>

/* What the settings files and the command line say. */

typedef enum { DUPLEX_UNSET, DUPLEX_OFF, DUPLEX_LONG, DUPLEX_SHORT } DuplexWish;

typedef struct {
    char printer[NAME_LEN];     /* "": the one CUPS uses */
    int copies;
    char pages[PAGES_LEN];
    DuplexWish duplex;
    bool gray;
    bool landscape;             /* web pages are printed on sheets that are wider than tall */
    bool wait;                  /* the file is still being written: standard input says when it is done */
    bool now;                   /* print at once, with no window, if there is something to print */
    bool speech;
    PacLength text_size_min, text_size_max;
    bool has_min, has_max;
} Options;

/* A pac_config_load handler; data is the Options. */
bool options_config(const char *key, const char *value, void *data);

/* ARGS_BAD: getopt has said what is wrong, or a value is not good (said here). */
typedef enum { ARGS_RUN, ARGS_HELP, ARGS_BAD } ArgsResult;
/* The command line, over what the settings said. The files are argv[optind] on. */
ArgsResult options_args(Options *o, int argc, char **argv);

#endif
