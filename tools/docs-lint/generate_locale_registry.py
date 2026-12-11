#!/usr/bin/env python3
"""Generates docs/i18n/locales.json, the registry of ADR-028 D5's evidence per locale (ADR-066), and gates it.

Host-only tool (ADR-004): standard library only, Python 3.11+.

    generate_locale_registry.py            rewrites the registry
    generate_locale_registry.py --check    writes nothing; fails when the registry is stale, or when a recipe,
                                           a committed package or the declarations name a locale the registry
                                           does not admit

The registry records evidence. It is not an approval: `approved` is computed, and is false while one gap remains.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
import tomllib
from pathlib import Path

from schema_subset import violations

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "i18n"))
from text_recipes import units  # noqa: E402

REGISTRY = "docs/i18n/locales.json"
DECLARATIONS = "docs/i18n/locales.toml"
SCHEMA = "docs/i18n/locales.schema.json"
CORPORA = "tests/vectors/locales"
# What each admission covers. ADR-010 is closed: another locale needs an admission, and an ADR, of its own (ADR-066). ADR-088 admits ar-SA as a candidate and approves nothing.
ADMISSIONS = {"ADR-010": ("en-US", "fr-FR", "ru-RU", "vi-VN"), "ADR-088": ("ar-SA",)}


def _json(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))


def _digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def recipe_locales(root: Path) -> dict[str, list[str]]:
    """Every locale a recipe or a committed package names, with the files that name it."""
    named: dict[str, list[str]] = {}

    def add(locale: str, path: Path) -> None:
        named.setdefault(locale, []).append(path.relative_to(root).as_posix())

    for path in sorted((root / "recipes").glob("*/*.toml")):
        document = tomllib.loads(path.read_text(encoding="utf-8"))
        for locale in document.get("locales", {}).get("ids", []):
            add(locale, path)
        package = document.get("package", {})
        if isinstance(package, dict) and "locale" in package:
            add(package["locale"], path)
    for kind in ("font", "text", "keyboard"):
        for path in sorted((root / "generated" / kind).glob("*/package.json")):
            document = _json(path)
            for locale in document.get("locales", []) + ([document["locale"]] if "locale" in document else []):
                add(locale, path)
    return named


def _packages(root: Path, kind: str, locale: str) -> list[dict]:
    found = []
    for path in sorted((root / "generated" / kind).glob("*/package.json")):
        document = _json(path)
        if document.get("locale") == locale or locale in document.get("locales", []):
            found.append({"id": path.parent.name, "sha256": _digest(path)})
    return found


# The kinds of input a verification plan records, and the `generated/` directory of each package kind. A screen's own
# files and its shader are the same in every locale; text and fonts are recorded per locale.
SCREEN_ROLES = {"screenPackage": "package.json", "goldens": "goldens.json"}
PACKAGE_ROLES = {"shaderPackage": "shader", "imagePackage": "image", "textPackage": "text", "fontPackage": "font"}
LOCALE_ROLES = ("textPackage", "fontPackage")


def _verified(root: Path, screen: Path, plan: dict, locale: str) -> bool:
    """Whether the plan is evidence for `locale` on this screen. Nothing is assumed from an absence: every input the
    screen needs has to be recorded once, as it is committed now, and the locale has to have outcomes, all held."""
    inputs, outcomes = plan.get("inputs"), plan.get("outcomes")
    if plan.get("kind") != "screen" or plan.get("id") != screen.name or not isinstance(inputs, list) or not isinstance(outcomes, list):
        return False
    recorded: dict[str, list[str]] = {}
    seen = set()
    for entry in inputs:
        if not isinstance(entry, dict):
            return False
        role, name, scope = entry.get("role"), entry.get("id"), entry.get("locale")
        # A role this does not know, a locale where none belongs (or none where one does) and a repeat are all
        # evidence it cannot check.
        if role not in SCREEN_ROLES and role not in PACKAGE_ROLES:
            return False
        if not isinstance(name, str) or (role in LOCALE_ROLES) != isinstance(scope, str) or (role, name, scope) in seen:
            return False
        seen.add((role, name, scope))
        if scope not in (None, locale):
            continue
        path = screen / SCREEN_ROLES[role] if role in SCREEN_ROLES else root / "generated" / PACKAGE_ROLES[role] / name / "package.json"
        if (role in SCREEN_ROLES and name != screen.name) or not path.is_file() or _digest(path) != entry.get("sha256"):
            return False
        recorded.setdefault(role, []).append(name)

    package = _json(screen / "package.json")
    texts = [entry.get("packageId") for entry in package.get("approvedTextPackages", []) if entry.get("locale") == locale]
    images = [entry.get("packageId") for entry in package.get("approvedImagePackages", [])]
    if any(len(recorded.get(role, [])) != 1 for role in ("screenPackage", "goldens", "shaderPackage")):
        return False
    if not texts or sorted(recorded.get("textPackage", [])) != sorted(texts) or sorted(recorded.get("imagePackage", [])) != sorted(images):
        return False
    # Every font a text package of the locale draws with: its own, and any a run names.
    fonts = set()
    for name in texts:
        text = _json(root / "generated" / "text" / name / "package.json")
        fonts |= {text.get("atlas")} | {run["atlas"] for run in text.get("runs", []) if "atlas" in run}
    if None in fonts or not fonts <= set(recorded.get("fontPackage", [])):
        return False
    findings = [outcome.get("finding") for outcome in outcomes if isinstance(outcome, dict) and outcome.get("scope") == locale]
    return bool(findings) and all(finding == "Held" for finding in findings)


def _screens(root: Path, locale: str) -> tuple[list[str], list[str]]:
    """The screens whose committed verification, made of the packages as they are now, renders `locale` with every
    outcome held, and the components on them."""
    screens, components = [], set()
    for path in sorted((root / "generated" / "screen").glob("*/verification.json")):
        plan = _json(path)
        if locale not in plan.get("renderScopes", []) or not _verified(root, path.parent, plan, locale):
            continue
        screens.append(path.parent.name)
        for node in _json(path.parent / "package.json").get("nodes", []):
            components.add(node["kind"])
    return screens, sorted(components)


def _screens_drawing(root: Path, locale: str) -> dict[str, bool]:
    """The screens whose committed package approves a text package of `locale`, which L5 has to cover, and whether
    each approves the text package as it is committed now."""
    drawing: dict[str, bool] = {}
    for path in sorted((root / "generated" / "screen").glob("*/package.json")):
        approved = [entry for entry in _json(path).get("approvedTextPackages", []) if entry.get("locale") == locale]
        if approved:
            texts = [root / "generated" / "text" / str(entry.get("packageId")) / "package.json" for entry in approved]
            drawing[path.parent.name] = all(text.is_file() and _digest(text) == entry.get("packageSha256")
                                            for text, entry in zip(texts, approved))
    return drawing


def _corpus(root: Path, locale: str) -> dict | None:
    path = root / CORPORA / f"{locale}.json"
    if not path.is_file():
        return None
    document = _json(path)
    return {
        "path": path.relative_to(root).as_posix(),
        "sha256": _digest(path),
        "cases": len(document.get("cases", [])),
        "font": document.get("font"),
        "provenance": document.get("provenance", ""),
    }


def _is_review(review) -> bool:
    return (isinstance(review, dict) and all(isinstance(review.get(key), str) and review[key] for key in ("reviewer", "date", "corpusSha256"))
            and all(isinstance(review.get(key), list) for key in ("fonts", "packages")))


def _record_problems(root: Path, path: Path, locale: str, fonts: list[dict], packages: list[dict]) -> list[str]:
    """What stops the record at `path` approving what `locale` holds today (ADR-067). Empty: it still does."""
    try:
        record = _json(path)
    except (OSError, ValueError):
        return ["it is not a JSON document"]
    if not isinstance(record, dict):
        return ["it is not a JSON object"]
    found = [f"it names no {member}" for member in ("reviewer", "competence", "date")
             if not (isinstance(record.get(member), str) and record[member].strip())]
    if isinstance(record.get("date"), str) and re.fullmatch(r"[0-9]{4}-[0-9]{2}-[0-9]{2}", record["date"]) is None:
        found.append("its date is not YYYY-MM-DD")
    if record.get("locale") != locale:
        found.append(f"it is the record of {record.get('locale')!r}")
    if record.get("fonts") != fonts:
        found.append("the font packages are not the reviewed ones")
    if record.get("packages") != packages:
        found.append("the text and keyboard packages are not the reviewed ones")
    # The wording is compared on its own: a recipe edited and not yet re-baked leaves every package digest as reviewed.
    reviewed = record.get("strings") if isinstance(record.get("strings"), dict) else {}
    for package in packages:
        # Every reviewed package that carries words or keys has to be the bake of a recipe still in the tree.
        kind = "text" if (root / "generated" / "text" / package["id"]).is_dir() else "keyboard"
        if unbaked(root, package["id"], kind):
            found.append(f"{package['id']} is not baked from its current recipe")
        recipe = root / "recipes" / "text" / f"{package['id']}.toml"
        if kind != "text" or not recipe.is_file():
            continue
        now = string_digests(recipe)
        then = reviewed.get(package["id"]) if isinstance(reviewed.get(package["id"]), dict) else {}
        changed = sorted(key for key in {*now, *then} if now.get(key) != then.get(key))
        if changed:
            found.append(f"{package['id']} changed: {', '.join(changed)}")
        # A translation approves a meaning: the wording it translates is part of what was reviewed.
        if locale != "en-US":
            source = source_recipe(root, package["id"], locale)
            if unbaked(root, source.stem):
                found.append(f"{source.stem}, which {package['id']} translates, is gone or not baked")
                continue
            sources = record.get("sourceStrings") if isinstance(record.get("sourceStrings"), dict) else {}
            now = string_digests(source)
            then = sources.get(source.stem) if isinstance(sources.get(source.stem), dict) else {}
            moved = sorted(key for key in {*now, *then} if now.get(key) != then.get(key))
            if moved:
                found.append(f"{source.stem}, which {package['id']} translates, changed: {', '.join(moved)}")
    return found


def unbaked(root: Path, package: str, kind: str = "text") -> bool:
    """Whether the package was not baked from its recipe as that stands now; a recipe that is gone counts."""
    try:
        baked = _json(root / "generated" / kind / package / "report.json")["recipe"]
        recipe = root / baked["path"]
        return not recipe.is_file() or _digest(recipe) != baked["sha256"]
    except (OSError, ValueError, KeyError, TypeError):
        return True


def string_digests(recipe: Path) -> dict[str, str]:
    """Each translatable string of a text recipe, by id, as the digest a review records."""
    return {unit.id: hashlib.sha256(unit.text.encode("utf-8")).hexdigest()
            for unit in units(recipe.read_text(encoding="utf-8"))}


def source_recipe(root: Path, package: str, locale: str) -> Path:
    """The en-US recipe the text package `package` of `locale` translates."""
    return root / "recipes" / "text" / f"{package.removesuffix(locale.lower())}en-us.toml"


def build(root: Path) -> tuple[dict, list[str]]:
    """The registry the tree describes, and what stops it being written."""
    problems: list[str] = []
    declared = tomllib.loads((root / DECLARATIONS).read_text(encoding="utf-8"))
    locales = []
    for name, facts in sorted(declared.get("locales", {}).items()):
        tier = declared.get("tiers", {}).get(str(facts.get("tier")))
        if tier is None:
            problems.append(f"{DECLARATIONS}: '{name}' names tier {facts.get('tier')}, which is not declared")
            continue
        if name not in ADMISSIONS.get(facts.get("admission"), ()):
            problems.append(f"{DECLARATIONS}: '{name}' is covered by no recognised admission (one of {', '.join(ADMISSIONS)})")
            continue
        fonts = _packages(root, "font", name)
        texts = _packages(root, "text", name)
        # Every package that carries the locale's words or keys: what a review and an approval are of.
        packages = texts + _packages(root, "keyboard", name)
        screens, components = _screens(root, name)
        corpus = _corpus(root, name)
        review = facts.get("fixtureReview")
        record = facts.get("approvalRecord")
        gaps = []
        if tier.get("unimplemented"):
            gaps.append(f"L1: not implemented: {', '.join(tier['unimplemented'])}")
        if not fonts:
            gaps.append("L2: no committed font package names the locale")
        if not texts:
            gaps.append("L3: no committed text package")
        if corpus is None:
            gaps.append("L4: no fixture corpus")
        elif corpus["font"] not in [font["id"] for font in fonts]:
            problems.append(f"{corpus['path']}: its font '{corpus['font']}' has no committed package approving {name}")
        if review is not None and not _is_review(review):
            problems.append(f"{DECLARATIONS}: '{name}' has a fixtureReview without a reviewer, a date, a corpusSha256, fonts and packages")
            review = None
        if review is None:
            gaps.append("L4: no native reader has reviewed the corpus")
        elif corpus is None or review.get("corpusSha256") != corpus["sha256"]:
            gaps.append("L4: the recorded review is of another corpus")
        elif (review["fonts"], review["packages"]) != (fonts, packages):
            gaps.append("L4: the recorded review is of other packages")
        unverified = [screen for screen, current in _screens_drawing(root, name).items() if screen not in screens or not current]
        if not screens:
            gaps.append("L5: no screen is verified in this locale")
        elif unverified:
            gaps.append(f"L5: not verified in this locale with its current packages: {', '.join(unverified)}")
        if record is None:
            gaps.append("L6: no approval record")
        elif not (root / record).is_file():
            problems.append(f"{DECLARATIONS}: '{name}' names an approval record that does not exist: {record}")
        elif withdrawn := _record_problems(root, root / record, name, fonts, packages):
            gaps.append("L6: the approval record does not approve what the locale holds now")
            problems.append(f"{record}: the approval of {name} is withdrawn: {'; '.join(withdrawn)}")
        controls = tier.get("hazardControls", [])
        gaps += [f"L7: {control['hazard']} is {control['status']}" for control in controls if control["status"] != "implemented"]
        locales.append({
            "locale": name,
            "approved": not gaps,
            "admission": facts["admission"],
            "tier": facts["tier"],
            "script": facts["script"],
            "direction": facts["direction"],
            "shapingFeatures": tier["shapingFeatures"],
            "fonts": fonts,
            "packages": packages,
            "fixtureCorpus": corpus,
            "fixtureReview": review,
            "verifiedScreens": screens,
            "components": components,
            "approvalRecord": record,
            "hazardControls": controls,
            "gaps": gaps,
        })
    registry = {"schemaVersion": 1, "generatedBy": "tools/docs-lint/generate_locale_registry.py", "locales": locales}
    problems += [f"{SCHEMA}: {problem}" for problem in violations(registry, _json(root / SCHEMA))]

    admitted = {entry["locale"] for entry in locales}
    for locale, files in sorted(recipe_locales(root).items()):
        if locale not in admitted:
            problems.append(f"'{locale}' is not a locale {REGISTRY} admits, and is named by {', '.join(files[:3])}")
    for path in sorted((root / CORPORA).glob("*.json")):
        if path.stem not in admitted:
            problems.append(f"{path.relative_to(root).as_posix()}: a corpus for a locale the registry does not list")
    return registry, problems


def render(registry: dict) -> str:
    return json.dumps(registry, indent=2, ensure_ascii=False) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="write nothing; fail on a stale registry or an unlisted locale")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    arguments = parser.parse_args(argv)
    registry, problems = build(arguments.root)
    target = arguments.root / REGISTRY
    if not problems:
        if not arguments.check:
            target.write_text(render(registry), encoding="utf-8", newline="\n")
        elif not target.is_file() or target.read_text(encoding="utf-8") != render(registry):
            problems.append(f"{REGISTRY} is not what the tree describes; run tools/docs-lint/generate_locale_registry.py")
    for problem in problems:
        print(f"error: {problem}", file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
