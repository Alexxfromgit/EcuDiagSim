#!/usr/bin/env python3
"""Search a Honda ESM knowledge base built by honda_esm_kb.py (copied into it as search.py).

    python search.py "MAP sensor"                 # page text, with context
    python search.py "G101" --figures             # also diagram text layers
    python search.py "Component Location" --titles --variant K24Z
"""
import argparse
from collections import defaultdict
import html
import json
import re
import sys
from pathlib import Path


def effective_variants(entries):
    """Resolve applicability from primary and alternate classifications in contents order."""
    variants, ancestors = {}, []
    for entry in entries:
        depth = max(len(entry["path"]) - 1, 0)
        del ancestors[depth:]
        parent = variants.get(entry.get("parent"), ancestors[-1] if ancestors else ("NA",))
        primary = entry.get("variant")
        # Older indexes copied the parent's primary variant and omitted the inheritance flag.
        inherits = entry.get("inherits_classification", primary == parent[0])
        applicable = parent if not primary or inherits else (primary,)
        alternates = (alt["variant"] for alt in entry.get("alternate_classifications", ()) if alt.get("variant"))
        applicable = tuple(dict.fromkeys((*applicable, *alternates)))
        ancestors.append(applicable)
        variants[entry["key"]] = applicable
    return variants


def figure_pages(page_figures):
    pages = defaultdict(list)
    for key, figures in page_figures.items():
        for figure in figures:
            pages[figure].append(key)
    return pages


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("pattern", help="Case-insensitive regular expression")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent)
    parser.add_argument("--titles", action="store_true", help="Search page titles only")
    parser.add_argument("--figures", action="store_true", help="Also search figure text layers")
    parser.add_argument("--variant", help="Only pages whose variant contains this text, or NA pages")
    parser.add_argument("--limit", type=int, default=40)
    args = parser.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")
    try:
        rx = re.compile(args.pattern, re.I)
    except re.error as error:
        parser.error(f"invalid search expression: {error}")
    index = json.loads((args.root / "index.json").read_text(encoding="utf-8"))
    entries = {e["key"]: e for e in index["entries"]}
    variants = effective_variants(index["entries"])
    requested_variant = args.variant.casefold() if args.variant else None
    shown = 0

    def contents_key(key):
        while key not in entries and "_" in key:
            key = key.rsplit("_", 1)[0]
        return key

    def allowed(key):
        return not requested_variant or any(
            variant == "NA" or requested_variant in variant.casefold()
            for variant in variants.get(contents_key(key), ()))

    pages = {} if args.titles else {path.stem: path for path in sorted((args.root / "pages").glob("*.md"))}
    keys = dict.fromkeys([*entries, *pages])
    for key in keys:
        if shown >= args.limit:
            break
        if not allowed(key):
            continue
        base = contents_key(key)
        applicability = " / ".join(variants.get(base, ())) or "unknown"
        if args.titles:
            title_path = " > ".join(entries[key]["path"])
            if rx.search(title_path):
                print(f"{key}  {title_path}  [{applicability}]")
                shown += 1
            continue
        path = pages.get(key)
        if path is None:
            continue
        lines = path.read_text(encoding="utf-8").splitlines()
        hits = [i for i, l in enumerate(lines) if rx.search(l)]
        if hits:
            shown += 1
            title = entries.get(base, {}).get("title", key)
            print(f"== {key}  {title}  [{applicability}]  pages/{key}.md")
            for i in hits[:4]:
                line = lines[i]
                if re.match(r"\s*<(?:tr|ul|ol)\b", line):
                    line = html.unescape(re.sub(r"<[^>]+>", " ", line))
                    line = " ".join(line.split())
                match = rx.search(line)
                start = max(0, match.start() - 70) if match else 0
                print("   " + line[start:start + 220])
    if args.figures:
        by_figure = figure_pages(index["figures"])
        for txt in sorted((args.root / "figures").glob("*.txt")):
            pages = [key for key in by_figure[txt.stem] if allowed(key)]
            if requested_variant and not pages:
                continue
            text = txt.read_text(encoding="utf-8")
            if rx.search(text):
                print(f"-- figure {txt.stem}.png  pages {', '.join(pages)}")
                for line in [l for l in text.splitlines() if rx.search(l)][:3]:
                    print("   " + line[:200])


if __name__ == "__main__":
    main()
