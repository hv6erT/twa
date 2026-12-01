#!/usr/bin/env python3
"""Makes tables/languages.json: the languages of ISO 639-2 with their names in twa's languages.

The codes come from iso-codes (iso_639-2.json, LGPL-2.1+: the terminology code, the bibliographic
one where it differs and the code of ISO 639-1); the names in Polish and English from the Unicode
CLDR as Babel carries it (Unicode licence), by the two-letter code or else the three-letter one;
a language CLDR does not name in a language takes the English name of iso-codes. The codes kept
for local use (qaa–qtz) are left out.

    python3 tools/languages.py [iso_639-2.json]

writes tables/languages.json, one language to a line.
"""

import json
import pathlib
import sys

from babel import Locale

HERE = pathlib.Path(__file__).resolve().parent.parent / "tables" / "languages.json"
SOURCE = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "/usr/share/iso-codes/json/iso_639-2.json")


def name_in(locale, two, three, fallback):
    """The name of the language in `locale` by its code of two letters or of three, else `fallback`."""
    for code in (two, three):
        if code and code in locale.languages:
            return locale.languages[code]
    return fallback


def main():
    listed = json.loads(SOURCE.read_text(encoding="utf-8"))["639-2"]
    polish, english = Locale("pl"), Locale("en")
    made = []

    for one in listed:
        terminology = one["alpha_3"]
        if "qaa" <= terminology <= "qtz":
            continue
        two = one.get("alpha_2", "")
        name = one["name"].split(";")[0].strip()
        made.append({
            "code": one.get("bibliographic", terminology),
            "terminology": terminology,
            "two": two,
            "pl": name_in(polish, two, terminology, name),
            "en": name_in(english, two, terminology, name),
        })

    lines = ["{", '  "from": "iso-codes (ISO 639-2) and the Unicode CLDR through Babel; made by tools/languages.py",', '  "languages": [']
    lines.append(",\n".join("    " + json.dumps(one, ensure_ascii=False) for one in made))
    lines.append("  ]")
    lines.append("}")
    HERE.write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
