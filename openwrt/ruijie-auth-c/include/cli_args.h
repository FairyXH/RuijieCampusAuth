/*
 * A small reimplementation of Go's flag package semantics: single or double
 * dashes, -name=value, "--" terminates parsing, parsing stops at the first
 * non-flag argument, unknown flags and -h behave like flag.ExitOnError.
 */
#ifndef RUIJIE_CLI_ARGS_H
#define RUIJIE_CLI_ARGS_H

#include <stddef.h>
#include <stdio.h>

typedef struct flagset flagset;

flagset *flagset_new(const char *name);
void flagset_free(flagset *set);

void flagset_bool(flagset *set, const char *name, const char *usage,
                  int value, int *target);
void flagset_string(flagset *set, const char *name, const char *usage,
                    const char *value, char **target);
void flagset_int(flagset *set, const char *name, const char *usage, int value,
                 int *target);

/* Returns 0 on success, 1 on a parse error (err filled), 2 when -h/--help
 * was requested. */
int flagset_parse(flagset *set, char **args, int count, char *err,
                  size_t errcap);

const char *flagset_name(flagset *set);
char **flagset_args(flagset *set, int *count);
void flagset_print_defaults(flagset *set, FILE *stream);

#endif /* RUIJIE_CLI_ARGS_H */
