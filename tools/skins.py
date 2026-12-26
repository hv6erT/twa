#!/usr/bin/env python3
"""Carries the rules of the skin "zmierzch" over to twa's other skins.

Every skin of twa/skins has the rules of zmierzch, each in its own colors, many of them chosen by
hand. When zmierzch gets a new rule, or a rule there turns bold or loses its line,

    python3 tools/skins.py

gives the others the same: what is there keeps its colors, and a new rule takes the colors the skin
gives elsewhere to what zmierzch paints alike. A color zmierzch has nowhere else tells nothing about
the other skins, so the rules with it are named, and are written into them by hand.

    python3 tools/skins.py --check

writes nothing and fails when a skin is not up to date.
"""

import collections
import json
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent.parent / "skins"

# The fields of a style that are colors.
COLORS = ("paper", "ink")


def family(select):
    """The family of the selector `select`: menus, windows and bars may have colors of their own."""
    if select.startswith(("menu", "top")) or select in ("label.menukey", "dialog.popup"):
        return "menu"
    if select.startswith(("dialog", "button", "tick", "input", "search", "values", "intake", "head-picture")):
        return "dialog"
    if select.startswith(("bar", "shortcut")) or select.endswith("label.bar"):
        return "bar"
    return "core"


def alike(select, style, field):
    """What the color `field` of a rule is alike by, the closest likeness first: what the rule
    paints begins the same, then the family, then only the color; each with the color it stands on
    or under before without."""
    other = style.get("ink" if field == "paper" else "paper")
    first = select.replace(":", " ").replace(".", " ").split()[0]
    places = (("element", first), ("family", family(select)), ("any", ""))

    return [(field, style[field], place, *beside) for place in places for beside in ((other,), ())]


def seen(rules, own):
    """How often the skin `own` (its styles by selector) gives each color to each likeness of the
    rules `rules` of zmierzch."""
    counts = collections.defaultdict(collections.Counter)

    for select, style in rules.items():
        for field in COLORS:
            if field in style and field in own.get(select, {}):
                for likeness in alike(select, style, field):
                    counts[likeness][own[select][field]] += 1

    return counts


def colored(select, style, field, counts):
    """The color a skin gives to the closest likeness of the color `field` of a rule, or none."""
    for likeness in alike(select, style, field):
        if counts[likeness]:
            return counts[likeness].most_common(1)[0][0]

    return None


def carried(zmierzch, sheet):
    """The rules of `sheet` brought up to those of `zmierzch`, in their order, each rule only the
    skin has after the one it stood after; and the selectors whose colors nothing tells."""
    rules = {rule["select"]: rule["style"] for rule in zmierzch["rules"]}
    own = {rule["select"]: rule["style"] for rule in sheet["rules"]}
    counts = seen(rules, own)
    made, unknown = [], []

    for select, style in rules.items():
        given = {}

        for field, value in style.items():
            if field in COLORS:
                value = own.get(select, {}).get(field) or colored(select, style, field, counts)

                if value is None:
                    unknown.append(select)

            given[field] = value

        made.append({"select": select, "style": given})

    before = None

    for rule in sheet["rules"]:
        if rule["select"] not in rules:
            at = next((at + 1 for at, one in enumerate(made) if one["select"] == before), 0)
            made.insert(at, rule)

        before = rule["select"]

    return made, unknown


def spelled(skin):
    """The text of the file of `skin`, one rule to a line."""
    sheet = skin["sheet"]
    lines = ["{"]

    if "from" in skin:
        lines.append(f'  "from": {json.dumps(skin["from"], ensure_ascii=False)},')

    lines.append('  "sheet": {')
    lines.append(f'    "description": {json.dumps(sheet["description"], ensure_ascii=False)},')
    lines.append('    "rules": [')
    lines.append(",\n".join("      " + json.dumps(rule, ensure_ascii=False) for rule in sheet["rules"]))
    lines.append("    ],")
    lines.append(f'    "glyphs": {json.dumps(sheet["glyphs"], ensure_ascii=False)}')
    lines.append("  }")
    lines.append("}")

    return "\n".join(lines) + "\n"


def main():
    checking = "--check" in sys.argv[1:]
    zmierzch = json.loads((HERE / "zmierzch.json").read_text(encoding="utf-8"))["sheet"]
    failed = []

    for path in sorted(HERE.glob("*.json")):
        was = path.read_text(encoding="utf-8")
        skin = json.loads(was)

        if path.stem != "zmierzch":
            skin["sheet"]["rules"], unknown = carried(zmierzch, skin["sheet"])
            skin["sheet"]["glyphs"] = zmierzch["glyphs"]

            if unknown:
                failed.append(f"{path.name}: colors to write by hand: {', '.join(unknown)}")
                continue

        if spelled(skin) != was:
            if checking:
                failed.append(f"{path.name}: not up to date, run tools/skins.py")
            else:
                path.write_text(spelled(skin), encoding="utf-8", newline="\n")

    if failed:
        raise SystemExit("\n".join(failed))


if __name__ == "__main__":
    main()
