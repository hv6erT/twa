# Notices

twa (Twilight Archivist) is Copyright © 2026 hv6erT and is free software: you
can redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation, either version 3 of the
License, or (at your option) any later version. It is distributed WITHOUT ANY
WARRANTY; see `LICENSE` next to this file for the full text.

The twa executable also contains code from the projects below. Each is used
under its own licence; the licence texts are installed next to this file.

| Component | Used for | Licence | Text |
|---|---|---|---|
| talcite, (c) 2026 hv6erT | the terminal user interface, files, network and the rest of the program's base | MIT | `talcite/LICENSE` |
| talcite-adapters, (c) 2026 hv6erT | connecting talcite to the libraries below and to the system's TLS | MIT | `talcite-adapters/LICENSE` |
| pugixml 1.16, (c) 2006-2026 Arseny Kapoulkine | reading and writing NFO files | MIT | `pugixml/LICENSE.md` |
| nlohmann/json, (c) 2013-2025 Niels Lohmann | JSON settings, skins and metadata answers | MIT | `nlohmann/LICENSE.MIT` |
| miniz 3.0.2, (c) 2013-2014 RAD Game Tools and Valve Software, (c) 2010-2014 Rich Geldreich and Tenacious Software LLC | unpacking the gzip of the IMDb data sets | MIT | `miniz/LICENSE` |
| stb_image, (c) 2017 Sean Barrett | decoding posters and pictures in the viewer | MIT or public domain, at your choice | at the end of `stb_image.h` in the source |
| Tables from the Unicode Character Database, (c) 1991-2023 Unicode, Inc. | character widths and clusters (talcite), name normalization and case folding | Unicode License v3 | `unicode/LICENSE-UNICODE` |

On Linux and FreeBSD twa uses the OpenSSL library installed with the system
(Apache License 2.0) for HTTPS; it is linked dynamically and not shipped with
twa. On Windows HTTPS goes through Schannel, part of the system. On macOS, which
has no OpenSSL for programs, OpenSSL 3.5 is built into the twa executable; its
licence text is installed as `openssl/LICENSE.txt`.

Skins translated from GNU Midnight Commander are distributed under the GNU
General Public License version 3 or later; see `skins/LICENSE.md` and
`skins/COPYING` in the data directory.

Metadata sources:

- This product uses the TMDB API but is not endorsed or certified by TMDB.
  The TMDB logo in `images/tmdb.png` is used under the TMDB terms of use.
- Series data from TVmaze (https://www.tvmaze.com) is licensed under CC BY-SA.
- Information courtesy of IMDb (https://www.imdb.com). Used with permission.
  twa downloads the IMDb data sets (https://datasets.imdbws.com) only when
  asked to in Options → Metadata, separately for each user, for personal and
  non-commercial use, and keeps them on that computer; it does not pass them on.
- Film and series data from Wikidata (https://www.wikidata.org) is available under CC0.
