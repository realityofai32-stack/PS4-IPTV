# V7 Player 1.0.0 user guide

The details behind the [README](../README.md). For what changed in this release and how it was tested, see the
[1.0.0 release notes](releases/v1.0.0.md).

- [Lite and Premium](#lite-and-premium)
- [Installing and updating](#installing-and-updating)
- [Sources](#sources), [Live TV](#live-tv-in-the-player), [Jellyfin / Emby and Stremio](#jellyfin--emby-and-stremio),
  [Playback](#playback), [Stalker / MAG](#stalker--mag-portals-experimental), [Local Media](#local-media)
- [Controls](#controls)
- [Compatibility](#compatibility) and [known limitations](#known-limitations)
- [Support](#support), [building from source](#building-from-source), [license](#license)

## Lite and Premium

| | **V7 Player Lite** | **V7 Player Premium** |
|---|---|---|
| Where | [GitHub Releases](https://github.com/realityofai32-stack/PS4-IPTV-STREMIO/releases/latest) | [Patreon](https://www.patreon.com/V7Player/posts/v7-player-178023646), one-time purchase |
| Every source, Live TV, movies, series, Stremio, torrents, downloads, Local Media | ✓ | ✓ |
| Hardware decoding, HDR tone mapping, subtitles, surround down-mix | ✓ | ✓ |
| **Motion Smoothing** (50 / 60 FPS motion interpolation on the graphics processor) | – | ✓ |
| **Picture Restoration** (smooths banding and blocky compression artefacts in flat areas, on the graphics processor) | – | ✓ |
| **Dialogue Enhancement** | – | ✓ |
| **Night Mode** (quieter loud scenes, clearer quiet ones) | – | ✓ |
| Title ID | `IPTV00002` | `IPTV00003` |

Both editions are the same program and are free software under the GNU GPL. Premium is a separate application, so
it installs beside Lite, and both use the same data folder (`/data/PS4IPTV/`): moving to Premium keeps your sources
and settings. There is no licence key, account or online activation. Buying Premium gets you the ready-to-install
package and supports the project's development; its complete source code is public like Lite's. Premium includes
every Premium 1.x update. More on how the editions are built: [EDITIONS.md](ng25/EDITIONS.md).

## Installing and updating

You need a PS4 that can install homebrew packages (for example with GoldHEN) and a USB drive formatted exFAT or FAT32.

1. Download `V7-Player-Lite-1.0.0.pkg` from
   [Releases](https://github.com/realityofai32-stack/PS4-IPTV-STREMIO/releases/latest). Check it against
   `SHA256SUMS` if you like.
2. Copy it to the USB drive and install it with your homebrew package installer.
3. Start **V7 Player Lite** and choose **Add Source**, or **Local Media** to play files on the console.

**Updating** from V7 IPTV / V7 Player v0.4.0 or v0.5.0: install the new package over the old one. Your sources,
settings, favorites, history, Continue Watching, playlists and downloads are kept.

**Premium:** install `V7-Player-Premium-1.0.0.pkg` from Patreon the same way. It appears as a second application,
**V7 Player Premium**, and finds the sources and settings you already have. You can keep or delete Lite.

The application stores its data in `/data/PS4IPTV/`. Source details stay on the console.

## Sources

| | Xtream Codes | M3U / M3U8 | Stalker / MAG (experimental) | Jellyfin / Emby | Stremio add-ons |
|---|---|---|---|---|---|
| Live TV | ✓ | ✓ | ✓ | – | – |
| Programme guide | short EPG | XMLTV (`url-tvg`) | short EPG | – | – |
| Movies / Series | ✓ | – | ✓ (when the portal offers them) | ✓ | ✓ (HTTP(S) streams and torrents) |
| Offline downloads | ✓ | – | – | – | ✓ (torrents) |

Multiple sources can be added; the source chip on Home switches between them, and each keeps its own favorites,
history and progress. M3U / M3U8 entries are always treated as live channels. *Live TV › OPTIONS › My Playlists*
keeps your own playlists; they appear as groups in Live TV.

## Live TV in the player

While a channel plays, **←** opens the channel list of the current group, **←** again the group list, and **→** the
programme guide. **↑ ↓** switch channels; the picture keeps playing behind the lists.

## Jellyfin / Emby and Stremio

*Add Source › Jellyfin / Emby* takes the server address (with its port), user name and password. Files play as they
are (direct play, no server transcoding); resume positions and progress are shared with the server.

*Add Source › Stremio* signs in to your Stremio account: scan the code on the screen with your phone and sign in
there, with nothing to type on the console (e-mail and password work too). Your account's add-ons, library and
Continue Watching come with you, and what you watch on the console is saved to your account. Without an account, V7
Player starts with Cinemeta and OpenSubtitles, and you can add add-ons by the address of their `manifest.json`. All
add-ons work together as one source: catalogs, details, seasons and episodes, streams, search and subtitles. HTTP(S)
streams and **torrents** play; YouTube, external-link, Usenet and archive streams do not. V7 Player does not include
or recommend any add-on ([what is supported](ng27/STREMIO-AUDIT.md), [the account](ng27fix1/STREMIO.md)).

**Choosing a stream.** Add-ons often answer with hundreds of streams, best picture first. V7 Player keeps a balanced
list of up to 60 (1080p, 4K, 720p, lower and unlabelled ones all keep a share) and orders it for this console: what it
can decode well, your audio and subtitle languages, resolution, bitrate and what played or failed before. The first
one is marked *Recommended for PS4* when the console can be expected to play it well; the best 4K stream is marked
*Best 4K option*. Notes such as *likely too heavy
for PS4*, *Dolby Vision only* or *very high bitrate* are warnings only: every stream can still be chosen, and none of
them is a promise that a stream plays. The marks come from what the add-on says about a stream, which can be wrong.

Torrents use V7 Player's own BitTorrent engine (libtorrent), so no paid service is needed; debrid add-ons work as
well. A torrent starts playing long before it is complete, can be downloaded for offline viewing, and season packs
play the right episode. Before anything is shared, V7 Player explains peer-to-peer sharing (peers see the console's IP
address) and asks for your consent. Uploading is limited and stops with playback unless you choose *Keep sharing*
(*Settings › Storage*). Only play, download and share what you have the right to.

## Playback

- HTTP and HTTPS streams (MPEG-TS, HLS and other formats FFmpeg opens); HTTPS certificates are always verified
- Exact resume positions, Continue Watching and Recently Watched
- Next Episode card with automatic season-to-season playback (*Settings › Playback*)
- Hardware H.264 decoding; HEVC, VP9, MPEG-2 and interlaced video in software; HDR10 / HLG tone-mapped to SDR;
  Display-P3 colours converted
- Multiple embedded audio and subtitle tracks; subtitle files from a USB drive; audio and subtitle delay
- Aspect Ratio, Crop / Fill, Zoom and video position
- Technical info during playback (△)

## Stalker / MAG portals (experimental)

*Add Source › Stalker / MAG Portal* takes a name, the portal address and the MAC address registered with your
provider. Portal implementations differ between providers, so compatibility is not guaranteed. Portals that require
a login and password for the box and catch-up are not supported, and portal sources cannot be downloaded. The MAC
address, tokens and device identifiers are never written to the log.

## Local Media

*Local Media* lists internal storage (`/data`) and USB drives formatted exFAT or FAT32 (the app sees them as `/usb0`
… `/usb7`). Folders come first, then the video and audio files the player can open (MKV, MP4, TS / M2TS, AVI, MOV,
WebM, MP3, FLAC…).

## Controls

| Button | Action |
|---|---|
| ✕ | Select / open / play; pause / resume in the player; Play now on the Next Episode card |
| ○ | Back; Watch credits on the Next Episode card |
| □ | Favorite; download an episode; remove a Continue Watching or Recently Watched item |
| △ | Search; technical info during playback |
| OPTIONS | Context menu / settings / playback options |
| L1 / R1 | Previous / next category, season or tab; on Home: previous / next navigation item |
| L2 / R2 | Page up / down; seek 1 minute during playback |
| D-pad ← → | Seek 10 seconds during playback; in the Live TV player: ← channel list (again: groups), → programme guide |
| D-pad ↑ ↓ | In the Live TV player: previous / next channel |

Hold a direction to move quickly through long lists. **Keyboard** (USB or Bluetooth, US or Turkish Q layout): type
into search and every text field; arrows = D-pad, Enter = ✕, Esc / Backspace = ○.

## Compatibility

| Console / system software | Status |
|---|---|
| Base PS4, system software **13.02** with GoldHEN | **Tested on a console** (the developer's), with the full validation run and everyday use |
| Base PS4, other system software | Not tested; expected to work. Hardware decoding starts at its most conservative setting and the graphics-processor colour path stays off |
| PS4 Pro | Not tested. The graphics-processor paths stay off |
| System software **13.52** | **Known issue** from v0.4.0: a close before the first screen was reported; its cause is unknown. Logs help (see Support) |

Jellyfin / Emby, Stremio add-ons and torrents were tested against local test servers and on a PC; Stremio sign-in,
account add-ons, library and progress were confirmed on the developer's console. Full details:
[release notes](releases/v1.0.0.md#supported-configurations).

## Known limitations

- **Audio is stereo PCM**: no AC-3 / DTS passthrough. **HDR is shown as SDR** (tone-mapped).
- Only progressive H.264 up to 1080p uses the hardware decoder; everything else is decoded by the processor. AV1
  cannot be played.
- **4K on a base PS4:** 4K video plays scaled to 1080p.
  - 4K HEVC films are decoded by the processor and may drop pictures, especially with Premium's video enhancements
    on: at 4K the console has little headroom left for them.
  - 4K at 50 / 60 frames a second and cinema 4K (4096 pixels wide) are beyond a base PS4.
  - For the smoothest playback, choose a 1080p version: the source list marks one as *Recommended for PS4*.
  - 4K and HDR output are not supported.
- **Stremio**: YouTube, external-link, Usenet, archive and DRM-protected streams are not supported, nor Stremio's
  "Local Files" add-on. Private torrents cannot start from a magnet link, and there is no UPnP / NAT-PMP port
  opening.
- **HTTPS** uses TLS 1.2: servers that accept only TLS 1.3 cannot be played, and streams with an untrusted, expired
  or wrong-name certificate are refused. HTTPS addresses written as an IP number (`https://203.0.113.5/…`) do not
  play; use the provider's host-name address or plain `http://`.
- **Stalker / MAG** is experimental; **M3U / M3U8** sources are Live TV only. No recording, catch-up or timeshift.
- **Discs**: commercial encrypted Blu-ray is not supported.
- Thai, Indic scripts, emoji and some CJK characters show boxes. Arabic and Hebrew use basic right-to-left
  reordering, not full shaping.

## Support

- **Bugs:** open an [issue](https://github.com/realityofai32-stack/PS4-IPTV-STREMIO/issues/new/choose) with the
  bug report form. Attach the diagnostics ZIP from
  *Settings › Advanced › Export diagnostics*: it holds this version's logs, with passwords, stream addresses, server
  names and account details removed. Never post your passwords, MAC address or playlist links.
- **Security problems:** see [SECURITY.md](../SECURITY.md); please do not open a public issue.
- **Premium:** questions about a purchase go through Patreon messages.

## Building from source

Build and verification scripts are in `scripts/`, with PS4 toolchain files in `cmake/`. Each release publishes its
complete corresponding source next to the package (`V7-Player-1.0.0-source.tar.xz`): this repository, pPlay, the
source archive of every linked library and the build recipes. Library versions, the security fixes applied to them
and what remains open: [docs/release-1.0.0/DEPENDENCY-SECURITY.md](release-1.0.0/DEPENDENCY-SECURITY.md).
Step-by-step build instructions for both editions: [BUILDING.md](ng25/BUILDING.md).

## License

V7 Player is free software. Its own code is under the **GNU General Public License v3.0 or later**; a few included
parts are GPL-3.0-only, so the released packages (Lite and Premium) as a whole are under the GNU GPL version 3. See
[LICENSE](../LICENSE) and [NOTICE](../NOTICE) for license and third-party attribution details.

See [CONTRIBUTING.md](../CONTRIBUTING.md) for contributions.

PlayStation, PS4 and DualShock are trademarks of Sony Interactive Entertainment Inc. This project is not affiliated
with or endorsed by Sony.
