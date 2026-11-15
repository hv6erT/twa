#!/usr/bin/env python3
"""Converts the skins of the old talcite::ui into style sheets of tal.

    python scripts/skins.py [--talcite=<dir>]

Reads the skins in skins/*.json, twa's built-in skin `mono` (src/mono.hpp) and the built-in roles
and glyphs of talcite (talcite/src/skin.cpp and lining.hpp), and writes:

    skins/next/<name>.json    every skin, `mono` included, as a style sheet of tal
    skins/next/keys.json      the old keys with the selectors and glyph names they became, which
                              of them talcite has built in, and the hover twins of focus rules
    <talcite>/tal/src/built.inc   the built-in sheet of tal, from the built-in roles of talcite

The old meaning is computed exactly, as twa assembles a skin today: the old names renamed, every
twa.X twinned as talcite.X, the layer `mono` underneath level by level, the built-in roles of
talcite under that, and for a level without a variant the built-in role or a plain style. Each
rule written is whole (every field of the look given), so what an old key gives does not depend on
the rules that are less specific than its own. A key that gives the same as the built-in sheet is
left out of a skin, because the built-in sheet lies underneath. Every skin carries the keys of all
skins, so that a key asked of any skin gives what the old skin gave.

The keys become selectors by a fixed table: the first part of a key (after twa. or talcite.) is
the node's class, the parts in STATES are states, the last remaining part is a part of the node
when it is in PARTS, `button` and `scroll` after another part take that part as an ancestor, and
the rest are further classes of the node. A node of HOVERED in the state focus gets a twin rule
in the state hover with the same look, since the mouse over it shows it as the keys would. Where
an old widget drew a part with styles laid over one another (Style::merge), the rule of the part
in COMPOSED is that composition of the old keys, since a rule of tal is whole. Two
old keys that would become one selector with different styles stop the conversion, as does
anything in the sources this script does not know.

Needs only the standard library of Python 3.8 or newer.
"""

import json
import pathlib
import re
import sys

LEVELS = ("mono", "16", "256", "rgb")

STATES = ("focus", "disabled", "select", "current", "mark", "drag")
STATE_WORDS = {name: name for name in STATES}
STATE_WORDS["active"] = "current"

PARTS = {"key", "title", "head", "thumb", "text", "box", "tag", "number", "status", "frame", "done", "guess", "came", "gone"}

WIDGETS = {"button", "scroll"}

HOVERED = {"button", "link", "menu", "menubar", "tick", "choice", "select"}

# The parts the old DiffViewer drew merged over the look of its row (the viewer, or the viewer in
# focus for the first row of the current hunk), and the marked words over their side: each such
# selector is the old keys merged in this order.
COMPOSED = {
    "diff::gone": ("talcite.diff", "talcite.diff.gone"),
    "diff::came": ("talcite.diff", "talcite.diff.came"),
    "diff:mark::gone": ("talcite.diff", "talcite.diff.gone", "talcite.diff.gone.mark"),
    "diff:mark::came": ("talcite.diff", "talcite.diff.came", "talcite.diff.came.mark"),
    "diff::number": ("talcite.diff", "talcite.diff.number"),
    "diff::title": ("talcite.diff", "talcite.diff.title"),
    "diff:focus::gone": ("talcite.diff.focus", "talcite.diff.gone"),
    "diff:focus::came": ("talcite.diff.focus", "talcite.diff.came"),
    "diff:focus:mark::gone": ("talcite.diff.focus", "talcite.diff.gone", "talcite.diff.gone.mark"),
    "diff:focus:mark::came": ("talcite.diff.focus", "talcite.diff.came", "talcite.diff.came.mark"),
    "diff:focus::number": ("talcite.diff.focus", "talcite.diff.number"),
    "diff:focus::title": ("talcite.diff.focus", "talcite.diff.title"),
}

FLAGS = ("bold", "faint", "italic", "under", "reverse", "crossed")

BASICS = ("black", "red", "green", "brown", "blue", "magenta", "cyan", "lightgray",
          "gray", "brightred", "brightgreen", "yellow", "brightblue", "brightmagenta", "brightcyan", "white")

BASIC_VALUES = ((0, 0, 0), (128, 0, 0), (0, 128, 0), (128, 128, 0), (0, 0, 128), (128, 0, 128), (0, 128, 128),
                (192, 192, 192), (128, 128, 128), (255, 0, 0), (0, 255, 0), (255, 255, 0), (0, 0, 255),
                (255, 0, 255), (0, 255, 255), (255, 255, 255))

STEPS = (0, 95, 135, 175, 215, 255)

RENAMES = (("twa.legend", "twa.keybar"), ("talcite.legend", "talcite.keybar"), ("twa.about.tab", "twa.tab"),
           ("twa.about.left", "twa.tab.left"), ("twa.about.right", "twa.tab.right"))

# The layout of tal's built-in sheet, which the old roles did not have, since the old widgets drew their
# own frames: windows have a thin frame, dialogs a double one and a shadow, the screen of a program
# none, and an open menu its list in a thin frame, in a window that has no frame but casts the shadow
# (a shadow is clipped to the parent, so the list's own would not show), and a list dropped under
# a node (a field's history, a selection's options) a thin frame in such a window. A skin may say
# otherwise; these rules only stand under it.
LAYOUT_RULES = [
    {"select": "window", "style": {"border": "thin"}},
    {"select": "dialog", "style": {"border": "twin", "shadow": True}},
    {"select": "window.screen", "style": {"border": "none", "shadow": False}},
    {"select": "window.popup", "style": {"border": "none", "shadow": True}},
    {"select": "menu.box", "style": {"border": "thin"}},
    {"select": "drop", "style": {"border": "thin"}},
]

# Glyphs of tal's widgets that the old ones did not have: the mark of a closed and an open branch of
# a tree. A skin may say otherwise.
LAYOUT_GLYPHS = {
    "tree.closed": {"ascii": "+", "unicode": "▸"},
    "tree.open": {"ascii": "-", "unicode": "▾"},
}

BUILT_STYLES = {
    "Style{}": {},
    "faded()": {"faint": True},
    "turned()": {"reverse": True},
    "lined()": {"under": True},
    "bolded()": {"bold": True},
    "boldly()": {"bold": True, "reverse": True},
    "pointed()": {"reverse": True, "under": True},
}


class Refused(Exception):
    """A source this script cannot read as it is."""


def indexed(which):
    """The color of palette number `which`, as talcite's Color::indexed gives it."""
    if which < 16:
        return BASIC_VALUES[which]

    if which >= 232:
        grey = 8 + 10 * (which - 232)

        return (grey, grey, grey)

    cube = which - 16

    return (STEPS[cube // 36], STEPS[(cube // 6) % 6], STEPS[cube % 6])


def colored(said):
    """The color of a spelling, as twa reads it: ("rgb", spelling), None for "default", or raises
    Refused for a spelling twa does not know."""
    if said == "default":
        return None

    if said in BASICS:
        return (indexed(BASICS.index(said)), said)

    number = re.fullmatch(r"color([0-9]{1,3})", said)

    if number and int(number.group(1)) <= 255:
        return (indexed(int(number.group(1))), said)

    grey = re.fullmatch(r"gray([0-9]{1,3})", said)

    if grey and int(grey.group(1)) <= 23:
        return (indexed(232 + int(grey.group(1))), said)

    cube = re.fullmatch(r"rgb([0-5])([0-5])([0-5])", said)

    if cube:
        return (indexed(16 + 36 * int(cube.group(1)) + 6 * int(cube.group(2)) + int(cube.group(3))), said)

    if re.fullmatch(r"#[0-9a-fA-F]{6}", said):
        return ((int(said[1:3], 16), int(said[3:5], 16), int(said[5:7], 16)), said)

    if re.fullmatch(r"#[0-9a-fA-F]{3}", said):
        return (tuple(int(one, 16) * 17 for one in said[1:]), said)

    raise Refused(said)


class Look:
    """A style of the old skin: two colors (each None for transparent, or (rgb, spelling)) and
    the six flags. Two looks are equal when they draw the same, whatever the spelling."""

    def __init__(self, ink=None, paper=None, **flags):
        self.ink = ink
        self.paper = paper
        self.flags = {name: bool(flags.get(name, False)) for name in FLAGS}

    def drawn(self):
        """What the look draws: the colors without their spelling, and the flags."""
        return (self.ink and self.ink[0], self.paper and self.paper[0], tuple(self.flags[name] for name in FLAGS))

    def __eq__(self, other):
        return self.drawn() == other.drawn()

    def written(self):
        """The look as a style of tal: every field, so that the rule is whole."""
        made = {"ink": self.ink[1] if self.ink else "default", "paper": self.paper[1] if self.paper else "default"}

        for name in FLAGS:
            made[name] = self.flags[name]

        return made


def merged(base, over):
    """The look of `over` laid on `base` as Style::merge does: a color of `over` where it has one,
    and every flag of either."""
    return Look(over.ink or base.ink, over.paper or base.paper,
                **{name: base.flags[name] or over.flags[name] for name in FLAGS})


def composed(old, keys, level):
    """The look of the old `keys` merged in order at `level`."""
    made = Look()

    for key in keys:
        made = merged(made, old.style(key, level))

    return made


def styled(one):
    """A look from an old style object, or None when twa would not take it."""
    if not isinstance(one, dict):
        return None

    colors = {}

    for which in ("foreground", "background"):
        if which not in one:
            continue

        if not isinstance(one[which], str):
            return None

        try:
            colors[which] = colored(one[which])
        except Refused:
            return None

    return Look(colors.get("foreground"), colors.get("background"),
                **{name: one.get(name) is True for name in FLAGS})


def shaded(one):
    """The four levels of an old role ([Look or None] * 4), or None when twa would not take it."""
    if isinstance(one, dict) and any(level in one for level in LEVELS):
        made = [None] * 4

        for at, level in enumerate(LEVELS):
            if level not in one:
                continue

            got = styled(one[level])

            if got is None:
                return None

            made[at] = got

        return made

    same = styled(one)

    return None if same is None else [same] * 4


def lettered(one):
    """A single code point from a string, or None."""
    return one if isinstance(one, str) and len(one) == 1 and one != "\0" else None


def glyphed(one):
    """The two levels of an old glyph ([ascii, unicode], each a letter or None), or None."""
    if isinstance(one, str):
        same = lettered(one)

        return None if same is None else [same, same]

    if not isinstance(one, dict):
        return None

    made = [None, None]

    for at, level in enumerate(("ascii", "unicode")):
        if level not in one:
            continue

        got = lettered(one[level])

        if got is None:
            return None

        made[at] = got

    return made


def renamed(into):
    """The roles of older names under the new ones, a key written in the new name winning."""
    more = []

    for key in sorted(into):
        for old, new in RENAMES:
            if key == old or key.startswith(old + "."):
                more.append((new + key[len(old):], into.pop(key)))

                break

    for key, one in more:
        into.setdefault(key, one)


def twinned(into):
    """Every twa.X also as talcite.X, unless talcite.X is written."""
    for key in sorted(into):
        if key.startswith("twa."):
            into.setdefault("talcite." + key[4:], into[key])


def gathered(doc):
    """The styles and glyphs of an old skin document, as twa assembles them."""
    styles = {}
    glyphs = {}

    for key, one in (doc.get("styles") or {}).items():
        got = shaded(one)

        if got is not None:
            styles[key] = got

    for key, one in (doc.get("glyphs") or {}).items():
        got = glyphed(one)

        if got is not None:
            glyphs[key] = got

    renamed(styles)
    renamed(glyphs)
    twinned(styles)
    twinned(glyphs)

    return styles, glyphs


def underlaid(made, plain):
    """Fills the levels of a role below its lowest one from the layer underneath."""
    for at in range(4):
        if made[at] is not None:
            return

        made[at] = plain[at]


def built_styles(talcite):
    """The built-in roles of talcite, read from building() in skin.cpp."""
    text = (talcite / "talcite" / "src" / "skin.cpp").read_text(encoding="utf-8")
    body = re.search(r"\nStyles building\(\) \{\n    return \{\n(.*?)\n    \};\n\}\n", text, re.S)

    if body is None:
        raise Refused("building() in skin.cpp")

    made = {}

    for line in body.group(1).split("\n"):
        line = line.strip()

        if line == "" or line.startswith("//"):
            continue

        one = re.fullmatch(r'\{"(talcite\.[a-z.]+)", ([A-Za-z]+\(\)|Style\{\})\},', line)

        if one is None or one.group(2) not in BUILT_STYLES or one.group(1) in made:
            raise Refused("building(): " + line)

        made[one.group(1)] = Look(**BUILT_STYLES[one.group(2)])

    return made


def drawn(talcite):
    """The three sets of frame glyphs from drawn() in lining.hpp, by border name."""
    text = (talcite / "talcite" / "src" / "lining.hpp").read_text(encoding="utf-8")
    made = {}

    for name, letters in re.findall(r"(case Border::\w+|default): return \{([^}]*)\};", text):
        signs = re.findall(r"U'(.)'", letters)

        if len(signs) != 8:
            raise Refused("drawn(): " + letters)

        made["thin" if name == "default" else name.split("::")[1]] = signs

    if sorted(made) != ["thick", "thin", "twin"]:
        raise Refused("drawn(): " + ", ".join(sorted(made)))

    return made


def built_glyphs(talcite):
    """The built-in glyphs of talcite, read from glyphing() in skin.cpp."""
    text = (talcite / "talcite" / "src" / "skin.cpp").read_text(encoding="utf-8")
    body = re.search(r"\nGlyphs glyphing\(\) \{\n(.*?)\n    return made;\n\}\n", text, re.S)

    if body is None:
        raise Refused("glyphing() in skin.cpp")

    made = {}
    signs = {}
    lines = drawn(talcite)
    names = ("across", "upright", "upper.left", "upper.right", "lower.left", "lower.right", "left.joint",
             "right.joint")
    order = (4, 5, 0, 1, 2, 3, 6, 7)

    for line in body.group(1).split("\n"):
        line = line.strip()

        if line in ("", "Glyphs made{", "};") or line.startswith("//"):
            continue

        pairs = re.findall(r'\{"(talcite\.[a-z.]+)", U\'(.)\'\},?', line)

        if pairs and re.fullmatch(r'(\{"talcite\.[a-z.]+", U\'.\'\},?\s*)+', line):
            for key, sign in pairs:
                made[key] = [sign, sign]

            continue

        declared = re.fullmatch(r"Signs ([a-z]+);", line)

        if declared:
            signs[declared.group(1)] = [None, None]

            continue

        assigned = re.fullmatch(r"([a-z]+)\.(ascii|unicode) = U'(.)';", line)

        if assigned and assigned.group(1) in signs:
            signs[assigned.group(1)][0 if assigned.group(2) == "ascii" else 1] = assigned.group(3)

            continue

        placed = re.fullmatch(r'made\.emplace\("(talcite\.[a-z.]+)", ([a-z]+)\);', line)

        if placed and placed.group(2) in signs:
            made.setdefault(placed.group(1), list(signs[placed.group(2)]))

            continue

        ruled = re.fullmatch(r'ruled\(made, "(talcite\.line\.[a-z]+)", Border::([a-z]+)\);', line)

        if ruled and ruled.group(2) in lines:
            for name, at in zip(names, order):
                sign = lines[ruled.group(2)][at]

                made.setdefault(ruled.group(1) + "." + name, [sign, sign])

            continue

        raise Refused("glyphing(): " + line)

    return made


def mono_doc(twa):
    """twa's built-in skin `mono`, from the raw string in mono.hpp."""
    text = (twa / "src" / "mono.hpp").read_text(encoding="utf-8")
    found = re.search(r'R"json\((.*)\)json"', text, re.S)

    if found is None:
        raise Refused("mono.hpp")

    return json.loads(found.group(1))


def selected(key):
    """The selector an old style key becomes."""
    words = key.split(".")[1:]

    if not words or key.split(".")[0] not in ("twa", "talcite"):
        raise Refused("key " + key)

    states = sorted({STATE_WORDS[one] for one in words[1:] if one in STATE_WORDS}, key=STATES.index)
    rest = [words[0]] + [one for one in words[1:] if one not in STATE_WORDS]
    part = rest.pop() if len(rest) > 1 and rest[-1] in PARTS else None
    ancestor = None

    for at in range(1, len(rest)):
        if rest[at] in WIDGETS:
            if at != 1:
                raise Refused("key " + key + " has more than one ancestor")

            ancestor = rest[0]
            rest = rest[1:]

            break

    made = (ancestor + " " if ancestor else "") + ".".join(rest) + "".join(":" + one for one in states)

    return made + ("::" + part if part else "")


def hovering(selector):
    """The selector of the hovered twin of `selector`, or None: a node of HOVERED in the state focus
    alone, without a part, looks the same when the mouse is over it."""
    node = selector.split(" ")[-1]

    if "::" in node or not node.endswith(":focus") or node.count(":") != 1:
        return None

    if node.split(":")[0].split(".")[0] not in HOVERED:
        return None

    return selector[:-len(":focus")] + ":hover"


def glyph_named(key):
    """The name an old glyph key becomes: the key without twa. or talcite."""
    head, _, rest = key.partition(".")

    if head not in ("twa", "talcite") or not rest:
        raise Refused("glyph " + key)

    return rest


class Old:
    """An old skin as twa wears it: the assembled roles over the built-in ones of talcite."""

    def __init__(self, styles, glyphs, built, built_signs):
        self.styles = styles
        self.glyphs = glyphs
        self.built = built
        self.built_signs = built_signs

    def style(self, key, level):
        """What Skin::style gives for `key` at `level` (0 mono to 3 rgb)."""
        if key in self.styles:
            for at in range(level, -1, -1):
                if self.styles[key][at] is not None:
                    return self.styles[key][at]

        return self.built.get(key, Look())

    def glyph(self, key, unicode):
        """What Skin::glyph gives for `key`."""
        for among in (self.glyphs, self.built_signs):
            if key in among:
                one = among[key]
                got = one[1] if unicode and one[1] is not None else one[0]

                if got is not None:
                    return got

        return "?"


def leveled(looks):
    """A rule's style from the looks at the four levels: flat when they agree, otherwise the levels
    where the look changes."""
    if all(one == looks[0] for one in looks):
        return looks[0].written()

    made = {}

    for at, one in enumerate(looks):
        if at == 0 or one != looks[at - 1]:
            made[LEVELS[at]] = one.written()

    return made


def converted(old, style_keys, glyph_keys, plain):
    """The rules and glyphs of a new sheet for an old skin. With `plain` (the old built-in skin), a
    key that gives the same there is left out, because the built-in sheet lies underneath."""
    rules = {}
    whose = {}

    for key in sorted(style_keys):
        looks = [old.style(key, level) for level in range(4)]
        selector = selected(key)

        if selector in rules:
            if [one.drawn() for one in rules[selector]] != [one.drawn() for one in looks]:
                raise Refused(f"{key} and {whose[selector]} are both {selector} but differ")

            continue

        rules[selector] = looks
        whose[selector] = key

    signs = {}
    named = {}

    for key in sorted(glyph_keys):
        pair = [old.glyph(key, False), old.glyph(key, True)]
        name = glyph_named(key)

        if name in signs:
            if signs[name] != pair:
                raise Refused(f"glyphs {key} and {named[name]} are both {name} but differ")

            continue

        signs[name] = pair
        named[name] = key

    if plain is not None:
        for selector in list(rules):
            key = whose[selector]

            if selector not in COMPOSED and key in plain.built and all(rules[selector][level] == plain.style(key, level) for level in range(4)):
                del rules[selector]

        for name in list(signs):
            key = named[name]

            if key in plain.built_signs and signs[name] == [plain.glyph(key, False), plain.glyph(key, True)]:
                del signs[name]

    for selector, keys in COMPOSED.items():
        looks = [composed(old, keys, level) for level in range(4)]

        if plain is None or any(looks[level] != composed(plain, keys, level) for level in range(4)):
            rules[selector] = looks
        else:
            rules.pop(selector, None)

    for selector in list(rules):
        twin = hovering(selector)

        if twin is not None:
            rules.setdefault(twin, rules[selector])

    return ([{"select": selector, "style": leveled(rules[selector])} for selector in sorted(rules)],
            {name: (one[0] if one[0] == one[1] else {"ascii": one[0], "unicode": one[1]})
             for name, one in sorted(signs.items())})


def written(path, made):
    """Writes JSON as twa's own files are written: two spaces, UTF-8, a newline at the end."""
    path.write_text(json.dumps(made, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")


def embedded(rules, glyphs):
    """The built-in sheet as C++: compact JSON, a rule or a glyph to a line, in raw strings of at
    most 16000 bytes each, because MSVC takes no longer string literal (adjacent ones it joins)."""
    compact = {"separators": (",", ":"), "ensure_ascii": False}
    lines = ['{"rules":[']
    lines += [json.dumps(one, **compact) + ("," if at + 1 < len(rules) else "") for at, one in enumerate(rules)]
    lines += ['],"glyphs":{']
    names = list(glyphs)
    lines += [json.dumps(name, **compact) + ":" + json.dumps(glyphs[name], **compact) + ("," if at + 1 < len(names) else "")
              for at, name in enumerate(names)]
    lines += ["}}"]
    pieces = [""]

    for line in lines:
        if ")json\"" in line:
            raise Refused("the built-in sheet holds the end of a raw string")

        if len((pieces[-1] + line + "\n").encode("utf-8")) > 16000:
            pieces.append("")

        pieces[-1] += line + "\n"

    return ("// Generated by twa/scripts/skins.py from the built-in roles and glyphs of talcite; not edited by hand.\n"
            "constexpr std::string_view built_sheet =\n" +
            "\n".join('    R"json(' + piece + ')json"' for piece in pieces) + ";\n")


def main(arguments):
    """Converts everything; returns the exit status."""
    twa = pathlib.Path(__file__).resolve().parent.parent
    talcite = twa.parent / "talcite"

    for one in arguments:
        if one.startswith("--talcite="):
            talcite = pathlib.Path(one.split("=", 1)[1]).resolve()
        else:
            print(__doc__, file=sys.stderr)

            return 2

    try:
        built = built_styles(talcite)
        built_signs = built_glyphs(talcite)
        plain = Old({}, {}, built, built_signs)

        mono_styles, mono_glyphs = gathered(mono_doc(twa))
        docs = {"mono": mono_doc(twa)}

        for path in sorted((twa / "skins").glob("*.json")):
            docs[path.stem] = json.loads(path.read_text(encoding="utf-8"))

        olds = {}

        for name, doc in docs.items():
            styles, glyphs = gathered(doc)

            if name != "mono":
                for key, one in mono_styles.items():
                    underlaid(styles.setdefault(key, [None] * 4), one)

                for key, one in mono_glyphs.items():
                    made = glyphs.setdefault(key, [None, None])

                    made[0] = made[0] if made[0] is not None else one[0]
                    made[1] = made[1] if made[1] is not None else one[1]

            olds[name] = Old(styles, glyphs, built, built_signs)

        style_keys = set(built)
        glyph_keys = set(built_signs)
        mended = []

        for name, old in olds.items():
            for key in old.styles:
                twin = "talcite." + key[4:]

                if key.startswith("twa."):
                    mended += [(name, key, level) for level in range(4)
                               if old.style(key, level) != old.style(twin, level)]

            for key in old.glyphs:
                twin = "talcite." + key[4:]

                if key.startswith("twa."):
                    mended += [(name, key, unicode) for unicode in (False, True)
                               if old.glyph(key, unicode) != old.glyph(twin, unicode)]

            style_keys |= {key for key in old.styles if key.startswith("talcite.")}
            glyph_keys |= {key for key in old.glyphs if key.startswith("talcite.")}

        rules, glyphs = converted(plain, built, built_signs, None)
        rules = rules + LAYOUT_RULES
        glyphs = dict(sorted({**glyphs, **LAYOUT_GLYPHS}.items()))

        (talcite / "tal" / "src" / "built.inc").write_text(embedded(rules, glyphs), encoding="utf-8", newline="\n")

        folder = twa / "skins" / "next"
        folder.mkdir(exist_ok=True)

        for name, old in olds.items():
            rules, glyphs = converted(old, style_keys, glyph_keys, plain)

            written(folder / (name + ".json"), {"description": docs[name].get("description", ""), "rules": rules,
                                                "glyphs": glyphs})

        written(folder / "keys.json", {"styles": {key: selected(key) for key in sorted(style_keys)},
                                       "glyphs": {key: glyph_named(key) for key in sorted(glyph_keys)},
                                       "built": {"styles": sorted(built), "glyphs": sorted(built_signs)},
                                       "hovered": {twin: selector for selector in sorted({selected(key) for key in style_keys})
                                                   if (twin := hovering(selector)) is not None},
                                       "composed": {selector: list(keys) for selector, keys in sorted(COMPOSED.items())}})
    except (Refused, OSError, ValueError) as why:
        print(f"skins.py: cannot convert: {why}", file=sys.stderr)

        return 1

    print(f"skins.py: {len(olds)} skins, {len(style_keys)} style keys, {len(glyph_keys)} glyph keys")

    if mended:
        keys = sorted({key for _, key, _ in mended})

        print(f"skins.py: {len(mended)} lookups in {len({name for name, _, _ in mended})} skins of {len(keys)} twa. keys"
              f" now fall back as their talcite. twins do: {', '.join(keys)}")

    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
