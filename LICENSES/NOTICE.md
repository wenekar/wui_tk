# Third-party notices

The `wui_tk` repository bundles or references the third-party components listed below. Each component keeps its own license terms.

## yasl

`subprojects/yasl/` provides optional desktop windows, surfaces, and input events when built with the YASL host adapter.

- License: MIT License
- Text: `LICENSES/yasl-MIT.txt` and `subprojects/yasl/LICENSE`

## Unicode Character Database tables

`src/base/unicode/unicode_data.inc` contains East Asian Width and grapheme cluster break range tables generated from Unicode Character Database 18.0.0 data.

- Copyright: Copyright 2004-2023 Unicode, Inc.
- License: Unicode License V3
- Text: `LICENSES/Unicode-3.0.txt`

## Built-in 5x7 fallback bitmap font

`src/font/font5x7.h` contains a 5x7 dot-matrix glyph table for the 95 printable ASCII characters (`U+0020` to `U+007E`) used when no TrueType or OpenType face is registered.

- Provenance: Public-domain 5x7 character generator table adapted from `wsap-framework`
- Conditions: No copyright notice and no restrictions on use

## accesskit-c (optional subproject wrap)

`subprojects/accesskit-c.wrap` and `subprojects/packagefiles/accesskit-c/` define an optional Meson wrap for AccessKit C bindings when `accessibility` is enabled.

- License: MIT OR Apache-2.0 (`LICENSES/accesskit-c-MIT.txt` and `LICENSES/accesskit-c-APACHE-2.0.txt`)
- Chromium subset (`LICENSE.chromium`): BSD-3-Clause (`LICENSES/accesskit-c-BSD-3-Clause-chromium.txt`)
- Build scripts: LGPL-2.1 (`LICENSES/accesskit-c-LGPL-2.1.txt`)

## SIL Open Font License 1.1

`LICENSES/OFL-1.1.txt` provides the SIL Open Font License 1.1 text for bundled font subsets such as `src/font/backends/freetype/cards_font.inc` (Adwaita Mono subset).
