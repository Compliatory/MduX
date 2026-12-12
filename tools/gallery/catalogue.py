#!/usr/bin/env python3
# SPDX-License-Identifier: EUPL-1.2
# Author: Ambroise Leclerc
"""The component gallery catalogue (#560, ADR-092): an indexed, static set of rendered pages for review.

Host-only tool (ADR-004): standard library only, Python 3.11+. It renders every gallery screen with `mdux-verify-ui`
(the same headless render the verification uses, so a reviewer sees what the verifier checked) in every approved
theme and layout direction, and writes a directory: `index.html`, one page per component with its state-by-appearance
coverage from `docs/medui/gallery-matrix.json`, the frames, and `provenance.json` naming the commit and the digest of
every committed artifact the pages were rendered from.

    catalogue.py --verify <mdux-verify-ui> --output <dir> [--commit <sha>] [--screen <id> ...]

It writes a directory and sends nothing anywhere: where a catalogue is published is the maintainer's decision
(ADR-092 D5). The catalogue is never an input to verification: nothing in the repository reads it, and a frame in it
establishes no claim that `generated/` does not already make. It is review material, not a usability validation, a
clinical review or a certification.

The output is deterministic for one set of committed artifacts and one render device: no timestamp, no absolute path,
sorted names. Frames are readbacks of a Vulkan device, and a different device may differ in the last bit; that is why
the byte-compared evidence is `generated/` and not this directory.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
import shutil
import subprocess
import sys
import zlib
from html import escape
from pathlib import Path

DIRECTIONS = ("ltr", "rtl")
STYLE = ("<style>body{font-family:sans-serif;margin:1.5em}table{border-collapse:collapse}td,th{border:1px solid #888;"
         "padding:3px 6px;vertical-align:top}img{max-width:46vw;display:block;border:1px solid #ccc}"
         ".V{background:#cfe8cf}.N{background:#e0e0e0}.M{background:#f4b4b4}</style>")
NOTICE = ("<p>Review material rendered from the committed gallery screens. It is not an input to verification and "
          "establishes no usability validation, clinical review, native-reader approval, certification or production "
          "readiness.</p>")


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def commit_of(root: Path, given: str | None) -> str:
    if given:
        return given
    result = subprocess.run(["git", "-C", str(root), "rev-parse", "HEAD"], capture_output=True, text=True, check=False)
    return result.stdout.strip() if result.returncode == 0 and result.stdout.strip() else "unknown"


def render(verify: str, root: Path, screen: str, theme: str, direction: str, frames: Path) -> str | None:
    frames.mkdir(parents=True, exist_ok=True)
    for old in frames.rglob("*.frame.png"):
        old.unlink()  # a frame of an earlier run is never shown for this one
    command = [verify, f"--screen={root / 'generated' / 'screen' / screen}", "--locales=all", f"--frame-image-dir={frames}"]
    if theme:
        command.append(f"--theme={theme}")
    if direction == "rtl":
        command.append("--direction=rtl")
    result = subprocess.run(command, cwd=root, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False)
    if result.returncode != 0:
        return (result.stdout + result.stderr).strip()
    for frame in sorted(frames.rglob("*.frame.png")):  # a screen of several pages writes one folder per page
        recompress(frame)
    return None


def recompress(path: Path) -> None:
    """Re-encodes a frame's pixel data at the best deflate level, leaving every other byte alone.

    `mdux-verify-ui` writes frames with stored deflate blocks (about 4 MB each); the same scanlines compress about a
    hundredfold, which is what makes the whole gallery small enough to carry. A file that is not a PNG this can read is left as it is.
    """
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        return
    position, chunks, pixels = 8, [], b""
    while position + 8 <= len(data):
        (length,) = struct.unpack(">I", data[position:position + 4])
        kind, body = data[position + 4:position + 8], data[position + 8:position + 8 + length]
        position += 12 + length
        if kind == b"IDAT":
            pixels += body
        else:
            chunks.append((kind, body))
    try:
        packed = zlib.compress(zlib.decompress(pixels), 9)
    except zlib.error:
        return
    out = bytearray(data[:8])
    for kind, body in chunks:
        if kind == b"IEND":
            out += struct.pack(">I", len(packed)) + b"IDAT" + packed + struct.pack(">I", zlib.crc32(b"IDAT" + packed))
        out += struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    path.write_bytes(bytes(out))


def appearance_name(theme: str, direction: str) -> str:
    return f"{theme or 'governed'}.{direction}"


def component_page(component: dict, axes: dict, appearances: dict[str, dict[str, list[str]]]) -> str:
    cells_per_row = len(axes["themes"]) * len(axes["locales"]) * len(axes["directions"])
    out = [f"<!doctype html><meta charset=utf-8><title>{escape(component['name'])}</title>{STYLE}",
           f"<h1>{escape(component['name'])}</h1>{NOTICE}", "<p><a href='../index.html'>index</a></p>"]
    out.append("<h2>Pages</h2><ul>")
    for screen in component["shownOn"]:
        links = " ".join(f"<a href='../pages/{escape(screen)}/{escape(name)}.html'>{escape(name)}</a>"
                         for name in sorted(appearances.get(screen, {})))
        out.append(f"<li>{escape(screen)}: {links}</li>")
    out.append("</ul><h2>States</h2><table><tr><th>state</th><th>coverage</th></tr>")
    for row in component["states"]:
        if row["status"] == "not-applicable":
            out.append(f"<tr><td>{escape(row['state'])}</td><td class=N>not applicable: {escape(row['reason'])}</td></tr>")
            continue
        assert len(row["cells"]) == cells_per_row
        head = "".join(f"<th>{escape(t)}/{escape(d)}</th>" for t in axes["themes"] for d in axes["directions"])
        body = ""
        for li, locale in enumerate(axes["locales"]):
            body += f"<tr><th>{escape(locale)}</th>"
            for ti in range(len(axes["themes"])):
                for di in range(len(axes["directions"])):
                    flag = row["cells"][(ti * len(axes["locales"]) + li) * len(axes["directions"]) + di]
                    body += f"<td class={flag}>{flag}</td>"
            body += "</tr>"
        out.append(f"<tr><td>{escape(row['state'])}</td><td><table><tr><th></th>{head}</tr>{body}</table></td></tr>")
    out.append("</table><p>V verified, N not applicable, M missing (the gate refuses M).</p>")
    return "\n".join(out) + "\n"


def screen_page(screen: str, theme: str, direction: str, frames: list[str]) -> str:
    name = appearance_name(theme, direction)
    images = "".join(f"<h3>{escape(Path(frame).name.removeprefix(screen + '.').removesuffix('.frame.png'))}"
                     f"{' ' + escape(str(Path(frame).parent)) if str(Path(frame).parent) != '.' else ''}</h3>"
                     f"<img src='../../frames/{escape(screen)}/{escape(name)}/{escape(frame)}' alt='{escape(screen)} {escape(frame)} {escape(name)}'>"
                     for frame in frames)
    return (f"<!doctype html><meta charset=utf-8><title>{escape(screen)} {escape(name)}</title>{STYLE}"
            f"<h1>{escape(screen)} ({escape(name)})</h1>{NOTICE}<p><a href='../../index.html'>index</a></p>{images}\n")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--verify", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--commit")
    parser.add_argument("--screen", action="append")
    parser.add_argument("--rtl-in-every-theme", action="store_true",
                        help="also render the right-to-left arrangement in each theme (the default renders it in the governed palette)")
    arguments = parser.parse_args(argv)
    root, output = arguments.root.resolve(), arguments.output.resolve()
    matrix_path = root / "docs/medui/gallery-matrix.json"
    matrix = json.loads(matrix_path.read_text(encoding="utf-8"))
    axes = matrix["axes"]
    pages = sorted({s for c in matrix["components"] for s in c["shownOn"]})
    if arguments.screen:
        pages = [p for p in pages if p in arguments.screen]
    output.mkdir(parents=True, exist_ok=True)
    (output / "components").mkdir(exist_ok=True)

    failed, appearances, provenance_pages = [], {}, {}
    for screen in pages:
        bundle = root / "generated" / "screen" / screen
        provenance_pages[screen] = {name: digest(bundle / name) for name in sorted(p.name for p in bundle.glob("*.json"))}
        appearances[screen] = {}
        # A page left over from an earlier run would keep showing frames this run deleted (or never rendered, when its
        # render fails): clear the screen's pages first so a page exists only for an appearance rendered now.
        shutil.rmtree(output / "pages" / screen, ignore_errors=True)
        (output / "pages" / screen).mkdir(parents=True, exist_ok=True)
        for theme in [""] + axes["themes"]:
            for direction in DIRECTIONS:
                if direction == "rtl" and theme and not arguments.rtl_in_every_theme:
                    continue  # the matrix verifies it in every theme; the pages preview the arrangement once
                name = appearance_name(theme, direction)
                problem = render(arguments.verify, root, screen, theme, direction, output / "frames" / screen / name)
                if problem is not None:
                    failed.append(screen)
                    print(f"error: {screen} {name}: {problem}", file=sys.stderr)
                    continue
                shown = sorted(path.relative_to(output / "frames" / screen / name).as_posix()
                               for path in (output / "frames" / screen / name).rglob("*.frame.png"))
                appearances[screen][name] = shown
                (output / "pages" / screen / f"{name}.html").write_text(screen_page(screen, theme, direction, shown),
                                                                        encoding="utf-8", newline="\n")

    for component in matrix["components"]:
        shown = dict(component, shownOn=[s for s in component["shownOn"] if s in pages])
        (output / "components" / f"{component['name']}.html").write_text(
            component_page(shown, axes, appearances), encoding="utf-8", newline="\n")
    rows = "".join(f"<tr><td><a href='components/{escape(c['name'])}.html'>{escape(c['name'])}</a></td>"
                   f"<td>{escape(', '.join(c['shownOn']))}</td></tr>" for c in matrix["components"])
    (output / "index.html").write_text(
        f"<!doctype html><meta charset=utf-8><title>MduX component gallery catalogue</title>{STYLE}"
        f"<h1>Component gallery catalogue</h1>{NOTICE}<p>See <a href='provenance.json'>provenance.json</a> for the commit "
        f"and the digests of what these pages were rendered from.</p><table><tr><th>component</th><th>shown on</th></tr>"
        f"{rows}</table>\n", encoding="utf-8", newline="\n")
    provenance = {
        "schemaVersion": 1,
        "commit": commit_of(root, arguments.commit),
        "matrixSha256": digest(matrix_path),
        "screens": provenance_pages,
        "themes": axes["themes"],
        "locales": axes["locales"],
        "directions": list(DIRECTIONS),
        "note": ("Rendered with mdux-verify-ui from the committed bundles named above. Review material: not an input to "
                 "verification, and no usability validation, clinical review, certification or readiness claim."),
    }
    (output / "provenance.json").write_text(json.dumps(provenance, indent=1, sort_keys=True) + "\n", encoding="utf-8", newline="\n")
    print(f"wrote {output / 'index.html'}: {len(pages)} screen(s), {len(matrix['components'])} component page(s)")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
