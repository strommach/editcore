#ifndef EDITCORE_TEST_FRAMEWORK_H
#define EDITCORE_TEST_FRAMEWORK_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int ec_tests_run = 0;
static int ec_tests_failed = 0;
static int ec_current_failed = 0;

#define EC_TEST(name) static void test_##name(void)

#define EC_RUN_TEST(name)                                                      \
    do {                                                                       \
        ec_tests_run++;                                                        \
        ec_current_failed = 0;                                                 \
        test_##name();                                                         \
        if (ec_current_failed) {                                               \
            ec_tests_failed++;                                                 \
            fprintf(stderr, "  [FAIL] %s\n", #name);                           \
        } else {                                                               \
            printf("  [PASS] %s\n", #name);                                    \
        }                                                                      \
    } while (0)

#define EC_FAIL(msg)                                                           \
    do {                                                                       \
        fprintf(stderr, "    %s:%d: %s\n", __FILE__, __LINE__, (msg));         \
        ec_current_failed = 1;                                                 \
        return;                                                                \
    } while (0)

#define EC_ASSERT(cond)                                                        \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "    %s:%d: assertion failed: %s\n", __FILE__,     \
                    __LINE__, #cond);                                          \
            ec_current_failed = 1;                                             \
            return;                                                            \
        }                                                                      \
    } while (0)

#define EC_ASSERT_EQ_SIZE(a, b)                                                \
    do {                                                                       \
        size_t ec_a_ = (size_t)(a);                                            \
        size_t ec_b_ = (size_t)(b);                                            \
        if (ec_a_ != ec_b_) {                                                  \
            fprintf(stderr, "    %s:%d: expected %zu, got %zu (%s == %s)\n",   \
                    __FILE__, __LINE__, ec_b_, ec_a_, #a, #b);                 \
            ec_current_failed = 1;                                             \
            return;                                                            \
        }                                                                      \
    } while (0)

#define EC_ASSERT_EQ_INT(a, b)                                                 \
    do {                                                                       \
        long long ec_a_ = (long long)(a);                                      \
        long long ec_b_ = (long long)(b);                                      \
        if (ec_a_ != ec_b_) {                                                  \
            fprintf(stderr, "    %s:%d: expected %lld, got %lld (%s == %s)\n", \
                    __FILE__, __LINE__, ec_b_, ec_a_, #a, #b);                 \
            ec_current_failed = 1;                                             \
            return;                                                            \
        }                                                                      \
    } while (0)

#define EC_ASSERT_MEM_EQ(a, b, len)                                            \
    do {                                                                       \
        size_t ec_len_ = (size_t)(len);                                        \
        if (ec_len_ > 0 && memcmp((a), (b), ec_len_) != 0) {                   \
            fprintf(stderr, "    %s:%d: memory mismatch (%zu bytes)\n",        \
                    __FILE__, __LINE__, ec_len_);                              \
            ec_current_failed = 1;                                             \
            return;                                                            \
        }                                                                      \
    } while (0)

#define EC_TEST_SUMMARY()                                                      \
    do {                                                                       \
        printf("Summary: %d/%d passed\n", ec_tests_run - ec_tests_failed,      \
               ec_tests_run);                                                  \
        return ec_tests_failed ? 1 : 0;                                        \
    } while (0)

#endif /* EDITCORE_TEST_FRAMEWORK_H */
