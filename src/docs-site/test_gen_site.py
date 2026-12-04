"""Tests for gen_site.py, the docs site generator.

SPDX-License-Identifier: MIT
Copyright (C) 2026 RetroCore Labs

Run from src/docs-site:  python3 -m unittest -v test_gen_site
(ctest runs it as the test "gen_site").
"""

import unittest

import gen_site

HEADER = """/*
 * demo.h - a demo header.
 *
 * Intro text.
 */
#ifndef DEMO_H
#define DEMO_H

#include <stdint.h>

/* Result codes. */
typedef enum
{
    DEMO_OK = 0, /* fine */
    DEMO_BAD = -1
} DemoResult;

#define DEMO_MAX 4u /* engine choice */

typedef struct
{
    int a;
} DemoThing;

/* A host function. */
typedef int (*DemoFn)(void *user, DemoThing *t);

/* Two readers under one comment. */
int demo_read(DemoThing *t, uint8_t *out);
int demo_skip(DemoThing *t,
              int n); /* move on */

#endif /* DEMO_H */
"""


class ParseHeader(unittest.TestCase):
    def setUp(self):
        self.intro, self.items = gen_site.parse_header(HEADER)

    def names(self):
        return [n for it in self.items for n in it["names"]]

    def test_intro_is_the_file_comment(self):
        self.assertIn("a demo header", self.intro)
        self.assertNotIn("DEMO_H", self.intro)

    def test_every_declaration_is_found(self):
        self.assertEqual(["DemoResult", "DEMO_MAX", "DemoThing", "DemoFn", "demo_read",
                          "demo_skip"], self.names())

    def test_comment_belongs_to_the_next_item(self):
        self.assertEqual("Result codes.", self.items[0]["comment"])
        self.assertEqual("", self.items[2]["comment"])  # no comment: empty, never invented

    def test_one_comment_two_functions(self):
        it = self.items[4]
        self.assertEqual(["demo_read", "demo_skip"], it["names"])
        self.assertEqual("Two readers under one comment.", it["comment"])
        self.assertIn("int n); /* move on */", it["source"])

    def test_kinds(self):
        kinds = {n: it["kind"] for it in self.items for n in it["names"]}
        self.assertEqual("type", kinds["DemoResult"])
        self.assertEqual("type", kinds["DemoFn"])
        self.assertEqual("macro", kinds["DEMO_MAX"])
        self.assertEqual("function", kinds["demo_read"])

    def test_line_numbers_point_at_the_declaration(self):
        self.assertEqual(12, self.items[0]["line"])
        self.assertEqual([29, 30], self.items[4]["lines"])  # each name its own line

    def test_types_used(self):
        used = gen_site.words_used(self.items[4]["source"], {"DemoThing", "DemoResult"})
        self.assertEqual(["DemoThing"], used)


class Definitions(unittest.TestCase):
    def test_definition_line_not_the_prototype(self):
        src = "int demo_read(DemoThing *t, uint8_t *out);\n\nint demo_read(DemoThing *t, uint8_t *out)\n{\n"
        self.assertEqual(3, gen_site.find_definition(src, "demo_read"))

    def test_no_definition(self):
        self.assertIsNone(gen_site.find_definition("x = demo_read(t, o);\n", "demo_read"))


if __name__ == "__main__":
    unittest.main()
