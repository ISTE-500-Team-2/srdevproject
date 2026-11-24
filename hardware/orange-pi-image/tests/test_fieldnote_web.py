"""Check the firmware's generated wire payload and cache identity."""
import gzip
import importlib.util
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1] / "firmware/esp32_nfc_web"
SPEC = importlib.util.spec_from_file_location("embed_web", ROOT / "tools/embed_web.py")
EMBED = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(EMBED)


class FieldnoteWebTests(unittest.TestCase):
    def test_generated_payload_round_trips_and_is_current(self):
        source = (ROOT / "web/index.html").read_text()
        header = EMBED.render_header(source)
        self.assertEqual(header, (ROOT / "web_ui.h").read_text())
        data = bytes(int(value, 16) for value in re.findall(r"0x([0-9a-f]{2})", header.split("kWebUiGzip[]", 1)[1]))
        self.assertEqual(gzip.decompress(data), source.encode())
        self.assertLess(len(data), 6000)

    def test_etag_tracks_content_and_output_is_reproducible(self):
        a = EMBED.render_header("test α")
        b = EMBED.render_header("test β")
        self.assertEqual(a, EMBED.render_header("test α"))
        etag = lambda header: next(line for line in header.splitlines() if "kWebUiEtag" in line)
        self.assertNotEqual(etag(a), etag(b))

    def test_raw_string_delimiter_is_rejected(self):
        with self.assertRaises(ValueError):
            EMBED.render_header('unsafe )FIELDNOTE_HTML"')


if __name__ == "__main__":
    unittest.main()
