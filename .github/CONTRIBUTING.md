# Contributing to libwasmvm

Thanks for looking. This file says how to get a build running, what the code is expected to look
like, and what will get a change sent back.

libwasmvm is a library: no program in `src/lib/` or `src/addons/` has a `main`. The engine
is `src/lib/`; add-ons (today `src/addons/snx/`) are separate library targets built on it,
and the engine never includes an add-on header. The spec suite runner in
`src/tools/` and the unit tests are the only programs, and neither is built when another project
adds libwasmvm as a subdirectory.

## Getting a build

| # | Requirement | How to check |
|---|---|---|
| 1 | A C11 compiler (`gcc` or `clang`) and CMake 3.16 or newer, on Linux or WSL | `gcc --version`, `cmake --version` |
| 2 | The spec suite submodule | `git submodule update --init src/external/testsuite` |
| 3 | `wast2json` from wabt (CI uses release 1.0.42) | `wast2json --version` |
| 4 | Python 3 for the report and site script tests | `python3 --version` |

```sh
# from the repository root
cmake -S src -B build -DCMAKE_BUILD_TYPE=Debug -DWASMVM_WERROR=ON -DWASMVM_WAST2JSON=<path to wast2json>
cmake --build build -j8
cd build && ctest --output-on-failure </dev/null
```

Run it once more with `-DWASMVM_SANITIZE=ON` (address and undefined-behaviour sanitizers) in a
second build folder before sending a change; CI runs both.

## What the code is expected to look like

- **Written from the specification.** The WebAssembly Core Specification, release 2.0, is the
  authority. No code is taken from other engines, and agreeing with another engine is not proof.
  Cite the section in a comment where a rule is implemented.
- **A test first.** A change to the engine comes with a unit test in `src/tests/` that fails
  before the change and passes after it. Never a standalone program that prints and exits.
- **No allowed number of failures.** A failing spec command is fixed, or written into
  `src/docs/BUGS.md` by file and line and stays red. "Not applicable" exists only for the two
  general rules in the header of `src/tools/wasmvm_wast.c`, and every such case is listed by name
  in the test report.
- **The library never prints and never exits.** Errors are returned as negative `WasmvmResult`
  codes; an add-on's own codes are -100 and below, in its own header.
- **Keep the comments, and add more.** A comment that records a specification clause or the
  reason a thing is NOT done the obvious way is the most valuable line in the file.
- **Plain words** in code, comments, commit messages and documentation.
- **No absolute machine paths** in any file. `python3 src/eng/check-docs.py .` checks the
  Markdown.

## The docs site

The site at retrocorelabs.github.io/libwasmvm/ is built by CI. To build it locally:

```sh
# from the repository root, after a ctest run in build/
python3 -m venv ~/venvs/libwasmvm-site
~/venvs/libwasmvm-site/bin/pip install -r src/docs-site/requirements.txt
build/wasmvm_unit_tests --results > build/unit-results.txt
python3 src/tools/test_report.py --unit build/unit-results.txt --spec-dir build/spec \
    --commit "$(git rev-parse HEAD)" --date "$(date -u '+%Y-%m-%d')" --md build/test-report.md
python3 src/docs-site/gen_site.py --report build/test-report.md --out build/site-src
~/venvs/libwasmvm-site/bin/mkdocs build --strict -f build/site-src/mkdocs.yml -d build/site
```

The architecture pictures in `src/docs/images/` (shown in the README and on the site) are drawn
from their SVG sources by a script, which needs Inkscape and the Lato font:

```sh
cd src/docs/images && python3 make_images.py
```

The API pages come from the comment above each declaration in `src/include/wasmvm/*.h` and
`src/addons/*/include/wasmvm/*.h`; to change a page, change the comment.

## Submitting a change

1. Branch off `master`.
2. Make the change with its test, for example: "validator: refuse a `br_table` whose default
   label has a different arity (spec 3.3.8.8), test validate_br_table_arity".
3. Build and run every ctest, with and without sanitizers.
4. Open a pull request. CI must be green; the job summary shows the test report.

Security problems go through [SECURITY.md](SECURITY.md), never a public issue.
