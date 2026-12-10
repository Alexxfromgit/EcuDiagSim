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

VOID = {"br", "img", "col", "hr", "meta", "link", "input", "frame", "area"}
INLINE = {"a", "b", "br", "sup", "sub", "i", "u", "span", "img", "figure", "nobr", "font"}

CONTENTS_LINK = re.compile(r"CtsProc\(\s*'\d+'\s*,\s*'(\d{15})'\s*,\s*'([^']*)'")
JUMP_LINK = re.compile(r"\bJmp\(\s*'([^']+)'")
PICTURE_LINK = re.compile(r"PrtProc\(\s*'\d+'\s*,\s*'([A-Z0-9_]+)'", re.I)
FIGURE_SCRIPT = re.compile(r"js/([A-Z0-9]+)_\d+\.js", re.I)
ANCHOR = re.compile(r"[A-Za-z][A-Za-z0-9_.:-]*")
INTERVAL = re.compile(r'\b(km|ml)Option\[\d+\]\s*=\s*prOptionStruct\("([^"]+)",\s*"(\d{15})"\)')
DTC_CODE = r"(?:[A-Za-z]+-?)?\d[A-Za-z0-9]*(?:-[A-Za-z0-9]+)*"
DTC_IN_TITLE = re.compile(rf"(?<![\w-])({DTC_CODE})(?:\s+\(([^)]+)\))?(?![\w-])")
DTC_DESCRIPTION = re.compile(rf"(?:\*\*)?DTC ({DTC_CODE})(?: +\([^\n]*\))?:(?:\*\*)?[^\S\n]*"
                             r"(?:\n\s*)?([^\n]+)", re.I)
SYMBOL_LABELS = {"SYM031.PNG": "DANGER", "SYM032.PNG": "WARNING", "SYM033.PNG": "CAUTION",
                 "SYM034.PNG": "NOTICE", "SYM035.PNG": "Safety alert symbol"}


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
                m = FIGURE_SCRIPT.search(src)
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
    def __init__(self, titles, figures, anchors=None, page=None, page_figures=()):
        self.titles, self.figures = titles, figures
        self.anchors, self.page = anchors, page
        self.page_figures = set(page_figures)
        self.emitted_anchors = set()

    @staticmethod
    def link(label, href, as_html=False):
        if as_html:
            return f'<a href="{html.escape(href, quote=True)}">{label}</a>'
        return f"[{label}]({href})"

    def claim_anchor(self, value):
        if not value or not ANCHOR.fullmatch(value) or value in self.emitted_anchors:
            return False
        self.emitted_anchors.add(value)
        return True

    def anchor(self, node):
        values = [node.attrs.get("id"), node.attrs.get("name") if node.tag == "a" else None]
        return "".join(f'<a id="{value}"></a>' for value in values if self.claim_anchor(value))

    def id_attr(self, node):
        value = node.attrs.get("id")
        return f' id="{value}"' if self.claim_anchor(value) else ""

    def destination(self, node):
        href = node.attrs.get("href", "")
        match = CONTENTS_LINK.search(href + " " + node.attrs.get("onclick", ""))
        if match:
            key, fragment = match.groups()
            if self.anchors is not None and key not in self.anchors:
                return None, None
            suffix = f"#{fragment}" if self.anchors is not None and fragment in self.anchors[key] else ""
            return f"{key}.md{suffix}", self.titles.get(key, key)
        jump = JUMP_LINK.search(href + " " + node.attrs.get("onclick", ""))
        local = jump[1] if jump else href.removeprefix("#") if href.startswith("#") else ""
        if self.anchors and local in self.anchors.get(self.page, ()):
            return f"#{local}", None
        if self.anchors is not None:
            target = re.fullmatch(r"([A-Za-z0-9_]+)\.html(?:#([A-Za-z0-9_.:-]+))?", href, re.I)
            if target and target[1] in self.anchors:
                fragment = f"#{target[2]}" if target[2] in self.anchors[target[1]] else ""
                return f"{target[1]}.md{fragment}", self.titles.get(target[1], target[1])
        return None, None

    def inline(self, node, as_html=False):
        if isinstance(node, str):
            return html.escape(node, quote=False) if as_html else node
        if as_html and node.tag == "table":
            rendering = []
            self.spanning_table(node, self.rows(node), rendering)
            return rendering[0]
        if as_html and node.tag in ("ol", "ul"):
            return self.html_list(node)
        prefix = self.anchor(node)
        if node.tag == "br":
            return prefix + " <br> "
        if node.tag == "img":
            return prefix + " " + self.image(node, as_html) + " "
        if node.tag == "figure":
            return prefix + " " + self.figure(node.attrs["id"], as_html) + " "
        inner = "".join(self.inline(c, as_html) for c in node.children)
        if node.tag == "a":
            href, fallback = self.destination(node)
            if href:
                label = clean(inner) or (html.escape(fallback) if as_html and fallback else fallback)
                if label:
                    return prefix + self.link(label, href, as_html)
        if as_html and node.tag in {"b", "strong", "i", "em", "u", "sup", "sub", "p", "div", "li"}:
            number = node.attrs.get("value", "")
            attr = f' value="{number}"' if node.tag == "li" and number.isdecimal() else ""
            return f"{prefix}<{node.tag}{attr}>{inner}</{node.tag}>"
        if node.tag == "b" and clean(inner):
            return f"{prefix} **{clean(inner)}** "
        if node.tag == "sup" and clean(inner):
            return f"{prefix}^{clean(inner)}"
        return prefix + inner

    @staticmethod
    def image_link(label, path, as_html=False):
        if as_html:
            return f'<img alt="{html.escape(label, quote=True)}" src="{html.escape(path, quote=True)}">'
        return f"![{label.replace('[', ' ').replace(']', ' ')}]({path})"

    def image(self, node, as_html=False):
        match = PICTURE_LINK.search(node.attrs.get("onclick", ""))
        if match:
            key = match[1]
            if self.anchors is not None and key in self.anchors:
                return self.link("Open enlarged diagram", f"{key}.md", as_html)
            if "_" not in key and not key.upper().startswith("ZOOM"):
                if key in self.page_figures:
                    return self.link("Open full-size figure", f"../figures/{key}.png", as_html)
                return self.figure(key, as_html)
        src = node.attrs.get("src", "")
        name = Path(src).name
        if re.match(r"TL\d\d[A-Z0-9]+\.PNG$", name, re.I):
            figure = Path(name).stem.upper()
            if src.lower().startswith("../tn/") and figure in self.page_figures:
                return ""
            return self.figure(figure, as_html)
        if not name or name.upper().startswith("IMAGE_DISPLAY") or name.upper() in ("000.PNG", "001.PNG", "002.PNG"):
            return ""
        source = src.removeprefix("../")
        self.figures.add(("raw", source))
        return self.image_link(node.attrs.get("alt") or SYMBOL_LABELS.get(name.upper(), name),
                               f"../figures/raw/{raw_image_path(source)}", as_html)

    def figure(self, fid, as_html=False):
        self.figures.add(("fig", fid))
        path = f"../figures/{fid}.png"
        image = self.link(self.image_link(f"figure {fid}", path, as_html), path, as_html)
        text = self.link(f"{fid}.txt", f"../figures/{fid}.txt", as_html)
        return f"{image} (text: {text})"

    def html_list(self, node):
        items = []
        for child in node.children:
            if isinstance(child, Node) and child.tag == "li":
                number = child.attrs.get("value", "")
                attr = f' value="{number}"' if number.isdecimal() else ""
                items.append((attr, self.anchor(child) + "".join(self.inline(c, True) for c in child.children)))
            else:
                content = self.inline(child, True)
                if not clean(content):
                    continue
                if items:
                    attr, previous = items[-1]
                    items[-1] = (attr, previous + content)
                else:
                    items.append(("", content))
        start = node.attrs.get("start", "")
        attr = f' start="{start}"' if node.tag == "ol" and start.isdecimal() else ""
        body = "".join(f"<li{attrs}>{content}</li>" for attrs, content in items)
        return f"{self.anchor(node)}<{node.tag}{attr}>{clean(body)}</{node.tag}>"

    def block(self, node, out, depth=0):
        if isinstance(node, str):
            if clean(node):
                out.append(clean(node))
            return
        tag = node.tag
        if tag == "a" and self.destination(node)[0]:
            out.append(clean(self.inline(node)))
            return
        if tag == "frame":
            source = node.attrs.get("src", "").removesuffix(".html")
            if self.anchors is not None and source in self.anchors:
                out.append(self.link(f"Open {source}", f"{source}.md"))
            return
        if tag == "div" and "top_title" in node.attrs.get("class", ""):
            out.append(self.anchor(node) + "\n# " + clean(node.text()) + "\n")
            return
        if tag == "table":
            self.table(node, out, depth)
            return
        if tag in ("ol", "ul"):
            if any(next(node.find_all(t), None) for t in ("table", "ol", "ul")):
                out.append(self.html_list(node))
                return
            prefix = self.anchor(node)
            if prefix:
                out.append(prefix)
            start = node.attrs.get("start", "")
            number = int(start) if start.isdecimal() else 1
            for li in (c for c in node.children if isinstance(c, Node) and c.tag == "li"):
                explicit = li.attrs.get("value", "")
                if explicit.isdecimal():
                    number = int(explicit)
                body = [self.anchor(li)]
                for c in li.children:
                    self.block(c, body, depth + 1)
                text = " ".join(b.strip() for b in body if b.strip())
                out.append(("  " * depth) + (f"{number}. " if tag == "ol" or explicit else "- ") + text)
                number += 1
            return
        if tag not in INLINE:
            anchor = self.anchor(node)
            if anchor:
                out.append(anchor)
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

    def rows(self, node):
        return [r for r in node.find_all("tr") if not any(t is not node for t in self.ancestors(r, "table"))]

    def table(self, node, out, depth):
        rows = self.rows(node)
        nested = any(True for _ in node.find_all("table"))
        has_header = any(True for _ in node.find_all("th"))
        cells = [cell for row in rows for cell in self.cells(row)]
        if (any(ANCHOR.fullmatch(element.attrs.get("id") or "") for element in [node, *rows, *cells])
                or any(cell.attrs.get(span, "1") != "1" for cell in cells for span in ("rowspan", "colspan"))):
            self.spanning_table(node, rows, out)
            return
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

    def spanning_table(self, node, rows, out):
        def cell_html(cell):
            anchor = self.id_attr(cell)
            attrs = "".join(f' {span}="{cell.attrs[span]}"' for span in ("rowspan", "colspan")
                            if cell.attrs.get(span, "").isdecimal() and int(cell.attrs[span]) > 1)
            content = clean("".join(self.inline(child, as_html=True) for child in cell.children))
            return f"<{cell.tag}{anchor}{attrs}>{content}</{cell.tag}>"

        lines = [f"<table{self.id_attr(node)}>"]
        lines.extend(f"<tr{self.id_attr(row)}>" + "".join(cell_html(cell) for cell in self.cells(row)) + "</tr>"
                     for row in rows)
        lines.append("</table>")
        out.append("\n".join(lines))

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
                parts.append(self.anchor(c) + clean("".join(self.inline(x) for x in c.children)))
            else:
                parts.append(self.inline(c))
        return " <br> ".join(p for p in (clean(x) for x in parts) if p)


def raw_image_path(source):
    path = Path(source)
    return f"symbol/{path.name}" if path.parent.name.lower() == "symbol" else path.name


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
    disc, out, fid, scale, reuse = job
    png, js = disc / "img" / f"{fid}.PNG", disc / "js" / f"{fid}_1.js"
    target = out / "figures" / f"{fid}.png"
    sidecar = target.with_suffix(".txt")
    if not png.exists():
        raise FileNotFoundError(png)
    if reuse is not None:
        cached_image = reuse / "figures" / target.name
        cached_text = cached_image.with_suffix(".txt")
        if cached_image.is_file() and cached_text.is_file():
            shutil.copyfile(cached_image, target)
            shutil.copyfile(cached_text, sidecar)
            return fid, "reused"
    labels, size = [], None
    if js.exists():
        size, labels = figure_labels(js.read_text(encoding="utf-8", errors="replace"))
    text = "\n".join(t.replace("\n", " ") for _, _, t in sorted(labels, key=lambda l: (l[1] // 12, l[0])))
    sidecar.write_text(text + "\n", encoding="utf-8")
    try:
        import pymupdf
    except ImportError:
        shutil.copyfile(png, target)
        return fid, "copied"
    if size is None:
        with pymupdf.open(png) as image:
            size = image[0].rect[2:]
    w, h = size
    with pymupdf.open() as doc:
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


def classification(sie, names):
    code = {t: (sie.findtext(t) or "").strip() for t in ("dgc", "sct", "sc", "sys", "comp", "sitq", "supp")}
    section = code["sct"] + code["sc"]
    return {"variant": names.get(("dgc_name", code["dgc"]), code["dgc"]),
            "section": names.get(("sc", section), section),
            "system": names.get(("sys_name", code["sys"]), code["sys"]),
            "component": names.get(("comp_name", code["comp"]), code["comp"]),
            "type": names.get(("sitq_name", code["sitq"]), code["sitq"]),
            "codes": code}


def walk(node, path, names, entries, inherited=None, parent_key=None):
    for c in node:
        if c.tag not in ("contents", "sub_contents"):
            continue
        title = clean(c.get("title") or "")
        sie = c.find("base_sie")
        meta = classification(sie, names) if sie is not None else (inherited or {})
        alternates = [classification(sie, names) for sie in c.findall("multi_sie")]
        key = c.get("key")
        entry = {"key": key, "title": title, "path": path + [title], **meta}
        if parent_key is not None:
            entry["parent"] = parent_key
            entry["inherits_classification"] = sie is None
        if alternates:
            entry["alternate_classifications"] = alternates
        entries.append(entry)
        walk(c, entry["path"], names, entries, meta, key)


def slug(text):
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")[:80] or "untitled"


def source_anchors(source):
    anchors = set()
    body = re.split(r"<body\b", source, maxsplit=1, flags=re.I)[-1]
    for tag in re.finditer(r"<([A-Za-z][\w:-]*)\b([^>]+)>", body):
        for attr in re.finditer(r"""\s(id|name)\s*=\s*['"]([^'"]+)['"]""", tag[2], re.I):
            if (attr[1].lower() == "id" or tag[1].lower() == "a") and ANCHOR.fullmatch(attr[2]):
                anchors.add(attr[2])
    return anchors


def mileage_links(source, title, by_key):
    options = INTERVAL.findall(source)
    if not options:
        return []
    sections = [f"# {title}", "## Mileage / Year"]
    for unit, heading in (("km", "Kilometres"), ("ml", "Miles")):
        links = [f"- [{label}]({key}.md)" for kind, label, key in options if kind == unit and key in by_key]
        if links:
            sections.extend([f"### {heading}", *links])
    return sections


# --- main ----------------------------------------------------------------------------------------
def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--disc", type=Path, required=True, help="Mounted ESM disc root (contains en/, de/, ...)")
    parser.add_argument("--language", default="en")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--scale", type=float, default=2.0, help="Figure render scale")
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--skip-figures", action="store_true")
    parser.add_argument("--reuse-figures", type=Path,
                        help="Reuse PNGs and text from a verified build of the same disc and render scale")
    args = parser.parse_args()
    if args.skip_figures and args.reuse_figures:
        parser.error("--reuse-figures requires figure generation")
    if args.reuse_figures and args.output.resolve() == args.reuse_figures.resolve():
        parser.error("--reuse-figures must name a different output directory")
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
    titles = {k: e["title"] for k, e in by_key.items()}
    page_figures = {}
    files = sorted(p for p in (disc / "html").glob("*.html") if not p.name.startswith("ZOOM"))
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        sources = dict(zip((p.stem for p in files),
                           pool.map(lambda p: p.read_text(encoding="utf-8", errors="replace"), files)))
    missing = by_key.keys() - sources.keys()
    if missing:
        raise FileNotFoundError(f"No source for {', '.join(sorted(missing))}")
    anchors = {key: source_anchors(source) for key, source in sources.items()}
    for n, path in enumerate(files, 1):
        key = path.stem
        source = sources[key]
        page_assets = set()
        lines = mileage_links(source, titles.get(key, key), by_key)
        if not lines:
            builder = TreeBuilder()
            builder.feed(source)
            script_figures = {node.attrs["id"] for node in builder.root.find_all("figure")}
            renderer = Renderer(titles, page_assets, anchors, key, script_figures)
            renderer.block(builder.root, lines)
        print_view = f"{key.removesuffix('_3')}_4"
        if key.endswith("_3") and print_view in sources:
            lines.append(f"[Open the segmented print view]({print_view}.md)")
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
        figures.update(page_assets)
        page_figures[key] = sorted(fid for kind, fid in page_assets if kind == "fig")
        if n % 500 == 0:
            print(f"pages {n}/{len(files)}", flush=True)

    # figures and raw images
    if not args.skip_figures:
        jobs = [(disc, out, fid, args.scale, args.reuse_figures) for kind, fid in sorted(figures) if kind == "fig"]
        if jobs:
            workers = min(args.jobs, len(jobs))
            if sys.platform == "win32":
                workers = min(workers, 61)  # ProcessPoolExecutor's Windows limit.
            # PyMuPDF requires process isolation for concurrent rendering.
            with concurrent.futures.ProcessPoolExecutor(max_workers=workers) as pool:
                for done, _ in enumerate(pool.map(build_figure, jobs), 1):
                    if done % 500 == 0:
                        print(f"figures {done}/{len(jobs)}", flush=True)
        for kind, src in sorted(figures):
            if kind == "raw":
                target = out / "figures/raw" / raw_image_path(src)
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(disc / src, target)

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
    full_figures = sum(kind == "fig" for kind, _ in figures)
    raw_images = len({raw_image_path(src).casefold() for kind, src in figures if kind == "raw"})
    write_readme(out, project, args, len(entries), len(files) - len(entries), full_figures, raw_images)
    print(f"done: {len(entries)} indexed pages, {len(files) - len(entries)} auxiliary views, "
          f"{full_figures} figures and {raw_images} other images -> {out}")


def table_rows(md):
    return [l for l in md.splitlines() if l.startswith("| ")]


def write_catalogs(out, entries, disc):
    page = lambda k: (out / "pages" / f"{k}.md").read_text(encoding="utf-8") if (out / "pages" / f"{k}.md").exists() else ""
    link = lambda e: f"[{e['title']}](../pages/{e['key']}.md)"

    # DTCs with the HDS readings each troubleshooting page starts from
    rows = ["# DTC troubleshooting index", "", "| DTC | Honda code | Title | Variant | First HDS/measurement checks | Page |",
            "| --- | --- | --- | --- | --- | --- |"]
    for e in entries:
        if not e["title"].startswith("DTC Troubleshooting: "):
            continue
        text = page(e["key"])
        text = re.sub(r"<br\s*/?>|</(?:div|p|td|th|tr|li)>", "\n", text, flags=re.I)
        text = html.unescape(re.sub(r"</?[A-Za-z][^>]*>", "", text))
        titles = {code.upper(): clean(title) for code, title in DTC_DESCRIPTION.findall(text)}
        checks = re.findall(r"\bIs (?:there )?about[^?\n]*\?|\bIs [^?\n]*\d\s*(?:V|kPa|°C|A|gm/s)\b[^?\n]*\?",
                            text)
        readings = "; ".join(list(dict.fromkeys(clean(c) for c in checks))[:3])
        for code, honda_code in DTC_IN_TITLE.findall(e["title"].removeprefix("DTC Troubleshooting: ")):
            fields = [code, honda_code, titles.get(code.upper(), ""), e.get("variant", ""), readings, link(e)]
            rows.append("| " + " | ".join(field.replace("|", "\\|") for field in fields) + " |")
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
                labels = txt.read_text(encoding="utf-8").splitlines()
                first = next((label.strip() for label in labels if len(label.strip()) > 6
                              and re.search(r"[A-Za-z]{3}", label)), "")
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


def write_readme(out, project, args, pages, views, figures, other_images):
    asset_note = "Figure generation was skipped." if args.skip_figures else (
        f"{figures:,} diagram PNGs with matching text files, plus {other_images:,} other images.")
    (out / "README.md").write_text(f"""# Honda ESM knowledge base ({args.language})

Built by `scripts/honda_esm_kb.py` in EcuDiagSim from the owner's Honda Electronic Service Manual
disc: {project.get('title')}, development code {project.get('development_code')}, edition
{project.get('edition')}, converted {project.get('convert_date')}.

**Owner's licensed copy for local reference only. Do not commit, package, publish or share any
file from this folder.** Cite facts in profiles as `ESM <page title>` with the page key.

- `index.md` and `index.json` list {pages:,} indexed pages. Subpages inherit their parent classification
  where the disc supplies no classification of their own. The JSON includes alternate source classifications.
- `pages/` also contains {views:,} auxiliary views. A Markdown viewer with HTML table support preserves
  merged cells and section links. Mileage selectors are grouped links by unit.
- `figures/` contains the figure assets. {asset_note} Selecting a diagram opens the full-size PNG.
- `catalog/`: DTC index with the first HDS readings, connector terminal tables, fuses, grounds,
  specifications, component locations, circuit diagrams, system descriptions, procedures, variants.
- `search.py`: `python search.py "ECT sensor 1" [--figures] [--variant K24Z] [--titles]`.

Variant codes: pick pages whose variant matches the vehicle (for the Accord CU2 Type S project:
K24Z, A/T, LHD, KE/KG/KR where split). Pages marked NA apply to all variants.
""", encoding="utf-8")


if __name__ == "__main__":
    main()
