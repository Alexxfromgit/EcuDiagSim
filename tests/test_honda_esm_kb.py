"""Converter checks for scripts/honda_esm_kb.py on synthetic pages (no service manual needed)."""
import base64
import importlib.util
import json
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from pathlib import Path
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("honda_esm_kb", ROOT / "scripts/honda_esm_kb.py")
kb = importlib.util.module_from_spec(spec)
spec.loader.exec_module(kb)
search_spec = importlib.util.spec_from_file_location("honda_esm_search", ROOT / "scripts/honda_esm_search.py")
search = importlib.util.module_from_spec(search_spec)
search_spec.loader.exec_module(search)


def render(body, **options):
    builder = kb.TreeBuilder()
    builder.feed("<html><head><script>var x = '<b>';</script></head><body>" + body + "</body></html>")
    figures, lines = set(), []
    kb.Renderer({}, figures, **options).block(builder.root, lines)
    return lines, figures


def run_script(name, *args):
    return subprocess.run([sys.executable, "-B", str(ROOT / "scripts" / name), *map(str, args)],
                          check=True, capture_output=True, text=True).stdout


class HondaEsmKnowledgeBase(unittest.TestCase):
    def test_title_table_steps_links_and_figures(self):
        lines, figures = render(
            '<div class="top_title"><b>Connector A</b></div>'
            '<table><thead><tr><th><div><b>Pin</b></div></th><th>Signal</th></tr></thead>'
            '<tbody><tr><td><div>7</div></td><td><div>about 0 V</div><div>Vb when OFF</div></td></tr></tbody></table>'
            '<ol><li value="3"><div>Turn the ignition ON.</div></li></ol>'
            '<a href="javascript:CtsProc(\'0\',\'000000000001943\',\'i000\')">general information</a>'
            '<img onClick="javascript:PrtProc(\'0\',\'TL19FIGURE01\',\'1\');" src="../img/IMAGE_DISPLAY_RD.PNG">')
        text = "\n".join(lines)
        self.assertIn("# Connector A", text)
        self.assertIn("| **Pin** | Signal |", text)
        self.assertIn("| 7 | about 0 V <br> Vb when OFF |", text)
        self.assertIn("3. Turn the ignition ON.", text)
        self.assertIn("[general information](000000000001943.md)", text)
        self.assertIn(("fig", "TL19FIGURE01"), figures)
        self.assertNotIn("var x", text)

    def test_wiring_book_script_figures(self):
        lines, figures = render('<script src="../js/TL19E00000000000000EBA912_1.js"></script>')
        self.assertIn(("fig", "TL19E00000000000000EBA912"), figures)
        self.assertTrue(any("EBA912.png" in line for line in lines))

    def test_merged_cells_and_warning_symbol_are_preserved(self):
        lines, figures = render(
            '<table><tr><th rowspan="2">Interval</th><th>100</th><th>120</th></tr>'
            '<tr><td colspan="2">Distance</td></tr>'
            '<tr><td><img src="../img/symbol/SYM032.PNG"></td><td></td><td>Check</td></tr></table>')
        text = "\n".join(lines)
        self.assertIn('<th rowspan="2">Interval</th>', text)
        self.assertIn('<td colspan="2">Distance</td>', text)
        self.assertIn('<img alt="WARNING" src="../figures/raw/symbol/SYM032.PNG">', text)
        self.assertIn(("raw", "img/symbol/SYM032.PNG"), figures)

    def test_block_links_and_anchors_are_preserved(self):
        key = "000000000001943"
        lines, _ = render(
            f'<a href="javascript:CtsProc(\'0\',\'{key}\',\'i260\')"><div>Read this</div></a>'
            '<a name="i100"></a><a href="#i100">Jump back</a>',
            anchors={"current": {"i100"}, key: {"i260"}}, page="current")
        text = "\n".join(lines)
        self.assertIn(f"[Read this]({key}.md#i260)", text)
        self.assertIn('<a id="i100"></a>', text)
        self.assertIn("[Jump back](#i100)", text)

    def test_nested_procedure_preserves_step_links_and_a_table_between_items(self):
        key = "000000000001943"
        lines, _ = render(
            '<a name="i100"></a><ol><li value="3"><ul><li>Check these items.</li>'
            f'<table><tr><td><a href="javascript:CtsProc(\'0\',\'{key}\',\'000\')">Relay</a></td></tr></table>'
            '<li><a href="javascript:parent.Jmp(\'i100\')">Step 3</a></li></ul></li></ol>',
            anchors={"current": {"i100"}, key: set()}, page="current")
        text = "\n".join(lines)
        self.assertIn('<ol><li value="3"><ul>', text)
        self.assertIn(f'<a href="{key}.md">Relay</a>', text)
        self.assertIn('<a href="#i100">Step 3</a>', text)

    def test_simple_list_keeps_step_anchor(self):
        body = ("<ol><li id='i100' value='3'>Check the relay.</li></ol>"
                "<a href=\"javascript:parent.Jmp('i100')\">Go to step 3</a>")
        lines, _ = render(body, page="current", anchors={"current": kb.source_anchors(body)})
        text = "\n".join(lines)
        self.assertIn('3. <a id="i100"></a> Check the relay.', text)
        self.assertIn("[Go to step 3](#i100)", text)

    def test_simple_table_keeps_table_row_and_cell_anchors(self):
        body = ("<table id='terminals'><tr id='firstrow'><th>Pin</th><th>Signal</th></tr>"
                "<tr><td id='oilpin'>B7</td><td>Oil switch</td></tr></table>"
                "<a href='#terminals'>Table</a><a href='#firstrow'>Row</a><a href='#oilpin'>Pin</a>")
        lines, _ = render(body, page="current", anchors={"current": kb.source_anchors(body)})
        text = "\n".join(lines)
        self.assertIn('<table id="terminals">', text)
        self.assertIn('<tr id="firstrow"><th>Pin</th>', text)
        self.assertIn('<td id="oilpin">B7</td>', text)
        for label, destination in (("Table", "terminals"), ("Row", "firstrow"), ("Pin", "oilpin")):
            self.assertIn(f"[{label}](#{destination})", text)

    def test_mileage_links_preserve_both_units(self):
        source = (
            'kmOption[0]=prOptionStruct("20,000km/1year","000000000002549");'
            'mlOption[0]=prOptionStruct("13,000miles/1year","000000000002561");'
        )
        links = kb.mileage_links(source, "Maintenance", {"000000000002549", "000000000002561"})
        self.assertIn("### Kilometres", links)
        self.assertIn("- [20,000km/1year](000000000002549.md)", links)
        self.assertIn("### Miles", links)
        self.assertIn("- [13,000miles/1year](000000000002561.md)", links)

    def test_child_inherits_variant_and_parent_keeps_alternate_classification(self):
        tree = ET.fromstring('<contents_list><contents key="parent" title="Parent">'
                             '<base_sie><dgc>20</dgc></base_sie><multi_sie><dgc>2A</dgc></multi_sie>'
                             '<sub_contents key="child" title="Child"/></contents></contents_list>')
        entries = []
        names = {("dgc_name", "20"): "R20A", ("dgc_name", "2A"): "R20A-M/T"}
        kb.walk(tree, [], names, entries)
        self.assertEqual(entries[0]["alternate_classifications"][0]["variant"], "R20A-M/T")
        self.assertEqual(entries[1]["parent"], "parent")
        self.assertEqual(entries[1]["variant"], "R20A")
        del entries[1]["variant"]
        self.assertEqual(search.effective_variants(entries)["child"], ("R20A", "R20A-M/T"))

    def test_search_auxiliary_pages_and_figures_by_inherited_alternate_variant(self):
        entries = [
            {"key": "base", "title": "Procedure", "path": ["Procedure"], "variant": "R20A",
             "alternate_classifications": [{"variant": "K24Z"}]},
            {"key": "child", "title": "Shared checks", "path": ["Procedure", "Shared checks"], "variant": "R20A"},
            {"key": "only", "title": "R20A checks", "path": ["Procedure", "R20A checks"], "variant": "R20A",
             "parent": "base", "inherits_classification": False},
        ]
        with TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "pages").mkdir()
            (root / "figures").mkdir()
            for key in ("child_3", "only_4", "unindexed"):
                (root / "pages" / f"{key}.md").write_text("needle in the print view\n", encoding="utf-8")
            (root / "figures" / "drawing.txt").write_text("needle in a drawing\n", encoding="utf-8")
            (root / "index.json").write_text(json.dumps({
                "entries": entries, "figures": {"child_3": ["drawing"], "only_4": ["drawing"]},
            }), encoding="utf-8")

            output = run_script("honda_esm_search.py", "needle", "--root", root, "--figures", "--variant", "k24z")
            self.assertIn("== child_3  Shared checks  [R20A / K24Z]  pages/child_3.md", output)
            self.assertIn("-- figure drawing.png  pages child_3\n", output)
            self.assertNotIn("only_4", output)
            self.assertNotIn("unindexed", output)
            output = run_script("honda_esm_search.py", "needle", "--root", root)
            self.assertIn("pages/only_4.md", output)
            self.assertIn("pages/unindexed.md", output)
            titles = run_script("honda_esm_search.py", "checks", "--root", root, "--titles", "--variant", "K24Z")
            self.assertEqual(titles, "child  Procedure > Shared checks  [R20A / K24Z]\n")

    def test_figure_search_retains_each_page_that_uses_the_figure(self):
        pages = search.figure_pages({"first": ["drawing"], "second": ["drawing"]})
        self.assertEqual(pages["drawing"], ["first", "second"])

    def test_dtc_catalog_keeps_subcodes_and_titles_of_grouped_codes(self):
        with TemporaryDirectory() as temporary:
            root = Path(temporary)
            for directory in ("pages", "catalog", "info"):
                (root / directory).mkdir()
            (root / "info/model_list.xml").write_text("<model_list/>", encoding="utf-8")
            (root / "info/dgc_name_list.xml").write_text("<dgc_name_list/>", encoding="utf-8")
            (root / "pages/first.md").write_text("**DTC 11-01:**\n\nInitial diagnosis", encoding="utf-8")
            (root / "pages/group.md").write_text("**DTC P0756:**\n\nStuck OFF\n\n"
                                               "**DTC P0757:**\n\nStuck ON", encoding="utf-8")
            (root / "pages/srs.md").write_text("**DTC Ex-11 (x can be 0 thru 9):**\n\nOperation recorded",
                                             encoding="utf-8")
            kb.write_catalogs(root, [{"key": "first", "title": "DTC Troubleshooting: 11-01"},
                                     {"key": "group", "title": "DTC Troubleshooting: P0756 (71) and P0757 (71)"},
                                     {"key": "srs", "title": "DTC Troubleshooting: Ex-11"}], root)
            text = (root / "catalog/dtc.md").read_text(encoding="utf-8")
            self.assertIn("| 11-01 |  | Initial diagnosis |", text)
            self.assertIn("| P0756 | 71 | Stuck OFF |", text)
            self.assertIn("| P0757 | 71 | Stuck ON |", text)
            self.assertIn("| Ex-11 |  | Operation recorded |", text)

    def test_figure_labels_keep_position_and_text(self):
        js = ('write("<v:group style=\\"position:relative; width:950px; height:554px;\\">");'
              'write("<p style=\\"position:absolute;left:565px;top:471px;font-weight:normal;font-size:3.00pt;\\">");'
              'write("<nobr><b>G101<br></b></nobr>");')
        size, labels = kb.figure_labels(js)
        self.assertEqual(size, (950, 554))
        self.assertEqual(labels, [(565, 471, "G101")])

    def test_cli_builds_multiple_figures_and_sidecars(self):
        # Blank 24 x 16 PNG at 96 dpi, also usable without the optional rendering backend.
        png = base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAABgAAAAQCAIAAACDRijCAAAACXBIWXMAAA7EAAAOxAGVKw4b"
                               "AAAAGElEQVR4nGP4TyXAMGrQqEGjBo0aRBkAAFn2e72iNxYTAAAAAElFTkSuQmCC")
        with TemporaryDirectory() as temporary:
            root = Path(temporary)
            disc = root / "disc/en"
            for folder in ("info", "html", "img", "js"):
                (disc / folder).mkdir(parents=True)
            for name in ("dgc_name_list", "sys_name_list", "comp_name_list", "sitq_name_list", "sct_sc_name_list",
                         "model_list", "contents_list", "project"):
                (disc / f"info/{name}.xml").write_text(f"<{name}/>", encoding="utf-8")
            for figure in ("FIGURE01", "FIGURE02"):
                (disc / f"html/{figure}.html").write_text(f'<script src="../js/{figure}_1.js"></script>',
                                                          encoding="utf-8")
                (disc / f"img/{figure}.PNG").write_bytes(png)
                label = ('write("<p style=\\"position:absolute;left:1px;top:2px;'
                         f'font-weight:normal;font-size:3.00pt;\\">");write("<nobr><b>{figure}<br></b></nobr>");')
                (disc / f"js/{figure}_1.js").write_text(label, encoding="utf-8")
            output = root / "output"
            result = run_script("honda_esm_kb.py", "--disc", disc.parent, "--output", output, "--jobs", 2)
            self.assertIn("2 figures", result)
            rendered = importlib.util.find_spec("pymupdf") is not None
            for figure in ("FIGURE01", "FIGURE02"):
                self.assertEqual((output / f"figures/{figure}.txt").read_text(encoding="utf-8"), f"{figure}\n")
                image = (output / f"figures/{figure}.png").read_bytes()
                # PyMuPDF renders the 18 x 12 point page at twice its point dimensions.
                self.assertEqual(struct.unpack(">II", image[16:24]), (36, 24) if rendered else (24, 16))


if __name__ == "__main__":
    unittest.main()
