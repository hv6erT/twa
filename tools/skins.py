#!/usr/bin/env python3
"""Makes twa's skins from the skin "zmierzch".

Every color of skins/zmierzch.json plays a role (the ground, the text, the accent, the cursor...);
the rules of zmierzch with their colors replaced by roles, and its glyphs, are the template of every
other skin.
A skin is then its palette: a color for each role. "papier" has a palette written by hand; the
skins of Midnight Commander have palettes made from the colors of their elements, read from its
.ini files (the package mc-data, GPL-3+ like twa), whose spellings tal reads as they are.

    python3 tools/skins.py <folder with the .ini skins of Midnight Commander>

writes skins/papier.json and skins/<name>.json for every skin of `MC_SKINS`, and checks that the
template with the palette of zmierzch gives zmierzch back.
"""

import configparser
import json
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent.parent / "skins"

# The role of each color of zmierzch.
ROLES = {
    "#15171c": "ground", "#c8ccd4": "text", "#5cb8e0": "accent", "#ffffff": "strong",
    "#264a66": "focus", "#6f7684": "dim", "#0d1117": "onlit", "#242833": "raised",
    "#1c1f26": "bar", "#d6dae2": "wintext", "#f0a070": "warn", "#3d4656": "hover",
    "#2a2f3a": "menu", "#3b404c": "line", "#d8f0de": "droptext", "#1e3a2c": "drop",
    "#c6d6e4": "veiltext", "#22262e": "current", "#ffe08a": "markfocus", "#1d3a4c": "selground",
    "#21384a": "veil", "#2a6a8c": "veilhot", "#9aa3b2": "faint", "#e8c26e": "mark",
    "#3a1c20": "wrong", "#7fa8d0": "frame", "#8fd0f0": "key", "#aab1bd": "bartext",
    "#d4ecf8": "cardon", "#1d2c3a": "cardground", "#2f3a4a": "cell", "#7fcf9a": "new",
    "#8a93a3": "group", "#8fb8ff": "folder", "#323947": "button", "#151820": "field",
    "#2a303b": "chip", "#7c8494": "card", "#b39ddb": "sign", "#c9b6f2": "signon",
    "#8d9aab": "target", "#1a2630": "targetground", "#93ab9b": "heretext", "#1a2a22": "here",
    "#3a4150": "keycap", "#ffd27a": "hit", "#0b0d10": "input", "#232832": "switch",
    "#a8925a": "markcut", "#c8b27a": "markcutfocus", "#f0c070": "asking", "#4b505c": "shadeink",
    "#08090b": "shade", "#5f6878": "guess", "#5f6676": "menudim", "#e8a0a6": "close",
    "#c0444f": "closehot", "#7fc99a": "ok", "#13293a": "changedground", "#14301f": "savedground",
    "#3a2e10": "editground", "#fff3d6": "edittext",
}


def family(select):
    """The family of the selector `select`: its palette may give its roles colors of their own."""
    if select.startswith(("menu", "top")) or select in ("label.menukey", "dialog.popup"):
        return "menu"
    if select.startswith(("dialog", "button", "tick", "input", "search", "values", "intake", "head-picture")):
        return "dialog"
    if select.startswith(("bar", "shortcut")) or select.endswith("label.bar"):
        return "bar"
    return "core"


def roled(rule):
    """The roles of the colors of `rule`: the accent behind text is "lit", and white or black text,
    or any text on a chip or on the ground of a wrong field, is named after what it stands on
    ("on:focus", "on:lit", "on:chip", "on:wrong"), or "strong" on nothing given."""
    style = rule["style"]
    made = {}
    paper = style.get("paper")
    under = None if paper is None else ("lit" if paper == "#5cb8e0" else ROLES[paper])

    if paper is not None:
        made["paper"] = under

    if "ink" in style:
        ink = style["ink"]
        made["ink"] = ("on:" + under if under else "strong") if ink in ("#ffffff", "#0d1117") or under in ("chip", "wrong") else ROLES[ink]

    return made


def template(sheet):
    """The rules of `sheet` with roles for colors: (selector, style, roles)."""
    return [(rule["select"], rule["style"], roled(rule)) for rule in sheet["rules"]]


def colored(palette, kind, role):
    """The color of `role` in the family `kind` of `palette`, or of the core when the family has
    none of its own."""
    for one in (palette.get(kind, {}), palette["core"]):
        if role in one:
            return one[role]

    raise KeyError(f"no color for {kind}:{role}")


def made(rules, palette, description, glyphs):
    """The sheet of the template `rules` in the colors of `palette`, with the glyphs `glyphs`."""
    out = []

    for select, style, roles in rules:
        given = dict(style)

        for field, role in roles.items():
            given[field] = colored(palette, family(select), role)

        out.append({"select": select, "style": given})

    return {"description": description, "rules": out, "glyphs": glyphs}


def identity(rules):
    """The palette of zmierzch, taken from it; a role with two colors is a mistake of `ROLES`."""
    palette = {"core": {}}

    for select, style, roles in rules:
        for field, role in roles.items():
            kind = palette.setdefault(family(select), {})
            known = kind.get(role, palette["core"].get(role))

            if known is not None and known != style[field]:
                if role in kind:
                    raise ValueError(f"{select}: {role} is {known} and {style[field]}")
                kind[role] = style[field]
            elif known is None:
                palette["core"][role] = style[field]

    return palette


# The palette of "papier": a warm white ground, dark text, the accent navy.
PAPIER = {
    "core": {
        "ground": "#f6f4ee", "text": "#2b2f36", "accent": "#1f6f9a", "strong": "#111111",
        "lit": "#1f6f9a", "on:lit": "#ffffff", "focus": "#2d6f9c", "on:focus": "#ffffff",
        "dim": "#7c7f86", "raised": "#ffffff", "bar": "#ebe8df", "wintext": "#2b2f36",
        "warn": "#a8481a", "hover": "#dbe7f2", "on:hover": "#111111", "menu": "#ffffff",
        "line": "#c9c4b8", "droptext": "#1e4a2b", "drop": "#dcefe1", "veiltext": "#2b2f36",
        "current": "#e4e0d6", "markfocus": "#ffe2b0", "selground": "#d7e7f1", "veil": "#d7e7f1",
        "veilhot": "#3d84b0", "on:veilhot": "#ffffff", "faint": "#6b6f76", "mark": "#a5520a",
        "wrong": "#f6dcdc", "frame": "#1f6f9a", "key": "#1f6f9a", "bartext": "#55585e",
        "cardon": "#1d4f91", "cardground": "#dbe7f2", "cell": "#dbe7f2", "new": "#2e7d4f",
        "on:new": "#ffffff", "group": "#55585e", "folder": "#1d4f91", "button": "#e8e5dc",
        "field": "#f1efe8", "chip": "#dcd8cd", "card": "#6b6f76", "sign": "#6a4fa3",
        "signon": "#6a4fa3", "target": "#55585e", "targetground": "#e4ecf2", "heretext": "#2e5a3a",
        "here": "#e3f0e6", "keycap": "#e8e5dc", "on:keycap": "#111111", "hit": "#a5520a",
        "input": "#ffffff", "on:input": "#111111", "on:field": "#111111", "switch": "#e4e0d6",
        "markcut": "#b58a5a", "markcutfocus": "#ffe2b0", "asking": "#a5520a", "shadeink": "#a3a6ac",
        "shade": "#c9c4b8", "guess": "#9a9da3", "menudim": "#a3a6ac", "close": "#8a2a2a",
        "closehot": "#b8322e", "on:closehot": "#ffffff", "on:mark": "#ffffff", "on:raised": "#111111",
        "on:ground": "#111111", "on:chip": "#2b2f36", "on:wrong": "#a8481a", "ok": "#2e7d4f",
        "changedground": "#dbe9f5", "savedground": "#dcefe1", "editground": "#fbeccb", "edittext": "#3d2a00",
    },
}


def mc_color(said):
    """A color of Midnight Commander as tal reads it, or none for an empty one."""
    said = said.strip()

    return said or None


# The sixteen named colors of Midnight Commander as the terminal shows them by default.
MC_NAMES = {
    "black": (0, 0, 0), "red": (170, 0, 0), "green": (0, 170, 0), "brown": (170, 85, 0), "blue": (0, 0, 170),
    "magenta": (170, 0, 170), "cyan": (0, 170, 170), "lightgray": (170, 170, 170), "gray": (85, 85, 85),
    "brightred": (255, 85, 85), "brightgreen": (85, 255, 85), "yellow": (255, 255, 85), "brightblue": (85, 85, 255),
    "brightmagenta": (255, 85, 255), "brightcyan": (85, 255, 255), "white": (255, 255, 255),
}

# The steps of the cube of 216 colors of a terminal.
CUBE = (0, 95, 135, 175, 215, 255)


def mc_rgb(said):
    """The red, green and blue of a color of Midnight Commander (a name, colorN, grayN or rgbXYZ),
    or none for a spelling it is not."""
    if said in MC_NAMES:
        return MC_NAMES[said]
    if said.startswith("color") and said[5:].isdigit():
        n = int(said[5:])
        if n < 16:
            return list(MC_NAMES.values())[n]
        if n < 232:
            n -= 16
            return (CUBE[n // 36], CUBE[n // 6 % 6], CUBE[n % 6])
        if n < 256:
            level = 8 + 10 * (n - 232)
            return (level, level, level)
    if said.startswith("gray") and said[4:].isdigit() and int(said[4:]) < 24:
        level = 8 + 10 * int(said[4:])
        return (level, level, level)
    if said.startswith("rgb") and len(said) == 6 and all(c in "012345" for c in said[3:]):
        return tuple(CUBE[int(c)] for c in said[3:])
    return None


def contrast(one, other):
    """The contrast of two colors of Midnight Commander as the ratio of their luminances (1 to 21),
    or 1 when either has no known color."""
    def luminance(said):
        rgb = mc_rgb(said)
        if rgb is None:
            return None
        lin = [c / 255 / 12.92 if c / 255 <= 0.03928 else ((c / 255 + 0.055) / 1.055) ** 2.4 for c in rgb]
        return 0.2126 * lin[0] + 0.7152 * lin[1] + 0.0722 * lin[2]
    a, b = luminance(one), luminance(other)
    if a is None or b is None:
        return 1
    return (max(a, b) + 0.05) / (min(a, b) + 0.05)


def readable(choices, on):
    """The first of `choices` that reads on `on` (a contrast of 3 at least), or the one that reads
    best: the ink of a warning taken from an element whose colors were meant as a background."""
    for one in choices:
        if contrast(one, on) >= 3:
            return one
    return max(choices, key=lambda one: contrast(one, on))


def mc_pair(skin, section, key, under):
    """The ink and paper of the element `key` of `section`, either falling to `under`."""
    text = skin.get(section, key, fallback="")
    parts = (text.split(";") + ["", ""])[:2]
    ink, paper = mc_color(parts[0]), mc_color(parts[1])

    return (ink or under[0], paper or under[1])


def mc_palette(skin, wide):
    """The palette of a skin of Midnight Commander: its elements give the roles they are, and the
    roles it has no element for take the nearest one of them; "ok", which none gives, is a green
    that reads on the ground (in a window, on the window), of the 256 colors when the skin is
    `wide`; in a window the lines, the marks of the search and what is being asked read on it. The text of the foot is
    that of the labels of its button bar where it reads on the bar, else that of its numbers."""
    core = mc_pair(skin, "core", "_default_", ("lightgray", "black"))
    selected = mc_pair(skin, "core", "selected", core)
    marked = mc_pair(skin, "core", "marked", core)
    both = mc_pair(skin, "core", "markselect", (marked[0], selected[1]))
    header = mc_pair(skin, "core", "header", core)
    entry = mc_pair(skin, "core", "input", selected)
    folder = (mc_color(skin.get("filehighlight", "directory", fallback="").split(";")[0]) or core[0], core[1])
    dialog = mc_pair(skin, "dialog", "_default_", ("black", "lightgray"))
    focus = mc_pair(skin, "dialog", "dfocus", selected)
    title = mc_pair(skin, "dialog", "dtitle", dialog)
    hot = mc_pair(skin, "dialog", "dhotnormal", title)
    error = mc_pair(skin, "error", "_default_", ("white", "red"))
    menu = mc_pair(skin, "menu", "_default_", dialog)
    menusel = mc_pair(skin, "menu", "menusel", selected)
    menuhot = mc_pair(skin, "menu", "menuhot", menu)
    inactive = mc_pair(skin, "menu", "menuinactive", menu)
    number = mc_pair(skin, "buttonbar", "hotkey", ("white", "black"))
    label = mc_pair(skin, "buttonbar", "button", selected)
    ground, text = core[1], core[0]
    on_cursor, cursor = selected
    warn = readable([error[1], "brightred", error[0]], ground)
    dialog_warn = readable([error[1], "brightred", error[0]], dialog[1])
    ok = readable((["color114", "rgb030"] if wide else ["brightgreen", "green"]), ground)

    return {
        "core": {
            "ground": ground, "text": text, "accent": header[0], "strong": header[0], "lit": cursor, "on:lit": on_cursor,
            "focus": cursor, "on:focus": on_cursor, "dim": text, "raised": dialog[1], "bar": number[1], "wintext": dialog[0],
            "warn": warn, "hover": cursor, "on:hover": on_cursor, "menu": menu[1], "line": text, "droptext": on_cursor,
            "drop": cursor, "veiltext": on_cursor, "current": ground, "markfocus": both[0], "selground": cursor,
            "veil": cursor, "veilhot": cursor, "on:veilhot": on_cursor, "faint": text, "mark": marked[0], "wrong": error[1],
            "frame": dialog[0], "key": hot[0], "bartext": number[0], "cardon": on_cursor, "cardground": cursor, "cell": cursor,
            "new": cursor, "on:new": on_cursor, "group": header[0], "folder": folder[0], "button": dialog[1], "field": entry[1],
            "on:field": entry[0], "chip": label[1], "card": text, "sign": header[0], "signon": on_cursor, "target": on_cursor,
            "targetground": cursor, "heretext": on_cursor, "here": cursor, "keycap": focus[1], "on:keycap": focus[0], "hit": marked[0],
            "input": entry[1], "on:input": entry[0], "switch": ground, "markcut": marked[0], "markcutfocus": both[0],
            "asking": marked[0], "shadeink": text, "shade": "black", "guess": text, "menudim": inactive[0], "close": error[0],
            "closehot": error[1], "on:closehot": error[0], "on:mark": on_cursor, "on:raised": title[0], "on:ground": header[0], "on:chip": label[0],
            "on:wrong": readable([error[0], "brightred", "white"], error[1]), "ok": ok,
            "changedground": ground, "savedground": ground, "editground": entry[1], "edittext": entry[0],
        },
        "dialog": {
            "lit": focus[1], "on:lit": focus[0], "hover": focus[1], "on:hover": focus[0], "dim": dialog[0], "warn": dialog_warn, "line": dialog[0],
            "ok": readable((["color22", "color28"] if wide else ["green", "black"]), dialog[1]), "asking": readable([marked[0], "brown", "black"], dialog[1]),
            "sign": readable([header[0], "magenta", "blue"], dialog[1]),
        },
        "menu": {
            "lit": menusel[1], "on:lit": menusel[0], "hover": menusel[1], "on:hover": menusel[0], "wintext": menu[0], "text": menu[0],
            "bar": menu[1], "menu": menu[1], "key": menuhot[0], "accent": menuhot[0], "frame": menu[0], "bartext": menu[0],
            "chip": label[1], "on:chip": label[0],
        },
        "bar": {"wintext": label[0], "accent": number[0], "hover": label[1], "on:hover": label[0], "bartext": readable([label[0], number[0]], number[1])},
    }


# The skins of Midnight Commander that twa carries.
MC_SKINS = ["default", "dark", "gotar", "julia256", "modarin256", "nicedark", "sand256", "xoria256"]


def written(path, skin):
    """Writes `skin` to `path`, one rule to a line."""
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
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main():
    zmierzch = json.loads((HERE / "zmierzch.json").read_text(encoding="utf-8"))["sheet"]
    rules = template(zmierzch)
    glyphs = zmierzch["glyphs"]
    back = made(rules, identity(rules), zmierzch["description"], glyphs)

    if back["rules"] != zmierzch["rules"]:
        raise SystemExit("the template does not give zmierzch back")

    written(HERE / "zmierzch.json", {"sheet": zmierzch})
    written(HERE / "papier.json", {"sheet": made(rules, PAPIER, "Papier: a warm white ground, dark text, the accent navy.", glyphs)})

    if len(sys.argv) > 1:
        folder = pathlib.Path(sys.argv[1])

        for name in MC_SKINS:
            skin = configparser.ConfigParser(strict=False, interpolation=None)
            skin.optionxform = str
            skin.read(folder / f"{name}.ini", encoding="utf-8")
            about = f"Midnight Commander's skin {name} ({name}.ini of mc-data, GPL-3+), carried over to twa's elements."
            written(HERE / f"{name}.json", {"from": "MC", "sheet": made(rules, mc_palette(skin, name.endswith("256")), about, glyphs)})


if __name__ == "__main__":
    main()
