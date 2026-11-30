#!/usr/bin/env python3
"""Search a Honda ESM knowledge base built by honda_esm_kb.py (copied into it as search.py).

    python search.py "MAP sensor"                 # page text, with context
    python search.py "G101" --figures             # also diagram text layers
    python search.py "Component Location" --titles --variant K24Z
"""
import argparse
import json
import re
import sys
from pathlib import Path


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
    rx = re.compile(args.pattern, re.I)
    index = json.loads((args.root / "index.json").read_text(encoding="utf-8"))
    entries = {e["key"]: e for e in index["entries"]}
    shown = 0

    def allowed(key):
        v = entries.get(key, {}).get("variant", "NA") or "NA"
        return not args.variant or args.variant.lower() in v.lower() or v == "NA"

    for key, e in entries.items():
        if shown >= args.limit:
            break
        if not allowed(key):
            continue
        if args.titles:
            if rx.search(" > ".join(e["path"])):
                print(f"{key}  {' > '.join(e['path'])}  [{e.get('variant', '')}]")
                shown += 1
            continue
        path = args.root / "pages" / f"{key}.md"
        if not path.exists():
            continue
        lines = path.read_text(encoding="utf-8").splitlines()
        hits = [i for i, l in enumerate(lines) if rx.search(l)]
        if hits:
            shown += 1
            print(f"== {key}  {e['title']}  [{e.get('variant', '')}]  pages/{key}.md")
            for i in hits[:4]:
                print("   " + lines[i][:220])
    if args.figures:
        for txt in sorted((args.root / "figures").glob("*.txt")):
            text = txt.read_text(encoding="utf-8")
            if rx.search(text):
                pages = [k for k, figs in index["figures"].items() if txt.stem in figs and allowed(k)]
                if args.variant and not pages:
                    continue
                print(f"-- figure {txt.stem}.png  pages {', '.join(pages[:4])}")
                for line in [l for l in text.splitlines() if rx.search(l)][:3]:
                    print("   " + line[:200])


if __name__ == "__main__":
    main()
