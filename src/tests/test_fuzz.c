/*
 * test_fuzz.c - feed damaged copies of the sample modules to the decoder.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (C) 2026 RetroCore Labs
 *
 * The decoder must never crash, read past the buffer or leak, whatever the
 * input. These tests are deterministic (no random numbers) so a failure can
 * be repeated. Run them under the sanitizer build (WASMVM_SANITIZE=ON) to
 * catch out-of-bounds reads and leaks.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "wasmvm/wasmvm_module.h"
#include "test_modules.h"
#include "test_util.h"

/* Every proper prefix of a valid non-empty module is refused: a module
 * cut inside a section is truncated, and a cut between sections leaves a
 * shorter module, which is only valid when a whole trailing section was
 * dropped. So: no crash, and a cut inside the header always fails. */
static void fuzz_truncations(void)
{
    size_t i;
    size_t n;

    for (i = 0; i < g_sample_module_count; i++)
    {
        const SampleModule *s = &g_sample_modules[i];
        uint8_t *copy = malloc(s->size);

        if (!CHECK(copy != NULL))
        {
            return;
        }
        for (n = 0; n < s->size; n++)
        {
            WasmvmModule m;
            int rc;

            /* Copy into an exact-size heap block so a read past n is seen
             * by the address sanitizer. */
            memcpy(copy, s->bytes, n);
            rc = wasmvm_module_decode(copy, n, &m, NULL);
            wasmvm_module_free(&m);
            if (n < 8)
            {
                CHECK_EQ(rc, WASMVM_ERR_TRUNCATED);
            }
            else
            {
                CHECK(rc <= 0);
            }
        }
        free(copy);
    }
}

/* Every single byte of every sample set to each of a few hostile values. */
static void fuzz_byte_values(void)
{
    static const uint8_t values[] = {0x00, 0x01, 0x0B, 0x40, 0x60, 0x7F, 0x80, 0xFF};
    size_t i;
    size_t pos;
    size_t v;

    for (i = 0; i < g_sample_module_count; i++)
    {
        const SampleModule *s = &g_sample_modules[i];
        uint8_t *copy = malloc(s->size);

        if (!CHECK(copy != NULL))
        {
            return;
        }
        for (pos = 0; pos < s->size; pos++)
        {
            for (v = 0; v < sizeof values; v++)
            {
                WasmvmModule m;
                int rc;

                memcpy(copy, s->bytes, s->size);
                copy[pos] = values[v];
                rc = wasmvm_module_decode(copy, s->size, &m, NULL);
                wasmvm_module_free(&m);
                CHECK(rc <= 0);
            }
        }
        free(copy);
    }
}

const TestCase g_fuzz_tests[] = {
    {"fuzz_truncations", fuzz_truncations},
    {"fuzz_byte_values", fuzz_byte_values},
};
const size_t g_fuzz_test_count = sizeof g_fuzz_tests / sizeof g_fuzz_tests[0];
