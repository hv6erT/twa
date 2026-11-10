# Skins: origin and licence

Most skins in this directory are translations of the skins shipped with
GNU Midnight Commander (https://midnight-commander.org) from its `.ini`
format to the JSON format read by twa. The colours, line sets and role
assignments come from those files, so these translations remain covered by
the licence of Midnight Commander: the GNU General Public License,
version 3 or (at your option) any later version. The full text is in
`COPYING` next to this file.

Copyright of the original skins belongs to the Free Software Foundation, Inc.
and the Midnight Commander contributors. Authors named in the original files:

| twa skin | Midnight Commander original | Author named in the original |
|---|---|---|
| `midnight` | `default.ini` | — |
| `dark`, `darkfar`, `double-lines` | `dark.ini`, `darkfar.ini`, `double-lines.ini` | — |
| `featured`, `featured-plus` | `featured.ini`, `featured-plus.ini` | — |
| `gotar` | `gotar.ini` | — |
| `gray-green-purple`, `gray-orange-blue` | `gray-green-purple256.ini`, `gray-orange-blue256.ini` | — |
| `julia`, `juliaroot` | `julia256.ini`, `julia256root.ini` | — |
| `mc46` | `mc46.ini` | — |
| `modar`, `modar-thin`, `modarroot`, `modarroot-thin` | `modarin256*.ini` | Oliver Lange |
| `nicedark` | `nicedark.ini` | — |
| `sand` | `sand256.ini` | — |
| `seasons-autumn`, `seasons-spring`, `seasons-summer`, `seasons-winter` | `seasons-*16M.ini` | — |
| `xoria`, `xoria-thin`, `xoriaroot-thin` | `xoria256*.ini` | Alexander Glyzov, after the Vim Xoria256 scheme by Dmitriy Zotikov |
| `yadt` | `yadt256.ini` | based on `modarin256` by Oliver Lange |

The skins are data files read at run time. They are distributed alongside
twa, not linked into it, so their licence does not extend to the program.

`twilight-dark`, `tokyo-night` and `mashdark` do not come from Midnight
Commander; they are part of twa and share its licence.

`next/` holds the same skins, `mono` included, converted by
`scripts/skins.py` into the style sheets of tal that twa is moving to. Each
converted skin carries the licence of the skin it was converted from.
