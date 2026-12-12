#!/usr/bin/env python3
# SPDX-License-Identifier: EUPL-1.2
# Author: Ambroise Leclerc
"""Tests for catalogue.py: deterministic, provenance-bearing, nothing absolute, nothing sent."""

from __future__ import annotations

import hashlib
import json
import stat
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import catalogue  # noqa: E402

FAKE_VERIFY = """#!/usr/bin/env python3
import sys
from pathlib import Path
frames = next(a.split("=", 1)[1] for a in sys.argv[1:] if a.startswith("--frame-image-dir="))
screen = Path(next(a.split("=", 1)[1] for a in sys.argv[1:] if a.startswith("--screen="))).name
theme = next((a for a in sys.argv[1:] if a.startswith("--theme=")), "")
direction = next((a for a in sys.argv[1:] if a.startswith("--direction=")), "")
Path(frames).mkdir(parents=True, exist_ok=True)
for locale in ("en-US", "fr-FR"):
    (Path(frames) / "page-1").mkdir(exist_ok=True)
    (Path(frames) / "page-1" / f"{screen}.{locale}.frame.png").write_bytes(b"page 1 " + locale.encode())
    (Path(frames) / f"{screen}.{locale}.frame.png").write_bytes(("png " + locale + theme + direction).encode())
"""


def tree() -> tuple[Path, Path]:
    root = Path(tempfile.mkdtemp())
    (root / "docs/medui").mkdir(parents=True)
    matrix = {
        "axes": {"themes": ["dark", "light"], "locales": ["en-US", "fr-FR"], "directions": ["ltr", "rtl"]},
        "components": [{"name": "Button", "shownOn": ["gallery-a"],
                        "states": [{"state": "default", "status": "cells", "cells": "V" * 8},
                                   {"state": "interaction:Focused", "status": "not-applicable", "reason": "none <here>"}]}],
    }
    (root / "docs/medui/gallery-matrix.json").write_text(json.dumps(matrix), encoding="utf-8")
    bundle = root / "generated/screen/gallery-a"
    bundle.mkdir(parents=True)
    (bundle / "package.json").write_text("{}", encoding="utf-8")
    (bundle / "verification.json").write_text(json.dumps({"renderScopes": ["en-US", "fr-FR"]}), encoding="utf-8")
    verify = root / "fake-verify"
    verify.write_text(FAKE_VERIFY, encoding="utf-8")
    verify.chmod(verify.stat().st_mode | stat.S_IEXEC)
    return root, verify


def digests(directory: Path) -> dict[str, str]:
    return {p.relative_to(directory).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in sorted(directory.rglob("*")) if p.is_file()}


class CatalogueTests(unittest.TestCase):
    def run_into(self, root: Path, verify: Path, name: str, *extra: str) -> Path:
        out = Path(tempfile.mkdtemp()) / name
        code = catalogue.main([f"--root={root}", f"--verify={verify}", f"--output={out}", "--commit=abc123", *extra])
        self.assertEqual(code, 0)
        return out

    def test_two_renders_of_the_same_inputs_are_byte_identical(self):
        root, verify = tree()
        self.assertEqual(digests(self.run_into(root, verify, "one")), digests(self.run_into(root, verify, "two")))

    def test_provenance_names_the_commit_and_the_digest_of_every_bundle_file(self):
        root, verify = tree()
        provenance = json.loads((self.run_into(root, verify, "out") / "provenance.json").read_text(encoding="utf-8"))
        self.assertEqual(provenance["commit"], "abc123")
        self.assertEqual(provenance["matrixSha256"], hashlib.sha256((root / "docs/medui/gallery-matrix.json").read_bytes()).hexdigest())
        self.assertEqual(set(provenance["screens"]["gallery-a"]), {"package.json", "verification.json"})
        self.assertIn("not an input to verification", provenance["note"])

    def test_every_theme_and_direction_has_its_frames_and_a_page(self):
        root, verify = tree()
        out = self.run_into(root, verify, "out")
        for appearance in ("governed.ltr", "governed.rtl", "dark.ltr", "light.ltr"):
            self.assertTrue((out / "pages/gallery-a" / f"{appearance}.html").is_file(), appearance)
            self.assertTrue((out / "frames/gallery-a" / appearance / "gallery-a.fr-FR.frame.png").is_file(), appearance)
            page = (out / "pages/gallery-a" / f"{appearance}.html").read_text(encoding="utf-8")
            self.assertIn("page-1/gallery-a.fr-FR.frame.png", page, "a page of a multi-page screen is shown")

    def test_nothing_absolute_or_timestamped_is_written_and_reasons_are_escaped(self):
        root, verify = tree()
        out = self.run_into(root, verify, "out")
        for path in out.rglob("*.html"):
            text = path.read_text(encoding="utf-8")
            self.assertNotIn(str(root), text)
            self.assertNotIn("<here>", text)
        self.assertNotIn(str(root), (out / "provenance.json").read_text(encoding="utf-8"))

    def test_a_failed_render_fails_the_run_and_is_not_shown(self):
        root, verify = tree()
        verify.write_text("#!/usr/bin/env python3\nimport sys\nprint('no device')\nsys.exit(3)\n", encoding="utf-8")
        out = Path(tempfile.mkdtemp()) / "out"
        self.assertEqual(catalogue.main([f"--root={root}", f"--verify={verify}", f"--output={out}", "--commit=x"]), 1)
        self.assertFalse((out / "pages/gallery-a/dark.ltr.html").exists())

    def test_a_failed_regeneration_leaves_no_page_from_an_earlier_run(self):
        root, verify = tree()
        out = self.run_into(root, verify, "out")
        page = out / "pages/gallery-a/dark.ltr.html"
        self.assertTrue(page.exists())
        verify.write_text("#!/usr/bin/env python3\nimport sys\nprint('no device')\nsys.exit(3)\n", encoding="utf-8")
        self.assertEqual(catalogue.main([f"--root={root}", f"--verify={verify}", f"--output={out}", "--commit=x"]), 1)
        self.assertEqual(sorted((out / "pages/gallery-a").glob("*.html")), [], "a page whose frames were deleted must not remain")
        self.assertEqual(sorted((out / "frames/gallery-a").rglob("*.png")), [])

    def test_a_stored_png_is_recompressed_and_stays_a_valid_png(self):
        import struct, zlib
        rows = b"".join(b"\x00" + b"\x10\x20\x30\xff" * 64 for _ in range(64))
        stored = zlib.compressobj(0)
        idat = stored.compress(rows) + stored.flush()
        chunk = lambda kind, body: struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
        png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 64, 64, 8, 6, 0, 0, 0)) + chunk(b"IDAT", idat) + chunk(b"IEND", b"")
        path = Path(tempfile.mkdtemp()) / "a.frame.png"
        path.write_bytes(png)
        catalogue.recompress(path)
        packed = path.read_bytes()
        self.assertLess(len(packed), len(png) // 4)
        body = b"".join(packed[i + 8:i + 8 + n] for i, n in self._chunks(packed) if packed[i + 4:i + 8] == b"IDAT")
        self.assertEqual(zlib.decompress(body), rows)
        self.assertTrue(packed.endswith(chunk(b"IEND", b"")))

    @staticmethod
    def _chunks(data):
        import struct
        position = 8
        while position < len(data):
            (length,) = struct.unpack(">I", data[position:position + 4])
            yield position, length
            position += 12 + length

    def test_the_right_to_left_arrangement_is_previewed_once_unless_asked_for_in_every_theme(self):
        root, verify = tree()
        once = self.run_into(root, verify, "once")
        self.assertTrue((once / "pages/gallery-a/governed.rtl.html").is_file())
        self.assertFalse((once / "pages/gallery-a/dark.rtl.html").exists())
        every = self.run_into(root, verify, "every", "--rtl-in-every-theme")
        self.assertTrue((every / "pages/gallery-a/dark.rtl.html").is_file())

    def test_the_pages_state_that_they_are_not_evidence(self):
        root, verify = tree()
        text = (self.run_into(root, verify, "out") / "index.html").read_text(encoding="utf-8")
        self.assertIn("establishes no usability validation", text)


if __name__ == "__main__":
    unittest.main()
