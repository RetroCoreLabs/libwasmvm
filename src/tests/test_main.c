/*
 * test_main.c - runs every libwasmvm unit test, or those whose name contains argv[1].
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * Exit code 0 when every check passed, 1 otherwise. Prints one line per
 * failed check and a total at the end.
 *
 * Usage: wasmvm_unit_tests [--results] [filter]
 *   --results  also print one line per test that ran, "PASS name" or
 *              "FAIL name", for the CI test report (src/tools/test_report.py).
 */
#include <stdio.h>
#include <string.h>

#include "test_util.h"

static int s_checks;
static int s_failed_checks;
static int s_test_failed;
static int s_results;

int test_check(int cond, const char *expr, const char *file, int line)
{
    s_checks++;
    if (!cond)
    {
        s_failed_checks++;
        s_test_failed = 1;
        printf("  FAIL %s:%d: %s\n", file, line, expr);
    }
    return cond;
}

static void run_table(const TestCase *table, size_t count, const char *filter, int *run,
                      int *failed)
{
    size_t i;

    for (i = 0; i < count; i++)
    {
        if (filter != NULL && strstr(table[i].name, filter) == NULL)
        {
            continue;
        }
        s_test_failed = 0;
        table[i].fn();
        (*run)++;
        if (s_test_failed)
        {
            (*failed)++;
            printf("FAILED %s\n", table[i].name);
        }
        if (s_results)
        {
            printf("%s %s\n", s_test_failed ? "FAIL" : "PASS", table[i].name);
        }
    }
}

int main(int argc, char **argv)
{
    const char *filter = NULL;
    int run = 0;
    int failed = 0;
    int i;

    for (i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "--results") == 0)
        {
            s_results = 1;
        }
        else
        {
            filter = argv[i];
        }
    }

    run_table(g_leb_tests, g_leb_test_count, filter, &run, &failed);
    run_table(g_decode_tests, g_decode_test_count, filter, &run, &failed);
    run_table(g_fuzz_tests, g_fuzz_test_count, filter, &run, &failed);
    run_table(g_validate_tests, g_validate_test_count, filter, &run, &failed);
    run_table(g_exec_tests, g_exec_test_count, filter, &run, &failed);
    run_table(g_link_tests, g_link_test_count, filter, &run, &failed);
    run_table(g_simd_tests, g_simd_test_count, filter, &run, &failed);
    run_table(g_snx_tests, g_snx_test_count, filter, &run, &failed);
    printf("%d tests, %d failed; %d checks, %d failed\n", run, failed, s_checks,
           s_failed_checks);
    return (failed == 0) ? 0 : 1;
}
