# Security fixes for PacBrew's FreeType 2.10.1, FriBidi 1.0.4, libass 0.14.0

Applied by scripts/build-media-libs-patched.sh. Unchanged upstream commits except where noted.

| Patch | Source | Issue |
|---|---|---|
| freetype-2.10.1-CVE-2020-15999.patch | FreeType a3bab162 "[sfnt] Fix heap buffer overflow (#59308)" | PNG glyph heap overflow (exploited in the wild) |
| freetype-2.10.1-CVE-2025-27363.patch | written for 2.10.1 (upstream: 2.13.1 ef636696 + 73720c7c, which do not apply to 2.10.1) | composite glyph subglyph count wrapping a `short` (exploited in the wild): such glyphs are refused |
| fribidi-1.0.4-CVE-2019-18397.patch | FriBidi 034c6e9a "Truncate isolate_level to FRIBIDI_BIDI_MAX_EXPLICIT_LEVEL" | stack overflow from crafted text |
| libass-0.14.0-CVE-2020-24994.patch | written for 0.14.0 (upstream 6835731c "parse_tags: don't recurse for nested \t()" relies on the later parse_tags loop and would change how a last \t animates in 0.14.0): nested \t limited to 8 levels | stack overflow from nested subtitle tags |

The ChangeLog hunk of FreeType a3bab162 is left out (it does not apply to 2.10.1 and changes only that text file).
