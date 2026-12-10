#!/usr/bin/env python3
"""The review catalogue for native readers (ADR-067): every committed screen in every locale it is verified
in, beside the source locale, with the strings of both.

Host-only tool (ADR-004): standard library only, Python 3.11+. Frames are `mdux-verify-ui`'s own readbacks of
the committed bundles, so a reviewer sees what the verifier checked. It writes a directory and sends nothing.

    catalogue.py --verify <mdux-verify-ui> --output <dir> [--screen <id> ...]
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tomllib
from html import escape
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from exchange import SOURCE_LOCALE, source_for  # noqa: E402
from generate_locale_registry import _digest, unbaked  # noqa: E402
from text_recipes import units  # noqa: E402


def stale(root: Path, screen: str) -> list[str]:
    """What of `screen` is older than its recipes, and would show words beside frames that do not hold them."""
    package = json.loads((root / "generated" / "screen" / screen / "package.json").read_text(encoding="utf-8"))
    report = json.loads((root / "generated" / "screen" / screen / "report.json").read_text(encoding="utf-8"))
    # The recipe and every input it was baked from, the `.medui` source among them.
    moved = [each["path"] for each in report.get("inputs", [])
             if not (root / each["path"]).is_file() or _digest(root / each["path"]) != each["sha256"]]
    found = ([screen] if unbaked(root, screen, "screen") else []) + moved
    for approved in package.get("approvedTextPackages", []):
        name = approved["packageId"]
        if unbaked(root, name) or _digest(root / "generated" / "text" / name / "package.json") != approved["packageSha256"]:
            found.append(name)
    return found


def strings_of(root: Path, screen: str, locale: str) -> dict:
    recipe = tomllib.loads((root / "recipes" / "screen" / f"{screen}.toml").read_text(encoding="utf-8"))
    found = {}
    for package in recipe.get("text", {}).get("packages", []):
        name = Path(package).parent.name
        if name.endswith(f"-{locale.lower()}"):
            source = (root / "recipes" / "text" / f"{name}.toml").read_text(encoding="utf-8")
            found.update({unit.id: unit for unit in units(source)})
    return found


def page(screen: str, locales: list[str], frames: dict[str, list[str]], rows: dict[str, dict]) -> str:
    others = [locale for locale in locales if locale != SOURCE_LOCALE]
    out = [f"<h2 id={screen!r}>{escape(screen)}</h2>"]
    for locale in others:
        out.append(f"<h3>{escape(locale)}</h3><table><tr><th>{SOURCE_LOCALE}</th><th>{escape(locale)}</th></tr><tr>")
        for shown in (SOURCE_LOCALE, locale):
            out.append("<td>" + "".join(f'<img src="{escape(name)}" alt="{escape(screen)} {escape(shown)}">'
                                        for name in frames.get(shown, [])) + "</td>")
        out.append("</tr>")
        for identifier, unit in rows[locale].items():
            source = source_for(identifier, rows[SOURCE_LOCALE])
            out.append(f"<tr><td>{escape(source.text if source else '')}</td><td lang={locale!r}>{escape(unit.text)}"
                       f"<br><small>{escape(identifier)}</small></td></tr>")
        out.append("</table>")
    if not others:
        # Nothing to compare with yet: the source screen and its strings are still what there is to review.
        out += [f'<img src="{escape(name)}" alt="{escape(screen)} {SOURCE_LOCALE}">' for name in frames.get(SOURCE_LOCALE, [])]
        out.append("<table>" + "".join(f"<tr><td>{escape(unit.text)}<br><small>{escape(identifier)}</small></td></tr>"
                                       for identifier, unit in rows.get(SOURCE_LOCALE, {}).items()) + "</table>")
    return "\n".join(out)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--verify", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--screen", action="append")
    arguments = parser.parse_args(argv)
    root = arguments.root.resolve()
    output = arguments.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    screens = arguments.screen or sorted(path.parent.name for path in (root / "generated" / "screen").glob("*/package.json"))

    sections, failed = [], []
    for screen in screens:
        bundle = root / "generated" / "screen" / screen
        if behind := stale(root, screen):
            failed.append(screen)
            print(f"error: {screen}: re-bake before reviewing: {', '.join(sorted(set(behind)))}", file=sys.stderr)
            continue
        for old in output.glob(f"{screen}.*.png"):
            old.unlink()  # a frame of an earlier run is never shown for this one
        locales = json.loads((bundle / "verification.json").read_text(encoding="utf-8")).get("renderScopes", [])
        result = subprocess.run([arguments.verify, f"--screen={bundle}", "--locales=all", f"--frame-image-dir={output}"],
                                cwd=root, capture_output=True, text=True, encoding="utf-8", errors="replace")
        if result.returncode != 0:
            failed.append(screen)
            print(f"error: {screen}: {(result.stdout + result.stderr).strip()}", file=sys.stderr)
            continue
        frames = {locale: sorted(path.name for path in output.glob(f"{screen}.{locale}*.frame.png")) for locale in locales}
        if SOURCE_LOCALE not in locales:
            # A screen with no localised words (marks, symbols) is shown as it is: there is nothing to compare.
            shown = sorted(path.name for path in output.glob(f"{screen}.*.frame.png"))
            sections.append(f"<h2 id={screen!r}>{escape(screen)}</h2>"
                            + "".join(f'<img src="{escape(name)}" alt="{escape(screen)}">' for name in shown))
        else:
            sections.append(page(screen, locales, frames, {locale: strings_of(root, screen, locale) for locale in locales}))
    document = ("<!doctype html><meta charset=utf-8><title>MduX translation review</title>"
                "<style>table{border-collapse:collapse}td,th{border:1px solid #888;padding:4px;vertical-align:top}"
                "img{max-width:46vw;display:block}</style>"
                "<p>Demonstration screens. Reviewing them here approves nothing: record a review with "
                "<code>exchange.py record</code>.</p>" + "\n".join(sections) + "\n")
    (output / "index.html").write_text(document, encoding="utf-8", newline="\n")
    print(f"wrote {output / 'index.html'}: {len(sections)} screen(s)")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
