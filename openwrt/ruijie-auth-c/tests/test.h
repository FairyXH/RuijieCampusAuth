#ifndef RUIJIE_TEST_H
#define RUIJIE_TEST_H

#include <stdio.h>
#include <string.h>

extern int test_checks;
extern int test_failures;

#define T_CHECK(cond)                                                       \
    do {                                                                    \
        test_checks++;                                                      \
        if (!(cond)) {                                                      \
            test_failures++;                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
        }                                                                   \
    } while (0)

#define T_STREQ(actual, expected)                                           \
    do {                                                                    \
        const char *a_ = (actual);                                          \
        const char *e_ = (expected);                                        \
        test_checks++;                                                      \
        if (!a_ || !e_ || strcmp(a_, e_) != 0) {                            \
            test_failures++;                                                \
            printf("FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__,    \
                   a_ ? a_ : "(null)", e_ ? e_ : "(null)");                 \
        }                                                                   \
    } while (0)

#define T_INT(actual, expected)                                             \
    do {                                                                    \
        long long a_ = (long long)(actual);                                 \
        long long e_ = (long long)(expected);                               \
        test_checks++;                                                      \
        if (a_ != e_) {                                                     \
            test_failures++;                                                \
            printf("FAIL %s:%d: %lld != %lld\n", __FILE__, __LINE__, a_,    \
                   e_);                                                     \
        }                                                                   \
    } while (0)

void test_config_run(void);
void test_profile_run(void);
void test_cli_args_run(void);
void test_json_run(void);
void test_status_run(void);
void test_privateprops_run(void);
void test_dircomm_run(void);

#endif /* RUIJIE_TEST_H */
