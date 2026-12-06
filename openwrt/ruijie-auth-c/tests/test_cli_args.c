#include "test.h"

#include "cli_args.h"
#include "util.h"

#include <stdlib.h>

static void test_basic(void)
{
    flagset *set = flagset_new("status");
    int as_json = 0;
    char *file = NULL;
    int lines = 0;
    char *args[] = {"--json", "-file", "/tmp/x", "--lines=5", "rest"};
    char err[128];

    flagset_bool(set, "json", "输出 JSON", 0, &as_json);
    flagset_string(set, "file", "状态文件路径", "default", &file);
    flagset_int(set, "lines", "行数", 300, &lines);
    T_INT(flagset_parse(set, args, 5, err, sizeof err), 0);
    T_INT(as_json, 1);
    T_STREQ(file, "/tmp/x");
    T_INT(lines, 5);
    {
        int count = 0;
        char **rest = flagset_args(set, &count);

        T_INT(count, 1);
        T_STREQ(rest[0], "rest");
    }
    flagset_free(set);
}

static void test_bool_forms(void)
{
    flagset *set = flagset_new("x");
    int flag = 0;
    char *args1[] = {"-flag=false"};
    char *args2[] = {"--flag", "0"};
    char *args3[] = {"--flag=false", "pos"};
    char err[128];

    flagset_bool(set, "flag", "f", 1, &flag);
    T_INT(flagset_parse(set, args1, 1, err, sizeof err), 0);
    T_INT(flag, 0);
    /* Booleans never consume the next argument. */
    T_INT(flagset_parse(set, args2, 2, err, sizeof err), 0);
    T_INT(flag, 1);
    T_INT(flagset_parse(set, args3, 2, err, sizeof err), 0);
    T_INT(flag, 0);
    {
        int count = 0;
        char **rest = flagset_args(set, &count);

        T_INT(count, 1);
        T_STREQ(rest[0], "pos");
    }
    flagset_free(set);
}

static void test_terminator(void)
{
    flagset *set = flagset_new("x");
    int flag = 0;
    char *args[] = {"a", "--flag"};
    char *args2[] = {"--", "--flag"};
    char err[128];

    flagset_bool(set, "flag", "f", 0, &flag);
    T_INT(flagset_parse(set, args, 2, err, sizeof err), 0);
    T_INT(flag, 0);
    {
        int count = 0;
        char **rest = flagset_args(set, &count);

        T_INT(count, 2);
        T_STREQ(rest[0], "a");
        T_STREQ(rest[1], "--flag");
    }
    T_INT(flagset_parse(set, args2, 2, err, sizeof err), 0);
    T_INT(flag, 0);
    {
        int count = 0;
        char **rest = flagset_args(set, &count);

        T_INT(count, 1);
        T_STREQ(rest[0], "--flag");
    }
    flagset_free(set);
}

static void test_errors(void)
{
    flagset *set = flagset_new("x");
    int flag = 0;
    char *file = NULL;
    int number = 0;
    char *unknown[] = {"--nope"};
    char *missing[] = {"--file"};
    char *bad_int[] = {"--number", "abc"};
    char *bad_bool[] = {"--flag=maybe"};
    char *help[] = {"-h"};
    char err[128];

    flagset_bool(set, "flag", "f", 0, &flag);
    flagset_string(set, "file", "f", "", &file);
    flagset_int(set, "number", "n", 0, &number);

    T_INT(flagset_parse(set, unknown, 1, err, sizeof err), 1);
    T_CHECK(str_contains(err, "flag provided but not defined: -nope"));
    T_INT(flagset_parse(set, missing, 1, err, sizeof err), 1);
    T_CHECK(str_contains(err, "flag needs an argument: -file"));
    T_INT(flagset_parse(set, bad_int, 2, err, sizeof err), 1);
    T_CHECK(str_contains(err, "invalid value \"abc\" for flag -number"));
    T_INT(flagset_parse(set, bad_bool, 1, err, sizeof err), 1);
    T_CHECK(str_contains(err, "invalid boolean value"));
    T_INT(flagset_parse(set, help, 1, err, sizeof err), 2);
    flagset_free(set);
}

void test_cli_args_run(void)
{
    test_basic();
    test_bool_forms();
    test_terminator();
    test_errors();
}
