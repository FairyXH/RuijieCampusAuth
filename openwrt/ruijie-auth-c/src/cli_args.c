#include "cli_args.h"

#include "util.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

enum {
    FLAG_BOOL = 0,
    FLAG_STRING,
    FLAG_INT
};

typedef struct {
    char *name;
    int type;
    char *usage;
    int bool_default;
    char *string_default;
    int int_default;
    int *bool_target;
    char **string_target;
    int *int_target;
} flag_entry;

struct flagset {
    char *name;
    flag_entry *entries;
    int count;
    int cap;
    char **args;
    int arg_count;
};

flagset *flagset_new(const char *name)
{
    flagset *set = xcalloc(1, sizeof *set);

    set->name = xstrdup(name ? name : "");
    return set;
}

void flagset_free(flagset *set)
{
    int i;

    if (!set)
        return;
    for (i = 0; i < set->count; i++) {
        free(set->entries[i].name);
        free(set->entries[i].usage);
        free(set->entries[i].string_default);
    }
    free(set->entries);
    free(set->args);
    free(set->name);
    free(set);
}

static flag_entry *append_entry(flagset *set, const char *name, int type,
                                const char *usage)
{
    flag_entry *entry;

    if (set->count == set->cap) {
        set->cap = set->cap ? set->cap * 2 : 8;
        set->entries =
            xrealloc(set->entries, (size_t)set->cap * sizeof *set->entries);
    }
    entry = &set->entries[set->count++];
    memset(entry, 0, sizeof *entry);
    entry->name = xstrdup(name);
    entry->type = type;
    entry->usage = xstrdup(usage ? usage : "");
    return entry;
}

void flagset_bool(flagset *set, const char *name, const char *usage,
                  int value, int *target)
{
    flag_entry *entry = append_entry(set, name, FLAG_BOOL, usage);

    entry->bool_default = value;
    entry->bool_target = target;
    *target = value;
}

void flagset_string(flagset *set, const char *name, const char *usage,
                    const char *value, char **target)
{
    flag_entry *entry = append_entry(set, name, FLAG_STRING, usage);

    entry->string_default = xstrdup(value ? value : "");
    entry->string_target = target;
    *target = (char *)entry->string_default;
}

void flagset_int(flagset *set, const char *name, const char *usage, int value,
                 int *target)
{
    flag_entry *entry = append_entry(set, name, FLAG_INT, usage);

    entry->int_default = value;
    entry->int_target = target;
    *target = value;
}

static flag_entry *find_entry(flagset *set, const char *name)
{
    int i;

    for (i = 0; i < set->count; i++) {
        if (str_eq(set->entries[i].name, name))
            return &set->entries[i];
    }
    return NULL;
}

static int parse_bool(const char *text, int *out)
{
    if (str_eq(text, "1") || str_eq_ci(text, "t") ||
        str_eq_ci(text, "true") || str_eq_ci(text, "TRUE") ||
        str_eq_ci(text, "True"))
        {
        *out = 1;
        return 1;
    }
    if (str_eq(text, "0") || str_eq_ci(text, "f") ||
        str_eq_ci(text, "false") || str_eq_ci(text, "FALSE") ||
        str_eq_ci(text, "False")) {
        *out = 0;
        return 1;
    }
    return 0;
}

int flagset_parse(flagset *set, char **args, int count, char *err,
                  size_t errcap)
{
    int i = 0;

    set->args = xcalloc((size_t)(count ? count : 1), sizeof *set->args);
    set->arg_count = 0;
    while (i < count) {
        char *arg = args[i];
        char *body;
        char *name;
        char namebuf[128];
        char *value = NULL;
        flag_entry *entry;

        if (arg[0] != '-' || arg[1] == '\0')
            break; /* "-" and non-flags stop parsing */
        body = arg + 1;
        if (*body == '-') {
            body++;
            if (*body == '\0') {
                i++;
                break; /* "--" terminates flags */
            }
        }
        if (*body == '-' || *body == '=') {
            set_error(err, errcap, "bad flag syntax: %s", arg);
            return 1;
        }
        {
            /* Go's flag package never mutates the argument vector; copy the
             * name so literal argv arrays stay safe. */
            const char *equals = strchr(body, '=');
            size_t namelen = equals ? (size_t)(equals - body) : strlen(body);

            if (namelen >= sizeof namebuf) {
                set_error(err, errcap, "flag provided but not defined: -%s",
                          body);
                return 1;
            }
            memcpy(namebuf, body, namelen);
            namebuf[namelen] = '\0';
            name = namebuf;
            if (equals)
                value = (char *)equals + 1;
        }
        if (str_eq(name, "h") || str_eq(name, "help"))
            return 2;
        entry = find_entry(set, name);
        if (!entry) {
            set_error(err, errcap, "flag provided but not defined: -%s", name);
            return 1;
        }
        if (entry->type == FLAG_BOOL) {
            if (value) {
                int parsed;

                if (!parse_bool(value, &parsed)) {
                    set_error(err, errcap,
                              "invalid boolean value \"%s\" for -%s: parse "
                              "error",
                              value, name);
                    return 1;
                }
                *entry->bool_target = parsed;
            } else {
                *entry->bool_target = 1;
            }
            i++;
            continue;
        }
        if (!value) {
            if (i + 1 >= count) {
                set_error(err, errcap, "flag needs an argument: -%s", name);
                return 1;
            }
            i++;
            value = args[i];
        }
        if (entry->type == FLAG_STRING) {
            *entry->string_target = value;
        } else {
            long parsed;

            if (!parse_int(value, &parsed)) {
                set_error(err, errcap,
                          "invalid value \"%s\" for flag -%s: parse error",
                          value, name);
                return 1;
            }
            *entry->int_target = (int)parsed;
        }
        i++;
    }
    for (; i < count; i++)
        set->args[set->arg_count++] = args[i];
    return 0;
}

const char *flagset_name(flagset *set)
{
    return set->name;
}

char **flagset_args(flagset *set, int *count)
{
    *count = set->arg_count;
    return set->args;
}

void flagset_print_defaults(flagset *set, FILE *stream)
{
    int i;

    for (i = 0; i < set->count; i++) {
        flag_entry *entry = &set->entries[i];

        fprintf(stream, "  -%s", entry->name);
        if (entry->type == FLAG_STRING)
            fprintf(stream, " string");
        else if (entry->type == FLAG_INT)
            fprintf(stream, " int");
        fprintf(stream, "\n    \t%s", entry->usage);
        if (entry->type == FLAG_STRING && entry->string_default[0])
            fprintf(stream, " (default \"%s\")", entry->string_default);
        if (entry->type == FLAG_INT && entry->int_default != 0)
            fprintf(stream, " (default %d)", entry->int_default);
        if (entry->type == FLAG_BOOL && entry->bool_default)
            fprintf(stream, " (default true)");
        fprintf(stream, "\n");
    }
}
