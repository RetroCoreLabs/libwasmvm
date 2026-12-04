/*
 * test_util.h - the small test harness used by the libwasmvm unit tests.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * A test is a `static void name(void)` function registered in a table.
 * CHECK records a failure with file and line and carries on.
 */
#ifndef TEST_UTIL_H
#define TEST_UTIL_H

#include <stddef.h>

typedef struct
{
    const char *name;
    void (*fn)(void);
} TestCase;

/* Record one check. Returns the condition so a test can stop early. */
int test_check(int cond, const char *expr, const char *file, int line);

#define CHECK(cond) test_check((cond) ? 1 : 0, #cond, __FILE__, __LINE__)
#define CHECK_EQ(a, b) test_check(((a) == (b)) ? 1 : 0, #a " == " #b, __FILE__, __LINE__)

/* Each test file provides one table and its size. */
extern const TestCase g_leb_tests[];
extern const size_t g_leb_test_count;
extern const TestCase g_decode_tests[];
extern const size_t g_decode_test_count;
extern const TestCase g_fuzz_tests[];
extern const size_t g_fuzz_test_count;

extern const TestCase g_validate_tests[];
extern const size_t g_validate_test_count;
extern const TestCase g_exec_tests[];
extern const size_t g_exec_test_count;
extern const TestCase g_link_tests[];
extern const size_t g_link_test_count;
extern const TestCase g_simd_tests[];
extern const size_t g_simd_test_count;
extern const TestCase g_snx_tests[];
extern const size_t g_snx_test_count;

#endif /* TEST_UTIL_H */
