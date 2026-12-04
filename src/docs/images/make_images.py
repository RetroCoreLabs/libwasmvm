#!/usr/bin/env python3
"""Draws the architecture pictures of the README as SVG and renders each to PNG at 2x.

Regenerate (from src/docs/images):  python3 make_images.py
Needs Inkscape 1.x on the PATH and the Lato and DejaVu Sans Mono fonts installed.
Every fact in the pictures comes from the code and documents named next to it:
src/docs/design.md, src/docs/snx-format.md (Part B, the .snx add-on),
src/include/wasmvm/*.h, src/addons/snx/include/wasmvm/wasmvm_snx.h, and sintranx src/subsys/snx/snx.c (the door, the run loop).
"""
import os
import subprocess
from xml.sax.saxutils import escape

HERE = os.path.dirname(os.path.abspath(__file__))

SANS = "Lato, 'Segoe UI', 'Helvetica Neue', Arial, sans-serif"
MONO = "'DejaVu Sans Mono', Consolas, 'Courier New', monospace"

# Colour groups: (fill, stroke/heading, dark text)
INK = "#0f172a"
SUB = "#475569"
C = {
    "bytes": ("#f1f5f9", "#64748b", "#334155"),
    "dec": ("#dbeafe", "#2563eb", "#1e3a8a"),
    "val": ("#ede9fe", "#7c3aed", "#4c1d95"),
    "ins": ("#ccfbf1", "#0d9488", "#134e4a"),
    "run": ("#ffedd5", "#ea580c", "#7c2d12"),
    "host": ("#dcfce7", "#16a34a", "#14532d"),
    "snx": ("#fce7f3", "#db2777", "#831843"),
    "api": ("#1e293b", "#0f172a", "#ffffff"),
    "nd": ("#fef9c3", "#ca8a04", "#713f12"),
}


class Svg:
    def __init__(self, w, h):
        self.w, self.h, self.parts = w, h, []

    def add(self, s):
        self.parts.append(s)

    def rect(self, x, y, w, h, fill, stroke=None, r=12, sw=1.5, dash=None, op=1.0):
        st = f' stroke="{stroke}" stroke-width="{sw}"' if stroke else ""
        if dash:
            st += f' stroke-dasharray="{dash}"'
        self.add(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{r}" fill="{fill}"{st} fill-opacity="{op}"/>')

    def text(self, x, y, s, size=16, color=INK, weight=400, anchor="start", mono=False, italic=False):
        fam = MONO if mono else SANS
        it = ' font-style="italic"' if italic else ""
        self.add(f'<text x="{x}" y="{y}" font-family="{fam}" font-size="{size}" font-weight="{weight}" '
                 f'fill="{color}" text-anchor="{anchor}"{it}>{escape(s)}</text>')

    def lines(self, x, y, items, size=16, color=INK, gap=None, **kw):
        gap = gap or size * 1.38
        for i, s in enumerate(items):
            self.text(x, y + i * gap, s, size, color, **kw)

    def arrow(self, pts, color="#475569", sw=2.2, label=None, lx=None, ly=None, lsize=14,
              lanchor="middle", dash=None, head=True):
        d = "M " + " L ".join(f"{a} {b}" for a, b in pts)
        mk = f' marker-end="url(#ah{color[1:]})"' if head else ""
        da = f' stroke-dasharray="{dash}"' if dash else ""
        self.add(f'<path d="{d}" fill="none" stroke="{color}" stroke-width="{sw}" '
                 f'stroke-linejoin="round"{da}{mk}/>')
        self.markers.add(color)
        if label:
            self.pill(lx, ly, label, lsize, color, lanchor)

    def pill(self, x, y, s, size, color, anchor="middle"):
        w = len(s) * size * 0.54 + 16
        x0 = x - w / 2 if anchor == "middle" else (x if anchor == "start" else x - w)
        self.rect(x0, y - size * 0.95, w, size * 1.45, "#ffffff", color, r=size * 0.72, sw=1.2)
        self.text(x0 + w / 2, y + size * 0.05, s, size, color, 700, "middle")

    markers = set()

    def card(self, title, caption):
        self.rect(4, 4, self.w - 8, self.h - 8, "#ffffff", "#cbd5e1", r=26, sw=2)
        self.text(48, 62, title, 30, INK, 800)
        self.text(48, 94, caption, 17, SUB)

    def save(self, name):
        defs = "".join(
            f'<marker id="ah{c[1:]}" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="7" '
            f'markerHeight="7" orient="auto-start-reverse"><path d="M0 0 L10 5 L0 10 z" fill="{c}"/></marker>'
            for c in sorted(self.markers))
        svg = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{self.w}" height="{self.h}" '
               f'viewBox="0 0 {self.w} {self.h}"><defs>{defs}</defs>' + "\n".join(self.parts) + "</svg>\n")
        path = os.path.join(HERE, name + ".svg")
        with open(path, "w", encoding="utf-8") as f:
            f.write(svg)
        subprocess.run(["inkscape", path, "--export-type=png", "--export-dpi=192",
                        f"--export-filename={os.path.join(HERE, name + '.png')}"],
                       check=True, stderr=subprocess.DEVNULL)
        Svg.markers = set()


def stage(s, x, y, w, h, key, num, name, spec, files, body):
    fill, stroke, dark = C[key]
    s.rect(x, y, w, h, fill, stroke, r=16, sw=2)
    s.add(f'<circle cx="{x + 26}" cy="{y + 30}" r="15" fill="{stroke}"/>')
    s.text(x + 26, y + 36, str(num), 17, "#ffffff", 800, "middle")
    s.text(x + 50, y + 37, name, 21, dark, 800)
    s.text(x + w - 14, y + 36, spec, 13, stroke, 700, "end")
    s.lines(x + 16, y + 68, body, 15, INK, gap=21)
    s.lines(x + 16, y + h - 14 - 18 * (len(files) - 1), files, 13, dark, gap=18, mono=True)


# ---------------------------------------------------------------------------------------------
# Picture 1: the engine, its layers and its public interface
# ---------------------------------------------------------------------------------------------
def engine():
    s = Svg(1200, 1010)
    s.card("libwasmvm — how the engine is built",
           "A WebAssembly 2.0 engine in C, written from the specification. Bytes go in at the left; "
           "a host program drives it through one small C interface.")

    # Public interface bar
    y0 = 122
    s.rect(40, y0, 1120, 116, C["api"][0], None, r=16)
    s.text(60, y0 + 30, "PUBLIC C INTERFACE", 14, "#94a3b8", 800)
    s.text(1140, y0 + 30, "src/include/wasmvm/wasmvm_module.h · wasmvm_engine.h", 13, "#94a3b8", 400, "end", mono=True)
    groups = [
        ("Load", ["wasmvm_module_decode", "wasmvm_module_validate"]),
        ("Start", ["wasmvm_config_default", "wasmvm_instance_new"]),
        ("Run", ["wasmvm_call  ·  wasmvm_run(budget)", "wasmvm_host_resume  ·  wasmvm_host_trap"]),
        ("Read back", ["wasmvm_results  ·  wasmvm_trap_code", "wasmvm_instance_memory  ·  wasmvm_global_get"]),
    ]
    # x of each group: the wasmvm_ names need the room up to the right edge (1140)
    gx = [60, 265, 470, 800]
    for (g, fns), x in zip(groups, gx):
        s.text(x, y0 + 60, g, 16, "#fbbf24", 800)
        s.lines(x, y0 + 84, fns, 12.5, "#e2e8f0", gap=20, mono=True)

    # Pipeline
    py = 300
    s.text(40, py - 22, "PIPELINE", 14, SUB, 800)
    s.rect(40, py + 40, 112, 130, C["bytes"][0], C["bytes"][1], r=14, sw=2, dash="6 4")
    s.text(96, py + 92, ".wasm", 22, C["bytes"][2], 800, "middle")
    s.text(96, py + 116, "bytes", 16, C["bytes"][2], 400, "middle")
    s.text(96, py + 145, "00 61 73 6D", 12, SUB, 400, "middle", mono=True)

    w, h, gap = 232, 236, 22
    xs = [176 + i * (w + gap) for i in range(4)]
    stage(s, xs[0], py, w, h, "dec", 1, "Decode", "spec ch. 5",
          ["wasmvm_module.c  sections.c", "segments.c  types.c  leb.c"],
          ["Reads the binary format.", "Checks every count, length,", "LEB128 number and the",
           "section order. Never reads", "past the end of the buffer."])
    stage(s, xs[1], py, w, h, "val", 2, "Validate", "spec ch. 3",
          ["wasmvm_validate.c", "wasmvm_vbody.c"],
          ["Checks the module rules", "and gives every instruction", "its types (operand and", "control stacks). Leaves", "side tables: where each", "block's else and end are."])
    stage(s, xs[2], py, w, h, "ins", 3, "Instantiate", "spec 4.5.4",
          ["wasmvm_instance.c"],
          ["Binds every import from the", "host table (host functions,", "or exports of another",
           "instance). Makes memory,", "tables, globals, segments;",
           "applies the host's limits."])
    stage(s, xs[3], py, w, h, "run", 4, "Run", "spec 4.3, 4.4",
          ["wasmvm_exec.c  numeric.c", "wasmvm_simd.c"],
          ["Interprets the validated", "bytes — all 2.0 instructions,", "SIMD (v128) included.",
           "Can stop after any", "instruction and go on", "later. Details below.", ""])
    s.arrow([(152, py + 105), (xs[0] - 4, py + 105)], C["bytes"][1])
    for i in range(3):
        s.arrow([(xs[i] + w + 2, py + 105), (xs[i + 1] - 4, py + 105)], C[["dec", "val", "ins"][i]][1])
    # API arrows down into the pipeline
    for x, k in ((xs[0] + w / 2, "dec"), (xs[1] + w / 2, "val"), (xs[2] + w / 2, "ins"), (xs[3] + w / 2, "run")):
        s.arrow([(x, y0 + 118), (x, py - 4)], "#94a3b8", sw=1.6, dash="4 4")

    # Lower half: interpreter detail | instance store | host
    ly = 568
    s.rect(40, ly, 640, 300, C["run"][0], C["run"][1], r=16, sw=2)
    s.text(60, ly + 34, "Inside Run: a resumable interpreter", 20, C["run"][2], 800)
    s.lines(60, ly + 62, ["All state sits in one struct per instance, never on the C stack.",
                          "A wasm call pushes a frame and the loop goes on: no C recursion."], 15, INK, gap=21)
    # three stacks
    stacks = [("value stack", "128-bit slots", 7), ("frame stack", "function, pc, locals", 4), ("label stack", "open blocks", 5)]
    for i, (n, d, k) in enumerate(stacks):
        bx = 62 + i * 112
        for j in range(k):
            s.rect(bx, ly + 246 - j * 17, 96, 14, "#ffffff", C["run"][1], r=3, sw=1.2)
        s.text(bx + 48, ly + 282, n, 13.5, C["run"][2], 800, "middle")
    s.text(62 + 168, ly + 128, "sized once, from the host's limits", 13, SUB, 400, "middle", italic=True)
    # run results
    rx = 380
    s.rect(rx - 14, ly + 104, 250, 34, "#ffffff", C["run"][1], r=17, sw=2)
    s.text(rx + 111, ly + 127, "wasmvm_run(inst, budget)", 15, C["run"][2], 700, "middle", mono=True)
    res = [("DONE", "finished; results ready", C["host"][1]),
           ("BUDGET", "budget used up; run again", C["dec"][1]),
           ("PARKED", "a host call waits", C["snx"][1]),
           ("TRAP", "call ended; instance usable", "#dc2626")]
    for i, (k, d, col) in enumerate(res):
        yy = ly + 172 + i * 31
        s.arrow([(rx + 4, ly + 140), (rx + 4, yy - 5), (rx + 22, yy - 5)], col, sw=1.6)
        s.text(rx + 28, yy, k, 14, col, 800, mono=True)
        s.text(rx + 98, yy, d, 13.5, INK)

    # Instance store
    sx = 700
    s.rect(sx, ly, 220, 300, C["ins"][0], C["ins"][1], r=16, sw=2)
    s.text(sx + 18, ly + 34, "Instance store", 20, C["ins"][2], 800)
    items = [("Linear memory", ["one block per memory;", "every access checked"]),
             ("Tables, globals", ["own, or shared from", "another instance"]),
             ("Limits (host sets)", ["memory pages, stack,", "call depth, table size"])]
    for i, (hd, ds) in enumerate(items):
        yy = ly + 58 + i * 78
        s.rect(sx + 14, yy, 192, 68, "#ffffff", C["ins"][1], r=10, sw=1.2)
        s.text(sx + 26, yy + 22, hd, 15, C["ins"][2], 800)
        s.lines(sx + 26, yy + 42, ds, 13, INK, gap=17)
    s.arrow([(680, ly + 150), (sx - 3, ly + 150)], C["ins"][1], sw=1.8)

    # Host
    hx = 940
    s.rect(hx, ly, 220, 300, C["host"][0], C["host"][1], r=16, sw=2)
    s.text(hx + 18, ly + 34, "Host program", 20, C["host"][2], 800)
    s.text(hx + 18, ly + 56, "the program that uses the engine", 14, SUB, italic=True)
    s.lines(hx + 18, ly + 90, ["Provides the imports:", "host functions it wrote", "in C."], 15, INK, gap=21)
    s.lines(hx + 18, ly + 172, ["A host function answers:"], 15, INK)
    for i, (k, d) in enumerate((("DONE", "here are the results"), ("PARK", "answer comes later"), ("TRAP", "stop this call"))):
        s.text(hx + 26, ly + 200 + i * 26, k, 13.5, C["host"][2], 800, mono=True)
        s.text(hx + 80, ly + 200 + i * 26, d, 13.5, INK)

    # Facts strip
    fy = 892
    # No counts or dates here: they change with every run; the README badges carry the live results.
    s.rect(40, fy, 1120, 92, "#f8fafc", "#cbd5e1", r=14, sw=1.5)
    s.text(60, fy + 26, "HOW IT IS TESTED", 13.5, SUB, 700)
    s.text(60, fy + 56, "Official WebAssembly spec suite · unit tests · sanitizers · valgrind", 19, INK, 800)
    s.text(60, fy + 79, "Live results: see the badges at the top of the README. "
           "Every unit test also runs with budget 1 per run and must give the same result.", 13.5, SUB)
    s.save("engine-architecture")


# ---------------------------------------------------------------------------------------------
# Picture 2: how a .snx program fits on the engine
# ---------------------------------------------------------------------------------------------
def snx():
    s = Svg(1200, 1090)
    s.card("How a .snx program fits",
           "A .snx file = a standard WebAssembly module + two small named sections + one import. "
           "The engine stays generic.")

    # Row 1: the build flow
    y = 128
    s.text(40, y + 6, "1  BUILD (nd-lang)", 14, SUB, 800)
    steps = [("PLANC source", ".PLNC", "bytes", 150),
             ("nd-lang", "PLANC → C", "nd", 170),
             ("wasi-sdk clang", "C → wasm32", "dec", 180),
             ("program.snx", "module + snx parts", "snx", 200)]
    x = 40
    for i, (a, b, k, w) in enumerate(steps):
        f, st, dk = C[k]
        s.rect(x, y + 22, w, 66, f, st, r=14, sw=2)
        s.text(x + w / 2, y + 50, a, 17, dk, 800, "middle")
        s.text(x + w / 2, y + 73, b, 14, INK, 400, "middle")
        if i < len(steps) - 1:
            s.arrow([(x + w + 2, y + 55), (x + w + 30, y + 55)], "#64748b")
        x += w + 34
    s.arrow([(x - 32, y + 55), (x + 26, y + 55)], "#64748b")
    s.rect(x + 30, y + 22, 1160 - x - 30, 66, C["host"][0], C["host"][1], r=14, sw=2)
    s.text(x + 30 + (1160 - x - 30) / 2, y + 50, "sintranx runs it", 17, C["host"][2], 800, "middle")
    s.text(x + 30 + (1160 - x - 30) / 2, y + 73, "steps 2 and 3 below", 14, INK, 400, "middle")

    # Row 2 left: anatomy of the file
    ay = 252
    s.text(40, ay, "2  WHAT IS IN THE FILE", 14, SUB, 800)
    secs = [("header", "\\0asm, version 1", "std", None),
            ("custom  snx.version", "format version = 1  (required)", "snx", None),
            ("custom  snx.name", "program, language, compiler", "snx", None),
            ("type", "function signatures", "std", None),
            ("import", "snx.mon_call (i32 base, i32 record) → i32", "snx", "the only import"),
            ("function · memory · global", "", "std", None),
            ("export", "_start  () → ()   and   memory", "snx", "where it starts"),
            ("code · data", "the compiled program", "std", None),
            ("custom  .debug_*", "DWARF, optional", "std", None)]
    sy = ay + 18
    for i, (a, b, k, note) in enumerate(secs):
        yy = sy + i * 44
        if k == "snx":
            f, st, dk = C["snx"]
        else:
            f, st, dk = C["dec"][0], C["dec"][1], C["dec"][2]
        s.rect(40, yy, 520, 38, f, st, r=8, sw=1.6)
        s.text(56, yy + 25, a, 14.5, dk, 800, mono=True)
        s.text(270, yy + 25, b, 13.5, INK)
    # legend
    ly = sy + 9 * 44 + 10
    s.rect(40, ly, 18, 18, C["dec"][0], C["dec"][1], r=4)
    s.text(66, ly + 14, "standard WebAssembly — any tool reads it", 13.5, INK)
    s.rect(330, ly, 18, 18, C["snx"][0], C["snx"][1], r=4)
    s.text(356, ly + 14, ".snx rules (add-on libwasmvm_snx)", 13.5, INK)

    # Row 2 right: the call record
    rx = 600
    s.text(rx, ay, "THE CALL RECORD — what mon_call's record points at", 14, SUB, 800)
    s.text(rx, ay + 22, "in the program's memory; 32-bit words, big-endian (ND-500 order)", 13.5, SUB)
    rows = [("+0", "header size", "16 today; larger = newer fields follow", "snx", "in"),
            ("+4", "call number", "the SINTRAN monitor call", "snx", "in"),
            ("+8", "W1", "in: W1 before; out: result or error", "snx", "in/out"),
            ("+12", "flags", "bit 0 = K (error); written back", "snx", "out"),
            ("+16", "operand count n", "at most 16", "nd", "in"),
            ("+20", "address of operand 1", "", "nd", "in"),
            ("…", "…", "", "nd", ""),
            ("", "address of operand n", "", "nd", "in")]
    ry = ay + 40
    for i, (off, name, d, k, io) in enumerate(rows):
        yy = ry + i * 40
        f, st, dk = C[k]
        s.text(rx + 34, yy + 25, off, 13.5, SUB, 700, "end", mono=True)
        s.rect(rx + 44, yy, 250, 36, f, st, r=6, sw=1.5)
        s.text(rx + 56, yy + 23, name, 14.5, dk, 800)
        if d:
            s.text(rx + 306, yy + 23, d, 13.5, INK)
    # braces/labels
    s.add(f'<path d="M {rx + 44 + 300 + 0} {ry} " />')
    s.text(rx + 194, ry + 4 * 40 + 58, "", 1)
    # bracket labels on left
    for (y1, y2, lab, col) in ((ry, ry + 4 * 40 - 4, "header", C["snx"][1]),
                               (ry + 4 * 40, ry + 8 * 40 - 4, "ND-500 CALL block, unchanged", C["nd"][1])):
        pass
    s.text(rx + 44, ry + 8 * 40 + 22, "header = .snx part · then the ND-500 CALL block, unchanged", 13.5, SUB, 400, "start", italic=True)
    # Answers
    qy = ry + 8 * 40 + 44
    s.rect(rx, qy, 560, 100, "#f8fafc", "#cbd5e1", r=12, sw=1.5)
    s.text(rx + 16, qy + 26, "mon_call returns", 15, INK, 800)
    ans = [("0", "done, K clear, out values written", C["host"][2]),
           ("> 0", "done with K set: the SINTRAN error code (also in W1)", C["run"][2]),
           ("< 0", "door could not do it: -1 unknown call, -2 outside memory, -3 not built", "#b91c1c")]
    for i, (a, b, col) in enumerate(ans):
        s.text(rx + 30, qy + 52 + i * 21, a, 13.5, col, 800, mono=True)
        s.text(rx + 76, qy + 52 + i * 21, b, 13.5, INK)
    s.text(rx, qy + 120, "base = where the program's address 0 lies in memory", 13.5, SUB, italic=True)

    # Row 3: how sintranx loads and runs it
    by = 810
    s.text(40, by, "3  HOW SINTRANX LOADS AND RUNS IT  (sintranx src/subsys/snx/snx.c)", 14, SUB, 800)
    lsteps = [("Decode", "wasmvm_module_decode", "dec"),
              ("Validate", "wasmvm_module_validate", "val"),
              ("Check .snx parts", "wasmvm_snx_info", "snx"),
              ("Check entry", "wasmvm_snx_check_entry", "snx"),
              ("Instantiate", "wasmvm_instance_new", "ins")]
    bw, bg = 200, 24
    for i, (a, b, k) in enumerate(lsteps):
        bx = 40 + i * (bw + bg)
        f, st, dk = C[k]
        s.rect(bx, by + 18, bw, 64, f, st, r=12, sw=2)
        s.text(bx + bw / 2, by + 45, a, 16, dk, 800, "middle")
        s.text(bx + bw / 2, by + 68, b, 12, INK, 400, "middle", mono=True)
        if i < 4:
            s.arrow([(bx + bw + 2, by + 50), (bx + bw + bg - 3, by + 50)], "#64748b")
    notes = [("", ""), ("", ""), ("snx.version must be there", "and not newer than 1"),
             ("only import: snx.mon_call;", "exports _start and memory"), ("the door is bound to", "sintranx's host function")]
    for i, (a, b) in enumerate(notes):
        if a:
            bx = 40 + i * (bw + bg)
            s.text(bx + bw / 2, by + 104, a, 13, SUB, 400, "middle")
            s.text(bx + bw / 2, by + 122, b, 13, SUB, 400, "middle")
    s.text(40 + 2 * (bw + bg) - bg / 2, by + 104, "", 1)
    s.text(40 + bw + bg / 2, by + 112, "", 1)
    # run box
    ry2 = by + 142
    s.rect(40, ry2, 1120, 128 - 30, C["host"][0], C["host"][1], r=14, sw=2)
    s.text(60, ry2 + 30, "Run on the program's own thread", 17, C["host"][2], 800)
    s.lines(60, ry2 + 56, ["wasmvm_run in slices of 65,536 instructions; between slices it checks for a break key.",
                           "At snx.mon_call the engine PARKS; the kernel thread carries out the call with ndmonlib's ND-500 path, then the program resumes."],
            14.5, INK, gap=21)
    s.text(1140, ry2 + 30, "one call in detail: next picture", 13.5, SUB, 400, "end", italic=True)
    s.save("snx-on-the-engine")


# ---------------------------------------------------------------------------------------------
# Picture 3: one monitor call through the door, step by step
# ---------------------------------------------------------------------------------------------
def sequence():
    s = Svg(1200, 1130)
    s.card("One monitor call through the door",
           "What happens, in order, when a .snx program calls SINTRAN (sintranx src/subsys/snx/snx.c, "
           "libwasmvm wasmvm_engine.h).")
    lanes = [(".snx program", "WebAssembly code", "snx"),
             ("libwasmvm", "the engine", "run"),
             ("program thread", "sintranx", "host"),
             ("kernel thread", "sintranx", "host"),
             ("ndmonlib", "monitor calls", "nd")]
    lx = [150, 385, 620, 855, 1075]
    top = 120
    bottom = 1095
    for (a, b, k), x in zip(lanes, lx):
        f, st, dk = C[k]
        s.add(f'<line x1="{x}" y1="{top + 70}" x2="{x}" y2="{bottom}" stroke="{st}" stroke-width="2" stroke-dasharray="6 6" opacity="0.6"/>')
        s.rect(x - 95, top, 190, 62, f, st, r=14, sw=2)
        s.text(x, top + 28, a, 17, dk, 800, "middle")
        s.text(x, top + 50, b, 13.5, INK, 400, "middle")

    steps = []
    y = 232

    def note(lane, yy, txts, key, w=200):
        f, st, dk = C[key]
        x = lx[lane]
        h = 16 + 19 * len(txts)
        s.rect(x - w / 2, yy - 14, w, h, "#ffffff", st, r=10, sw=1.6)
        s.lines(x, yy + 6, txts, 13.5, INK, gap=19, anchor="middle")
        return h

    def num(x, yy, n, col):
        s.add(f'<circle cx="{x}" cy="{yy}" r="13" fill="{col}"/>')
        s.text(x, yy + 5, str(n), 14, "#ffffff", 800, "middle")

    def msg(a, b, yy, label, col, n, sub=None, dash=None):
        x1, x2 = lx[a], lx[b]
        d = 1 if x2 > x1 else -1
        s.arrow([(x1 + 8 * d, yy), (x2 - 8 * d, yy)], col, sw=2.4, dash=dash)
        mx = (x1 + x2) / 2
        s.text(mx, yy - 10, label, 14, INK, 700, "middle")
        if sub:
            s.text(mx, yy + 22, sub, 13, SUB, 400, "middle", mono=True)
        num(min(x1, x2) - 30 if False else x1 - 28 * d * -1 * 0 + (-30 if d > 0 else 30), yy, n, col)

    h = note(0, y, ["fills the call record:", "number, W1, CALL block"], "snx", 210)
    num(lx[0] - 120, y + 6, 1, C["snx"][1])
    y += 70
    msg(0, 1, y, "calls the import snx.mon_call", C["snx"][1], 2, "(base, record)")
    y += 62
    msg(1, 2, y, "host function: note base and record", C["run"][1], 3, "answers WASMVM_HOST_PARK")
    y += 62
    msg(1, 2, y, "wasmvm_run returns PARKED", C["run"][1], 4, dash="7 5")
    y += 62
    msg(2, 3, y, "hand the call over", C["host"][1], 5, "sx_kernel_call")
    y += 52
    h = note(3, y, ["reads the record; checks", "every address is inside", "the program's memory"], "host", 220)
    y += h + 26
    msg(3, 4, y, "mon_dispatch", C["host"][1], 6, "ND-500 path")
    y += 52
    h = note(4, y, ["reads operands through", "the CALL block, writes", "out values in memory"], "nd", 200)
    y += h + 26
    msg(4, 3, y, "done, or K + error code", C["nd"][1], 7, dash="7 5")
    y += 52
    h = note(3, y, ["writes W1 and flags (K)", "back into the record"], "host", 220)
    y += h + 26
    msg(3, 2, y, "result back", C["host"][1], 8, dash="7 5")
    y += 62
    msg(2, 1, y, "wasmvm_host_resume(result)", C["host"][1], 9, "then wasmvm_run again")
    y += 62
    msg(1, 0, y, "mon_call returns 0, or the error code", C["run"][1], 10, dash="7 5")

    # side notes
    s.rect(40, 190 + 0, 0, 0, "#fff")
    s.text(lx[2], 236, "", 1)
    s.rect(500, top + 640 - 640 + 92, 0, 0, "#fff")
    # a note about waits
    nx, ny = 480, 236
    s.rect(nx - 10, ny - 22, 270, 76, "#f8fafc", "#cbd5e1", r=10, sw=1.2)
    s.lines(nx + 4, ny, ["While parked the engine never", "touches the program's memory,", "so the kernel thread may."], 13, SUB, gap=18, italic=True)
    s.save("snx-door-sequence")


if __name__ == "__main__":
    engine()
    snx()
    sequence()
