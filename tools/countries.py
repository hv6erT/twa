#!/usr/bin/env python3
"""Makes tables/countries.json: the countries of ISO 3166-1 with their names in twa's languages.

The codes come from iso-codes (iso_3166-1.json, LGPL-2.1+), the names in Polish and English from
the Unicode CLDR as Babel carries it (Unicode licence); a country CLDR does not name takes the name
of iso-codes. MusicBrainz gives releases a few codes beyond ISO 3166-1 (the world, Europe) and
those of countries that are no more; their names are written here by hand.

    python3 tools/countries.py [iso_3166-1.json]

writes tables/countries.json, one country to a line, in the order of their codes.
"""

import json
import pathlib
import sys

from babel import Locale

HERE = pathlib.Path(__file__).resolve().parent.parent / "tables" / "countries.json"
SOURCE = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "/usr/share/iso-codes/json/iso_3166-1.json")

# The codes of MusicBrainz beyond ISO 3166-1 and of former countries: Polish, English.
BEYOND = {
    "XW": ("Świat", "Worldwide"),
    "XE": ("Europa", "Europe"),
    "XC": ("Czechosłowacja", "Czechoslovakia"),
    "XG": ("NRD", "East Germany"),
    "DD": ("NRD", "East Germany"),
    "XU": ("ZSRR", "Soviet Union"),
    "SU": ("ZSRR", "Soviet Union"),
    "YU": ("Jugosławia", "Yugoslavia"),
    "CS": ("Serbia i Czarnogóra", "Serbia and Montenegro"),
}


def main():
    listed = json.loads(SOURCE.read_text(encoding="utf-8"))["3166-1"]
    polish, english = Locale("pl"), Locale("en")
    made = {}

    for one in listed:
        code = one["alpha_2"]
        name = one.get("common_name", one["name"])
        made[code] = {"code": code, "pl": polish.territories.get(code, name), "en": english.territories.get(code, name)}

    for code, (pl, en) in BEYOND.items():
        made.setdefault(code, {"code": code, "pl": pl, "en": en})

    lines = ["{", '  "from": "iso-codes (ISO 3166-1) and the Unicode CLDR through Babel, the codes of MusicBrainz beyond them by hand; made by tools/countries.py",', '  "countries": [']
    lines.append(",\n".join("    " + json.dumps(made[code], ensure_ascii=False) for code in sorted(made)))
    lines.append("  ]")
    lines.append("}")
    HERE.write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
