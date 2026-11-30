#!/usr/bin/env python3
"""Build a local, searchable Markdown knowledge base from a Honda Electronic Service Manual disc.

The manual is the owner's licensed copy. This tool only reorganises it for local reference while
implementing vehicle add-ons: the output must stay on the owner's machine and must never be
committed, packaged or published. Nothing is downloaded.

    python scripts/honda_esm_kb.py --disc E:/ --language en --output D:/HONDA/esm-en
    python D:/HONDA/esm-en/search.py "MAP sensor" --figures

Output: README.md, index.md (contents tree), pages/<key>.md (one Markdown file per page with its
tables, numbered steps, cross-links and figures), figures/<id>.png (diagram image with its text
layer drawn in) plus figures/<id>.txt (that text, for searching), catalog/*.md (DTCs, connector
terminals, fuses, grounds, specifications, component locations, variants), and search.py.
Composing figures needs PyMuPDF (`pip install pymupdf`); without it the raw images are copied.
"""
import argparse
import concurrent.futures
import html
import html.parser
import json
import re
import shutil
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

VOID = {"br", "img", "col", "hr", "meta", "link", "input"}
INLINE = {"a", "b", "br", "sup", "sub", "i", "u", "span", "img", "figure", "nobr", "font"}


# --- HTML to a small tree ----------------------------------------------------------------------
class Node:
    def __init__(self, tag, attrs=None, parent=None):
        self.tag, self.attrs, self.parent, self.children = tag, dict(attrs or {}), parent, []

    def text(self):
        return "".join(c if isinstance(c, str) else c.text() for c in self.children)

    def find_all(self, tag):
        for c in self.children:
            if isinstance(c, Node):
                if c.tag == tag:
                    yield c
                yield from c.find_all(tag)


class TreeBuilder(html.parser.HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.root = Node("root")
        self.cur = self.root
        self.skip = 0

    def handle_starttag(self, tag, attrs):
        if tag in ("script", "style", "head"):
            self.skip += 1
            if tag == "script":  # wiring-diagram pages embed their figure as a script source
                src = dict(attrs).get("src", "")
                m = re.search(r"js/([A-Z0-9]+)_\d+\.js", src)
                if m:
                    self.cur.children.append(Node("figure", {"id": m.group(1)}, self.cur))
            return
        if self.skip:
            return
        node = Node(tag, attrs, self.cur)
        self.cur.children.append(node)
        if tag not in VOID:
            self.cur = node

    def handle_endtag(self, tag):
        if tag in ("script", "style", "head"):
            self.skip = max(0, self.skip - 1)
            return
        if self.skip or tag in VOID:
            return
        node = self.cur
        while node is not self.root and node.tag != tag:
            node = node.parent
        if node is not self.root:
            self.cur = node.parent

    def handle_data(self, data):
        if not self.skip:
            self.cur.children.append(data)


# --- tree to Markdown ---------------------------------------------------------------------------
def clean(s):
    return re.sub(r"\s+", " ", s).strip()


class Renderer:
    def __init__(self, titles, figures):
        self.titles, self.figures = titles, figures

    def inline(self, node):
        if isinstance(node, str):
            return node
        if node.tag == "br":
            return " <br> "
        if node.tag == "img":
            return " " + self.image(node) + " "
        if node.tag == "figure":
            return " " + self.figure(node.attrs["id"]) + " "
        inner = "".join(self.inline(c) for c in node.children)
        if node.tag == "a":
            href = node.attrs.get("href", "")
            m = re.search(r"CtsProc\('\d','(\d{15})'", href)
            if m and clean(inner):
                return f"[{clean(inner)}]({m.group(1)}.md)"
        if node.tag == "b" and clean(inner):
            return f" **{clean(inner)}** "
        if node.tag == "sup" and clean(inner):
            return f"^{clean(inner)}"
        return inner

    def image(self, node):
        onclick = node.attrs.get("onclick", "")
        m = re.search(r"PrtProc\('\d','([A-Z0-9]+)'", onclick)
        if m:
            return self.figure(m.group(1))
        src = node.attrs.get("src", "")
        name = Path(src).name
        if re.match(r"TL\d\d[A-Z0-9]+\.PNG$", name, re.I):  # a manual figure shown inline
            return self.figure(Path(name).stem)
        if not name or name.upper().startswith(("IMAGE_DISPLAY", "SYM")) or name.upper() in ("000.PNG", "001.PNG", "002.PNG"):
            return ""
        self.figures.add(("raw", src.replace("../", "")))
        return f"![{name}](../figures/raw/{name})"

    def figure(self, fid):
        self.figures.add(("fig", fid))
        return f"![figure {fid}](../figures/{fid}.png) (text: [{fid}.txt](../figures/{fid}.txt))"

    def block(self, node, out, depth=0):
        if isinstance(node, str):
            if clean(node):
                out.append(clean(node))
            return
        tag = node.tag
        if tag == "div" and "top_title" in node.attrs.get("class", ""):
            out.append("\n# " + clean(node.text()) + "\n")
            return
        if tag == "table":
            self.table(node, out, depth)
            return
        if tag in ("ol", "ul"):
            for li in (c for c in node.children if isinstance(c, Node) and c.tag == "li"):
                number = li.attrs.get("value")
                body = []
                for c in li.children:
                    self.block(c, body, depth + 1)
                text = " ".join(b.strip() for b in body if b.strip())
                out.append(("  " * depth) + (f"{number}. " if number else "- ") + text)
            return
        if tag in ("img", "figure"):
            md = self.inline(node).strip()
            if md:
                out.append(md)
            return
        # Any other element: a purely inline element is one paragraph; otherwise consecutive inline
        # children form paragraphs and block children are rendered in turn.
        if self.only_inline(node):
            text = clean(self.inline(node) if tag in INLINE else "".join(self.inline(c) for c in node.children))
            if text:
                out.append(text)
            return
        run = []
        for c in node.children:
            if isinstance(c, str) or (c.tag in INLINE and self.only_inline(c)):
                run.append(c)
                continue
            self.flush(run, out)
            self.block(c, out, depth)
        self.flush(run, out)

    def flush(self, run, out):
        text = clean("".join(self.inline(c) for c in run))
        if text:
            out.append(text)
        run.clear()

    @staticmethod
    def only_inline(node):
        return all(isinstance(c, str) or (c.tag in INLINE and Renderer.only_inline(c)) for c in node.children)

    def table(self, node, out, depth):
        rows = [r for r in node.find_all("tr")
                if not any(t is not node for t in self.ancestors(r, "table"))]
        nested = any(True for _ in node.find_all("table"))
        has_header = any(True for _ in node.find_all("th"))
        if nested or not rows or (not has_header and len(rows) == 1 and len(self.cells(rows[0])) == 1):
            for c in node.children:
                self.block(c, out, depth)
            return
        grid = [[clean(self.cell_text(c)).replace("|", "\\|") for c in self.cells(r)] for r in rows]
        width = max(len(r) for r in grid)
        grid = [r + [""] * (width - len(r)) for r in grid]
        out.append("")
        out.append("| " + " | ".join(grid[0]) + " |")
        out.append("|" + " --- |" * width)
        for r in grid[1:]:
            out.append("| " + " | ".join(r) + " |")
        out.append("")

    @staticmethod
    def ancestors(node, tag):
        p = node.parent
        while p is not None:
            if p.tag == tag:
                yield p
                return
            p = p.parent

    @staticmethod
    def cells(row):
        return [c for c in row.children if isinstance(c, Node) and c.tag in ("td", "th")]

    def cell_text(self, cell):
        parts = []
        for c in cell.children:
            if isinstance(c, Node) and c.tag in ("div", "p", "li"):
                parts.append(clean("".join(self.inline(x) for x in c.children)))
            else:
                parts.append(self.inline(c))
        return " <br> ".join(p for p in (clean(x) for x in parts) if p)


# --- figures -----------------------------------------------------------------------------------
def figure_labels(js):
    size = re.search(r"width:(\d+)px;\s*height:(\d+)px", js)
    labels = []
    for m in re.finditer(r"left:(-?\d+)px;top:(-?\d+)px;[^\"]*?font-size:([\d.]+)pt;.*?<nobr>(.*?)</nobr>", js, re.S):
        text = re.sub(r"<br>", "\n", m.group(4))
        text = html.unescape(re.sub(r"<[^>]+>", "", text).replace('\\"', '"')).strip()
        if text:
            labels.append((int(m.group(1)), int(m.group(2)), text))
    return (int(size.group(1)), int(size.group(2))) if size else None, labels


def build_figure(job):
    disc, out, fid, scale = job
    png, js = disc / "img" / f"{fid}.PNG", disc / "js" / f"{fid}_1.js"
    target = out / "figures" / f"{fid}.png"
    if target.exists():
        return fid, "kept"
    if not png.exists():
        return fid, "missing"
    labels, size = [], None
    if js.exists():
        size, labels = figure_labels(js.read_text(encoding="utf-8", errors="replace"))
    text = "\n".join(t.replace("\n", " ") for _, _, t in sorted(labels, key=lambda l: (l[1] // 12, l[0])))
    (out / "figures" / f"{fid}.txt").write_text(text + "\n", encoding="utf-8")
    try:
        import pymupdf
    except ImportError:
        shutil.copyfile(png, target)
        return fid, "copied"
    doc = pymupdf.open()
    w, h = size or pymupdf.open(png)[0].rect[2:]
    page = doc.new_page(width=w, height=h)
    page.insert_image(pymupdf.Rect(0, 0, w, h), filename=str(png))
    for x, y, t in labels:
        for i, line in enumerate(t.split("\n")):
            page.insert_text((x, y + 4 + i * 4.2), line, fontsize=4.0, color=(0.8, 0, 0))
    page.get_pixmap(matrix=pymupdf.Matrix(scale, scale)).save(str(target))
    return fid, "composed"


# --- contents and names ------------------------------------------------------------------------
def load_names(info):
    names = {}
    for f, tag in (("dgc_name_list.xml", "dgc_name"), ("sys_name_list.xml", "sys_name"),
                   ("comp_name_list.xml", "comp_name"), ("sitq_name_list.xml", "sitq_name")):
        for e in ET.parse(info / f).getroot().iter(tag):
            names[(tag, e.get("code"))] = e.get("name")
    for s in ET.parse(info / "sct_sc_name_list.xml").getroot().iter("sct_name"):
        for c in s.iter("sc_name"):
            names[("sc", s.get("code") + c.get("code"))] = s.get("name") + " / " + c.get("name")
    return names


def walk(node, path, names, entries):
    for c in node:
        if c.tag not in ("contents", "sub_contents"):
            continue
        title = clean(c.get("title") or "")
        sie, meta = c.find("base_sie"), {}
        if sie is not None:
            g = lambda t: (sie.findtext(t) or "").strip()
            meta = {"variant": names.get(("dgc_name", g("dgc")), g("dgc")),
                    "section": names.get(("sc", g("sct") + g("sc")), g("sct") + g("sc")),
                    "system": names.get(("sys_name", g("sys")), g("sys")),
                    "component": names.get(("comp_name", g("comp")), g("comp")),
                    "type": names.get(("sitq_name", g("sitq")), g("sitq"))}
        entries.append({"key": c.get("key"), "title": title, "path": path + [title], **meta})
        walk(c, path + [title], names, entries)


def slug(text):
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")[:80] or "untitled"


# --- main ----------------------------------------------------------------------------------------
def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--disc", type=Path, required=True, help="Mounted ESM disc root (contains en/, de/, ...)")
    parser.add_argument("--language", default="en")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--scale", type=float, default=2.0, help="Figure render scale")
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--skip-figures", action="store_true")
    args = parser.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    disc, out = args.disc / args.language, args.output
    for d in ("pages", "figures/raw", "catalog"):
        (out / d).mkdir(parents=True, exist_ok=True)

    names = load_names(disc / "info")
    entries = []
    walk(ET.parse(disc / "info" / "contents_list.xml").getroot(), [], names, entries)
    by_key = {e["key"]: e for e in entries}
    project = ET.parse(disc / "info" / "project.xml").getroot()

    # pages
    figures = set()
    renderer = Renderer({k: e["title"] for k, e in by_key.items()}, figures)
    page_figures = {}
    files = sorted(p for p in (disc / "html").glob("*.html") if not p.name.startswith("ZOOM"))
    for n, path in enumerate(files, 1):
        key = path.stem
        builder = TreeBuilder()
        builder.feed(path.read_text(encoding="utf-8", errors="replace"))
        before = set(figures)
        lines = []
        renderer.block(builder.root, lines)
        meta = by_key.get(key, {})
        head = [f"<!-- Honda ESM page {key}; owner's local copy, not for distribution -->"]
        if meta:
            head.append(f"Contents: {' > '.join(meta['path'])}  ")
            head.append(" | ".join(f"{k}: {meta.get(k)}" for k in ("variant", "section", "system", "component", "type")
                                   if meta.get(k) and meta.get(k) not in ("NA", "Not applicable")) + "\n")
        # Paragraphs are separated by blank lines; table rows and list items stay together.
        blocks = []
        for line in (l for l in lines if l.strip()):
            previous = blocks[-1].lstrip("\n") if blocks else ""
            tight = blocks and (line.startswith("|") and previous.startswith("|")
                                or re.match(r"\s*(\d+\.|-) ", line) and re.match(r"\s*(\d+\.|-) ", previous))
            blocks.append(("\n" if tight else "\n\n") + line if blocks else line)
        body = re.sub(r"\n{3,}", "\n\n", "".join(blocks))
        (out / "pages" / f"{key}.md").write_text("\n".join(head) + "\n" + body + "\n", encoding="utf-8")
        page_figures[key] = sorted(f[1] for f in figures - before if f[0] == "fig")
        if n % 500 == 0:
            print(f"pages {n}/{len(files)}", flush=True)

    # figures and raw images
    if not args.skip_figures:
        jobs = [(disc, out, fid, args.scale) for kind, fid in sorted(figures) if kind == "fig"]
        done = 0
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            for _ in pool.map(build_figure, jobs):
                done += 1
                if done % 500 == 0:
                    print(f"figures {done}/{len(jobs)}", flush=True)
        for kind, src in sorted(figures):
            if kind == "raw" and (disc / src).exists() and not (out / "figures/raw" / Path(src).name).exists():
                shutil.copyfile(disc / src, out / "figures/raw" / Path(src).name)

    # index
    idx = ["# Honda ESM contents", "", f"Title: {project.get('title')}, development code {project.get('development_code')}, "
           f"edition {project.get('edition')}, converted {project.get('convert_date')}, language {args.language}.", ""]
    for e in entries:
        depth = len(e["path"]) - 1
        if (out / "pages" / f"{e['key']}.md").exists():
            idx.append(f"{'  ' * depth}- [{e['title']}](pages/{e['key']}.md) `{e['key']}` {e.get('variant', '')}")
    (out / "index.md").write_text("\n".join(idx) + "\n", encoding="utf-8")
    (out / "index.json").write_text(json.dumps({"entries": entries, "figures": page_figures}, indent=1,
                                               ensure_ascii=False), encoding="utf-8")
    write_catalogs(out, entries, disc)
    shutil.copyfile(Path(sys.argv[0]).resolve().with_name("honda_esm_search.py"), out / "search.py")
    write_readme(out, project, args, len(files), len(figures))
    print(f"done: {len(files)} pages, {len(figures)} figures/images -> {out}")


def table_rows(md):
    return [l for l in md.splitlines() if l.startswith("| ")]


def write_catalogs(out, entries, disc):
    page = lambda k: (out / "pages" / f"{k}.md").read_text(encoding="utf-8") if (out / "pages" / f"{k}.md").exists() else ""
    link = lambda e: f"[{e['title']}](../pages/{e['key']}.md)"

    # DTCs with the HDS readings each troubleshooting page starts from
    rows = ["# DTC troubleshooting index", "", "| DTC | Honda code | Title | Variant | First HDS/measurement checks | Page |",
            "| --- | --- | --- | --- | --- | --- |"]
    for e in entries:
        m = re.match(r"DTC Troubleshooting: (\w+)(?: \((\w+)\))?", e["title"])
        if not m:
            continue
        text = page(e["key"])
        title = re.search(r"\*\*DTC \w+:\*\*\s*\n?(.+)", text)
        checks = re.findall(r"(Is (?:there )?about[^?]*\?|Is [^?]*(?:V|kPa|°C|A|gm/s)[^?]*\?)", text)
        rows.append(f"| {m.group(1)} | {m.group(2) or ''} | {clean(title.group(1)) if title else ''} | "
                    f"{e.get('variant', '')} | {'; '.join(dict.fromkeys(clean(c) for c in checks[:3]))} | {link(e)} |")
    (out / "catalog/dtc.md").write_text("\n".join(rows) + "\n", encoding="utf-8")

    groups = {
        "connector-terminals.md": ("Connector inputs and outputs (terminal tables)", r"Inputs and Outputs"),
        "fuses.md": ("Fuse to components indexes", r"^Fuse to Components Index"),
        "grounds.md": ("Ground identification and ground cable locations", r"Ground"),
        "specifications.md": ("Specifications and service data", r"Specification|^Alternator$|^Starter$|Battery Test|Idle Speed Inspection|Fuel Pressure Test|Standard"),
        "component-locations.md": ("Component location indexes", r"Component Location Index|Locations$"),
        "circuit-diagrams.md": ("Circuit diagrams and the wiring book", r"Circuit Diagram|^Wiring Diagram"),
        "system-descriptions.md": ("System descriptions", r"System Description"),
        "procedures-learning.md": ("Learn, reset, replacement and update procedures", r"Learn|Reset|Update|Registration|Initiali"),
    }
    index = json.loads((out / "index.json").read_text(encoding="utf-8")) if (out / "index.json").exists() else {}

    def sheet_titles(key):
        # Wiring-book pages share one title; each sheet's own heading is the first line of its text layer.
        titles = []
        for fid in index.get("figures", {}).get(key, []):
            txt = out / "figures" / f"{fid}.txt"
            if txt.exists():
                first = txt.read_text(encoding="utf-8").split("\n", 1)[0].strip()
                if first:
                    titles.append(first)
        return "; ".join(titles)

    for name, (heading, pattern) in groups.items():
        lines = [f"# {heading}", ""]
        for e in entries:
            if re.search(pattern, e["title"], re.I):
                extra = f" - sheet: {sheet_titles(e['key'])}" if e["title"] == "Wiring Diagram" else ""
                lines.append(f"- {link(e)} `{e['key']}` {e.get('variant', '')} - {e.get('section', '')}{extra}")
        (out / "catalog" / name).write_text("\n".join(dict.fromkeys(lines)) + "\n", encoding="utf-8")

    # vehicle variants by VIN range
    models = ET.parse(disc / "info" / "model_list.xml").getroot()
    dgc = {e.get("code"): e.get("name") for e in ET.parse(disc / "info" / "dgc_name_list.xml").getroot().iter("dgc_name")}
    lines = ["# Variants by start VIN", "", "| Start VIN | Model | Year | Applicable variant codes |", "| --- | --- | --- | --- |"]
    for m in models.iter("model"):
        codes = ", ".join(dgc.get(d.get("code"), d.get("code")) for d in m.iter("dgc"))
        lines.append(f"| {m.get('start_vin')} | {m.get('model_code')} | {m.get('model_year')} | {codes} |")
    (out / "catalog/variants.md").write_text("\n".join(lines) + "\n", encoding="utf-8")


def write_readme(out, project, args, pages, figures):
    (out / "README.md").write_text(f"""# Honda ESM knowledge base ({args.language})

Built by `scripts/honda_esm_kb.py` in EcuDiagSim from the owner's Honda Electronic Service Manual
disc: {project.get('title')}, development code {project.get('development_code')}, edition
{project.get('edition')}, converted {project.get('convert_date')}.

**Owner's licensed copy for local reference only. Do not commit, package, publish or share any
file from this folder.** Cite facts in profiles as `ESM <page title>` with the page key.

- `index.md` / `index.json`: the contents tree; every entry links its page and lists its variant
  (engine, transmission, steering side), section, system, component and information type.
- `pages/<key>.md`: {pages} pages with tables, numbered steps, cross-links and figure references.
- `figures/<id>.png`: {figures} figures and images; diagrams have their text layer drawn in red.
  `figures/<id>.txt` holds that text for searching (component names, pins, wire colours, grounds).
- `catalog/`: DTC index with the first HDS readings, connector terminal tables, fuses, grounds,
  specifications, component locations, circuit diagrams, system descriptions, procedures, variants.
- `search.py`: `python search.py "ECT sensor 1" [--figures] [--variant K24Z] [--titles]`.

Variant codes: pick pages whose variant matches the vehicle (for the Accord CU2 Type S project:
K24Z, A/T, LHD, KE/KG/KR where split). Pages marked NA apply to all variants.
""", encoding="utf-8")


if __name__ == "__main__":
    main()
