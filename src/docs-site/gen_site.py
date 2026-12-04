#!/usr/bin/env python3
"""gen_site.py - writes the libwasmvm documentation site source, ready for MkDocs.

SPDX-License-Identifier: MIT
Copyright (C) 2026 RetroCore Labs

Usage (from the repository root or anywhere):
  python3 src/docs-site/gen_site.py --report TEST-REPORT.md --out OUT_DIR
  mkdocs build --strict -f OUT_DIR/mkdocs.yml -d SITE_DIR

OUT_DIR is wiped and written fresh (keep it outside the checkout, or under a
gitignored build folder). It receives:
  mkdocs.yml        src/docs-site/mkdocs.yml with docs_dir and the generated nav
  docs/index.md     src/docs-site/home.md
  docs/guides/*.md  every tracked src/docs/*.md (the hand-written guides)
  docs/api/*.md     the C API reference, one page per public header in
                    src/include/wasmvm/ and src/addons/*/include/wasmvm/,
                    made from the comment above each
                    declaration (plain /* */ blocks, the house style), with
                    the source in a fold-out, a link to the header line and to
                    the definition in src/lib/ on GitHub, and links both ways
                    between functions and the types they use
  docs/test-report.md  the report written by src/tools/test_report.py for
                    this commit (CI passes it in; nothing is typed by hand)
  docs/assets/      the repository icon

A declaration with no comment gets an empty description, never invented text.
Files are taken from `git ls-files`, so an untracked note never reaches the
site.
"""

import argparse
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(HERE)
REPO_URL = "https://github.com/RetroCoreLabs/libwasmvm"
BRANCH = "master"

IDENT = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")


def _strip_comment_text(block):
    """The text of a /* */ block without the comment marks and the leading stars."""
    body = block.strip()
    body = body[2:] if body.startswith("/*") else body
    body = body[:-2] if body.endswith("*/") else body
    lines = []
    for line in body.split("\n"):
        s = line.strip()
        if s.startswith("*"):
            s = line.split("*", 1)[1]
            s = s[1:] if s.startswith(" ") else s
        else:
            s = line.strip()
        lines.append(s.rstrip())
    while lines and not lines[0].strip():
        lines.pop(0)
    while lines and not lines[-1].strip():
        lines.pop()
    return "\n".join(lines)


def _code_only(text):
    """The text with comments removed (for finding names and braces)."""
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def _decl_names(code):
    """Names declared by one chunk of code that ends at a depth-0 ';'."""
    names = []
    depth = 0
    start = 0
    parts = []
    for i, ch in enumerate(code):
        if ch in "{(":
            depth += 1
        elif ch in "})":
            depth -= 1
        elif ch == ";" and depth == 0:
            parts.append(code[start:i])
            start = i + 1
    for part in parts:
        p = part.strip()
        if not p:
            continue
        if p.startswith("typedef"):
            m = re.search(r"\(\s*\*\s*([A-Za-z_]\w*)\s*\)", p)
            if m:
                names.append((m.group(1), "type"))
                continue
            ids = IDENT.findall(p)
            names.append((ids[-1], "type"))
        elif "(" in p:
            m = re.search(r"([A-Za-z_]\w*)\s*\(", p)
            names.append((m.group(1), "function"))
        else:
            m = re.match(r"(?:struct|enum|union)\s+([A-Za-z_]\w*)", p)
            ids = IDENT.findall(p)
            names.append((m.group(1) if m else ids[-1], "type" if m else "variable"))
    return names


def parse_header(text):
    """Return (intro comment text, [item, ...]) for one header file.

    An item is {names, kind, comment, source, line}: one declaration group
    (or one #define) with the comment block right above it.
    """
    lines = text.split("\n")
    intro = ""
    items = []
    pending = ""
    i = 0
    n = len(lines)
    first = True
    while i < n:
        line = lines[i]
        s = line.strip()
        if s.startswith("/*") and not line.startswith(" "):
            j = i
            while "*/" not in lines[j]:
                j += 1
            block = "\n".join(lines[i:j + 1])
            if first:
                intro = _strip_comment_text(block)
                first = False
            else:
                pending = block
            i = j + 1
            continue
        first = False
        if not s or s.startswith("#include") or s.startswith("#ifndef") or \
                s.startswith("#endif") or re.match(r"#define\s+\w+_H\s*$", s):
            if not s:
                i += 1
                continue
            i += 1
            continue
        if s.startswith("#define"):
            name = s.split()[1].split("(")[0]
            src_lines = [line]
            while src_lines[-1].rstrip().endswith("\\"):
                i += 1
                src_lines.append(lines[i])
            items.append({"names": [name], "kinds": ["macro"], "kind": "macro",
                          "comment": _strip_comment_text(pending) if pending else "",
                          "source": ((pending + "\n") if pending else "") + "\n".join(src_lines),
                          "line": i + 1 - (len(src_lines) - 1),
                          "lines": [i + 1 - (len(src_lines) - 1)]})
            pending = ""
            i += 1
            continue
        # A declaration group: until a line that leaves the depth at 0 and ends with ';'.
        start = i
        chunk = []
        while i < n:
            chunk.append(lines[i])
            code = _code_only("\n".join(chunk))
            if code.count("{") == code.count("}") and code.count("(") == code.count(")") \
                    and code.rstrip().endswith(";"):
                break
            i += 1
        code = _code_only("\n".join(chunk))
        found = _decl_names(code)
        decl = "\n".join(chunk)
        items.append({"names": [f[0] for f in found], "kinds": [f[1] for f in found],
                      "kind": found[0][1] if found else "variable",
                      "comment": _strip_comment_text(pending) if pending else "",
                      "source": ((pending + "\n") if pending else "") + decl,
                      "line": start + 1, "lines": [start + 1] * len(found)})
        pending = ""
        i += 1
        # Further prototypes right below, with no blank line and no comment of
        # their own, share the comment above (wasmvm_leb.h writes them so).
        while i < n and lines[i].strip() and not lines[i].strip().startswith(("/*", "#")):
            chunk = []
            while i < n:
                chunk.append(lines[i])
                code = _code_only("\n".join(chunk))
                if code.count("(") == code.count(")") and code.count("{") == code.count("}") \
                        and code.rstrip().endswith(";"):
                    break
                i += 1
            found = _decl_names(_code_only("\n".join(chunk)))
            items[-1]["lines"] += [i + 2 - len(chunk)] * len(found)
            items[-1]["names"] += [f[0] for f in found]
            items[-1]["kinds"] += [f[1] for f in found]
            items[-1]["source"] += "\n" + "\n".join(chunk)
            i += 1
    return intro, items


def words_used(source, names):
    """The names from `names` that appear as whole words in the code of `source`."""
    code = set(IDENT.findall(_code_only(source)))
    return sorted(n for n in names if n in code)


def find_definition(text, name):
    """Line number (1-based) of the definition of function `name` in C source, or None."""
    pat = re.compile(r"^[A-Za-z_][\w \*]*\b" + re.escape(name) + r"\s*\(")
    for k, line in enumerate(text.split("\n")):
        if pat.match(line) and not line.rstrip().endswith(";"):
            return k + 1
    return None


def _md_escape(s):
    # backticks stay: the house comments quote names in `...`, shown as code
    return re.sub(r"([\\*_\[\]<>|])", r"\\\1", s)


def _comment_md(comment):
    """A comment as Markdown: plain paragraphs; a paragraph with indented lines
    (a table or a list laid out with spaces) is kept as preformatted text."""
    out = []
    for para in re.split(r"\n\s*\n", comment):
        if not para.strip():
            continue
        ls = para.split("\n")
        if any(l.startswith(" ") for l in ls[1:]) or any(l.startswith(" ") for l in ls):
            out.append("```text\n" + para + "\n```")
        else:
            out.append(_md_escape(" ".join(l.strip() for l in ls)))
    return "\n\n".join(out)


def git_files(pattern_dir):
    res = subprocess.run(["git", "ls-files", pattern_dir], cwd=SRC, capture_output=True,
                         text=True, check=True)
    return [l for l in res.stdout.split("\n") if l]


def api_pages(out_docs):
    """Write docs/api/*.md and return the nav entries."""
    # the engine's headers first, then each add-on's (src/addons/<name>/include/wasmvm/)
    headers = [h for h in git_files("include/wasmvm") if h.endswith(".h")]
    headers += [h for h in git_files("addons") if h.endswith(".h") and "/include/wasmvm/" in h]
    libs = [l for l in git_files("lib") + git_files("addons") if l.endswith(".c")]
    lib_text = {}
    for l in libs:
        with open(os.path.join(SRC, l), encoding="utf-8") as fh:
            lib_text[l] = fh.read()
    parsed = {}
    where = {}  # name -> (page, kind)
    for h in headers:
        with open(os.path.join(SRC, h), encoding="utf-8") as fh:
            intro, items = parse_header(fh.read())
        page = os.path.basename(h)[:-2]
        parsed[h] = (page, intro, items)
        for it in items:
            for nm, kd in zip(it["names"], it["kinds"]):
                where[nm] = (page, kd)
    types = {n for n, (_, k) in where.items() if k == "type"}
    all_names = set(where)
    uses = {}
    used_by = {n: [] for n in all_names}
    for h, (page, intro, items) in parsed.items():
        for it in items:
            u = [w for w in words_used(it["source"], all_names) if w not in it["names"]]
            for nm in it["names"]:
                uses[nm] = u
                for w in u:
                    used_by[w].append(nm)

    def link(name, from_page):
        page, _ = where[name]
        target = "" if page == from_page else page + ".md"
        return "[`%s`](%s#%s)" % (name, target, name.lower())

    os.makedirs(os.path.join(out_docs, "api"))
    nav = []
    index_rows = []
    for h in headers:
        page, intro, items = parsed[h]
        out = ["# %s" % os.path.basename(h), ""]
        out.append("`src/%s` ([source on GitHub](%s/blob/%s/src/%s))" % (h, REPO_URL, BRANCH, h))
        out.append("")
        # the licence lines of the file comment are not documentation
        out.append(_comment_md("\n".join(
            l for l in intro.split("\n")
            if not l.startswith(("SPDX-License-Identifier:", "Copyright (C)")))))
        out.append("")
        for it in items:
            for nm, kd, ln in zip(it["names"], it["kinds"], it["lines"]):
                out.append("## %s {#%s}" % (_md_escape(nm), nm.lower()))
                out.append("")
                out.append("*%s* - declared at [`src/%s:%d`](%s/blob/%s/src/%s#L%d)" % (
                    kd, h, ln, REPO_URL, BRANCH, h, ln))
                if kd == "function":
                    for l in libs:
                        dl = find_definition(lib_text[l], nm)
                        if dl:
                            out.append(", defined at [`src/%s:%d`](%s/blob/%s/src/%s#L%d)" % (
                                l, dl, REPO_URL, BRANCH, l, dl))
                            break
                out.append("")
                if nm == it["names"][0] and it["comment"]:
                    out.append(_comment_md(it["comment"]))
                    out.append("")
                elif nm != it["names"][0]:
                    out.append("Shares the description of %s." % link(it["names"][0], page))
                    out.append("")
                if uses.get(nm):
                    out.append("**Uses:** " + ", ".join(link(w, page) for w in uses[nm]))
                    out.append("")
                ub = sorted(set(used_by.get(nm, [])))
                if ub:
                    out.append("**Used by:** " + ", ".join(link(w, page) for w in ub))
                    out.append("")
                if nm == it["names"][0]:
                    out.append('??? example "Source"')
                    out.append("")
                    out.append("    ```c")
                    for sl in it["source"].split("\n"):
                        out.append(("    " + sl).rstrip())
                    out.append("    ```")
                    out.append("")
                first_line = it["comment"].split("\n")[0] if it["comment"] else ""
                if nm != it["names"][0]:
                    first_line = ""
                index_rows.append((nm.lower(), "| %s | %s | [`%s`](%s.md) | %s |" % (
                    link(nm, "-"), kd, os.path.basename(h), page, _md_escape(first_line))))
        with open(os.path.join(out_docs, "api", page + ".md"), "w", encoding="utf-8") as fh:
            fh.write("\n".join(out) + "\n")
        nav.append({os.path.basename(h): "api/%s.md" % page})
    idx = ["# C API reference", "",
           "Every declaration in the public headers of the engine, `src/include/wasmvm/*.h`, "
           "and of the add-ons, `src/addons/*/include/wasmvm/*.h`, made from the "
           "comment above it in the header. Each entry links to its header line and, for a "
           "function, to its definition in `src/lib/` or `src/addons/`.", "",
           "| Name | Kind | Header | First line of its comment |", "|---|---|---|---|"]
    idx += [row for _, row in sorted(index_rows)]
    with open(os.path.join(out_docs, "api", "index.md"), "w", encoding="utf-8") as fh:
        fh.write("\n".join(idx) + "\n")
    return [{"All declarations": "api/index.md"}] + nav


def guide_pages(out_docs):
    """Copy the tracked hand-written guides; return their nav entries."""
    os.makedirs(os.path.join(out_docs, "guides"))
    nav = []
    titles = {"wasm-format.md": "The WebAssembly binary module", "design.md": "Engine design",
              "PLAN.md": "Plan (outstanding work)", "BUGS.md": "Known defects",
              "snx-format.md": "The .snx file format", "debugging.md": "Debugging .snx programs"}
    order = ["wasm-format.md", "design.md", "PLAN.md", "BUGS.md"]
    # the guides of the add-ons, listed under "Add-ons", not among the engine's guides
    addon_order = ["snx-format.md", "debugging.md"]
    found = [os.path.basename(f) for f in git_files("docs") if f.endswith(".md")
             and os.path.dirname(f) == "docs"]
    addons = []
    for name in sorted(found, key=lambda x: (order.index(x) if x in order else 99, x)):
        shutil.copy(os.path.join(SRC, "docs", name), os.path.join(out_docs, "guides", name))
        entry = {titles.get(name, name[:-3]): "guides/" + name}
        if name in addon_order:
            addons.append((addon_order.index(name), entry))
        else:
            nav.append(entry)
    if addons:
        nav.append({"Add-ons: .snx": [e for _, e in sorted(addons, key=lambda p: p[0])]})
    # the guides show pictures as images/<name>.png, as in src/docs
    os.makedirs(os.path.join(out_docs, "guides", "images"))
    for f in git_files("docs/images"):
        if f.endswith(".png"):
            shutil.copy(os.path.join(SRC, f), os.path.join(out_docs, "guides", "images"))
    return nav


def _yaml_nav(entries, indent):
    out = []
    for e in entries:
        for k, v in e.items():
            if isinstance(v, list):
                out.append('%s- "%s":' % (indent, k.replace('"', '\\"')))
                out += _yaml_nav(v, indent + "    ")
            else:
                out.append('%s- "%s": %s' % (indent, k.replace('"', '\\"'), v))
    return out


def main(argv):
    ap = argparse.ArgumentParser(description="Write the libwasmvm docs site source.")
    ap.add_argument("--report", required=True, help="test report Markdown from test_report.py")
    ap.add_argument("--out", required=True)
    a = ap.parse_args(argv)
    out = os.path.abspath(a.out)
    if os.path.exists(out):
        shutil.rmtree(out)
    docs = os.path.join(out, "docs")
    os.makedirs(os.path.join(docs, "assets"))
    shutil.copy(os.path.join(HERE, "home.md"), os.path.join(docs, "index.md"))
    shutil.copy(os.path.join(SRC, "assets", "libwasmvm.svg"), os.path.join(docs, "assets"))
    shutil.copy(os.path.join(HERE, "extra.css"), os.path.join(docs, "assets"))
    shutil.copy(a.report, os.path.join(docs, "test-report.md"))
    # the architecture pictures (src/docs/images, drawn by make_images.py), for the home page
    os.makedirs(os.path.join(docs, "images"))
    for f in git_files("docs/images"):
        if f.endswith(".png"):
            shutil.copy(os.path.join(SRC, f), os.path.join(docs, "images"))
    guides = guide_pages(docs)
    api = api_pages(docs)
    nav = [{"Home": "index.md"}, {"Test report": "test-report.md"},
           {"Guides": guides}, {"C API reference": api}]
    with open(os.path.join(HERE, "mkdocs.yml"), encoding="utf-8") as fh:
        base = fh.read()
    with open(os.path.join(out, "mkdocs.yml"), "w", encoding="utf-8") as fh:
        fh.write(base.rstrip() + "\n\n# written by gen_site.py\ndocs_dir: docs\nnav:\n")
        fh.write("\n".join(_yaml_nav(nav, "  ")) + "\n")
    print("site source written: %d guides, %d header pages" % (len(guides), len(api) - 1))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
