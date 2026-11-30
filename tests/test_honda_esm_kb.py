"""Converter checks for scripts/honda_esm_kb.py on synthetic pages (no service manual needed)."""
import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("honda_esm_kb", ROOT / "scripts/honda_esm_kb.py")
kb = importlib.util.module_from_spec(spec)
spec.loader.exec_module(kb)


def render(body):
    builder = kb.TreeBuilder()
    builder.feed("<html><head><script>var x = '<b>';</script></head><body>" + body + "</body></html>")
    figures, lines = set(), []
    kb.Renderer({}, figures).block(builder.root, lines)
    return lines, figures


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

    def test_figure_labels_keep_position_and_text(self):
        js = ('write("<v:group style=\\"position:relative; width:950px; height:554px;\\">");'
              'write("<p style=\\"position:absolute;left:565px;top:471px;font-weight:normal;font-size:3.00pt;\\">");'
              'write("<nobr><b>G101<br></b></nobr>");')
        size, labels = kb.figure_labels(js)
        self.assertEqual(size, (950, 554))
        self.assertEqual(labels, [(565, 471, "G101")])


if __name__ == "__main__":
    unittest.main()
