# Honda ESM knowledge base

`scripts/honda_esm_kb.py` converts an owner's Honda Electronic Service Manual disc (the HTML viewer
format used by the 2009 European Accord ESM) into a local Markdown knowledge base for implementing
and checking vehicle add-ons. The manual is licensed to its owner: **the generated folder must stay
outside this repository and must never be committed, packaged or published.** Profiles cite facts as
`ESM <page title>` with values and notes, not copied text.

```powershell
pip install pymupdf
python scripts/honda_esm_kb.py --disc E:/ --language en --output D:/HONDA/esm-en
python D:/HONDA/esm-en/search.py "MAP sensor" --variant K24Z --figures
```

Output:

- `index.md` / `index.json`: the contents tree with each page's variant (engine, transmission,
  steering side), section, system, component and information type.
- `pages/<key>.md`: one page per manual page, with tables, numbered steps, cross-links and figures.
- `figures/<id>.png` and `.txt`: each diagram with its text layer drawn in, and that text for
  searching (component names, pins, wire colours, grounds). Without PyMuPDF the raw image is copied.
- `catalog/`: DTC index with the first HDS readings of each troubleshooting page, connector
  terminal tables, fuses, grounds, specifications, component locations, circuit diagrams (with each
  wiring-book sheet's heading), system descriptions, procedures and variants by VIN.
- `search.py`: text search across all generated pages, title search across the contents tree,
  and optional figure text search. The variant filter includes alternate classifications and
  applicability inherited by subpages and auxiliary views.

`tests/test_honda_esm_kb.py` checks the converter on synthetic pages; no manual content is needed.
