# V7 Player Lite and V7 Player Premium

Version 1.0.0 (PS4 `APP_VER` 01.00). There is one codebase, and the edition is chosen when the package is built
(`-DV7_EDITION=lite|premium`, `src/app/edition.h`). Neither edition has a licence key, an account, online activation
or any other check. Both editions are the same program. Lite runs the four Premium features Off and does not show their controls.

## Feature matrix

| Area | Lite (free, GitHub) | Premium (Patreon) |
|---|---|---|
| Sources: Xtream Codes, M3U / M3U8, Stalker / MAG, Jellyfin / Emby, Stremio add-ons, My Playlists | yes | yes |
| Live TV with in-player navigation, EPG / XMLTV, Search, Favorites, Continue Watching | yes | yes |
| Local Media (USB drives), downloads (offline playback) | yes | yes |
| Hardware H.264 decoding (validated adapter), decoder depth proven per console and firmware | yes | yes |
| HDR10 / HLG / wide-gamut colour mapping on the graphics processor (v7colour) | yes | yes |
| Deinterlacing, aspect / crop / zoom, source choice (cache marks, console-measured fit) | yes | yes |
| Subtitles: text, ASS, picture subtitles (Blu-ray / DVB / DVD), Windows code pages, style presets, add-on subtitles | yes | yes |
| NG25: the subtitle check after playback (stored-elsewhere text rescued), subtitles from a USB drive | yes | yes |
| Audio: track choice, surround down-mix without clipping, audio delay | yes | yes |
| Themes (10 accents), V7 interface, English / Turkish | yes | yes |
| Stability: crash guards, build-scoped logs, Export diagnostics, durable USB export | yes | yes |
| **Motion smoothing** (60 FPS / Match screen, GPU motion interpolation) | - | yes |
| **Picture Restoration** (GPU restoration and the processing chain it opens) | - | yes |
| **Dialogue enhancement** | - | yes |
| **Night mode** (dynamic range compression) | - | yes |
| Advanced Upscaling | deferred (neither) | deferred (neither) |

With Premium's four features Off, Lite plays through exactly the same engine path as Premium. This is the
configuration that the console Validation measured as the baseline (NG20-FIX2 onwards: "Off").

### What Lite shows instead

- **Settings > Video:** one information row, "Motion and picture", that says what Premium adds and that everything else is the same.
- **Settings > Audio and subtitles:** no Dialogue enhancement or Night mode rows.
- **Player options:** no "Picture" (enhancement) group. The Audio group has only the tracks and Audio delay.
- **Technical details:** no picture-processing or motion-smoothing lines.
- **About:** "Version 1.0.0 Lite". The first-run screen shows "LITE · <tagline>". Premium shows "PREMIUM".
- **Validation suite** (engineering builds only): any step that needs a Premium feature ends as "Unsupported: not in this edition (Lite)".

## Package identity, side by side, upgrades

| | Lite | Premium | Engineering checkpoint (NG25) |
|---|---|---|---|
| Title ID | IPTV00002 | IPTV00003 | IPTV00002 |
| Content ID | IV0001-IPTV00002_00-IPTV000020002000 | IV0001-IPTV00003_00-IPTV000030002000 | as Lite |
| Home screen title | V7 Player Lite | V7 Player Premium | V7 Player NG25-<id> |
| APP_VER | 01.00 | 01.00 | 00.94 |
| Icon | `assets/icon0.png` (V7 White) | `assets/icon0-premium.png` (champagne gold, gold rule) | V7 White |
| Build identity (About, logs, crash guards) | `R100-<inputs>-lite` | `R100-<inputs>-premium` | `NG25-<inputs>` |

- **Lite upgrades every earlier V7 package:** v0.4.0 (00.40), v0.5.0 (00.50) and every NG checkpoint up to NG25
  (00.94). They all use IPTV00002, and a console accepts the higher APP_VER. Installing Lite therefore replaces an
  installed checkpoint.
- **Premium is a separate title, so it installs beside Lite.** Both can stay installed. Only one runs at a time.
- **Shared data.** Both editions keep their data in `/data/PS4IPTV/`: profiles, settings, favorites, history,
  downloads, the subtitle-check records and logs. A viewer who moves from Lite to Premium finds everything in place.
  `/data` is outside the application install, so deleting one application does not delete the data. This is
  expected, not yet hardware-verified: the console procedure checks it.
- **Settings are never rewritten by an edition.** Lite reads a Premium choice from `settings.json` and runs it Off
  (`edition::effective`). It saves its own changes without touching the Premium values. The host test
  `edition_settings_survive_a_lite_run` checks this.
- **Crash guards.** Each edition has its own build identity, so a guard record that one edition wrote never disables
  anything in the other.

## Building

- `scripts/build-v7-release.sh <new dir> <FFmpeg prefix> [lite|premium|both]` builds both consumer packages.
  - It uses the same NG engine as the console-validated checkpoints: FFmpeg with the V7 filters and the PS4
    decoder, libmpv NG23, HWDEC and HWDEC_VALIDATED.
  - Packages are built with `PS4IPTV_ENGINEERING=OFF`: no Validation suite, no test clips, no verbose log lines.
  - Every package is checked by `tests/v7-ng25/verify_release.py`: PkgTool integrity, the payload byte for byte,
    TITLE / TITLE_ID / CONTENT_ID / APP_VER, the icon, LICENSE / NOTICE / SOURCE present, no test clips, the
    executable's edition tag and build identity, the engine's parts, and no Validation suite.
- `scripts/build-v7-ng3-recovery.sh <new dir> <FFmpeg prefix> NG25` builds the engineering checkpoint: Premium's
  features under IPTV00002, with Validation and its media.
- `scripts/make-source-bundle.sh <new dir> --fetch` builds the Corresponding Source archive (see LICENSING.md).

The compile flags of the release engine match the NG24 checkpoint's, apart from `PS4IPTV_ENGINEERING`,
`PS4IPTV_CONSOLE_TEST` and `V7_EDITION_PREMIUM`. The linked system modules are identical to NG24's.
