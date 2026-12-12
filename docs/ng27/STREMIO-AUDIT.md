# NG27: Stremio add-on protocol audit

Compared against the Stremio add-on protocol as the official SDK documents it (stremio-addon-sdk `docs/api/`:
manifest, catalog, meta, stream, subtitles, addon_catalog, and `docs/protocol.md`) and stremio-core's model (the
user's add-ons work together as one collection). Status words: **PC** means host and integration tests plus the UI
preview on the PC. Nothing in this document has run on a console.

V7 Player is **not** a Stremio client and does not claim to play everything an add-on can return. Below is exactly
what it does with each part of the protocol.

**NG27-FIX1 update:** add-ons now form one Stremio source, which can be signed in to a Stremio account (add-on,
library and progress sync). Add-ons without streams (Cinemeta) are accepted. Section 1 below is updated accordingly;
the account itself is described in `docs/ng27fix1/STREMIO.md`.

## 1. Add-on management

| Protocol part | V7 behaviour | Evidence |
|---|---|---|
| Install from a manifest address | Stremio manager → Add an add-on by its address (NG27: Sources → Add → Stremio add-on): an `https://…/manifest.json` address, a `stremio://` install link (becomes https), a missing `/manifest.json` is added | `test_stremio` (manifestUrl), PC |
| Configurable add-ons (`behaviorHints.configurable`, `/configure`) | V7 has no web browser to show a configure page. The add-on is configured in a browser elsewhere; the address it gives (`<base>/<config>/manifest.json`) is entered in V7. **NG27:** an address that ends in `/configure` (copied from the browser's address bar) now opens the manifest beside it | `test_stremio` (by-design change, documented in the test) |
| `configurationRequired` | Refused at install with a clear message ("configure it first") | `test_stremio` |
| Configuration secrets in the address | Never logged or shown: only host and file name; long path parts are registered as secrets for redaction | `test_addons`, redaction tests |
| Management | **NG27-FIX1:** one Stremio source; its manager (Profiles → Stremio → Square) lists the account's add-ons in the account's order ("From your account": on/off here, removed or configured in the Stremio app) and those added on the console ("Added on this console": on/off, removed with Triangle). NG27's per-add-on sources are merged into it at the first start. Removing an add-on removes its saved address; completed downloads stay playable | `stremio_account_it`, UI preview |
| Several add-ons together | Up to 12 add-ons of the collection used at once (stremio-core model); an add-on unreachable 3 times is left out until restart; one failing add-on never hides the others | `stremio_it_collection` |
| `addon_catalog` resource (lists of add-ons) | **Not supported.** Add-ons are added by address | — |

## 2. Resources

| Resource | V7 behaviour | Evidence |
|---|---|---|
| `manifest` | `id`, `version`, `name`, `types`, `idPrefixes`, `resources` (short and object forms, per-resource `types`/`idPrefixes`), `catalogs`, `behaviorHints`. Answer limited to 16 MiB; timeout 15–20 s | `test_stremio`, download-it |
| `catalog` | `movie` and `series` catalogs; `skip` paging (up to the app's item limit); `search` (`extra`, `extraSupported`, `extraRequired`, `isRequired`) | `test_stremio`, `stremio_it` |
| catalog `genre` and other extras | **Not offered.** A catalog that *requires* a value other than `search` lists nothing by itself and is skipped; an optional `genre` is never sent | `test_stremio` |
| `meta` | Movies and series: name, description, poster, background, runtime, year, `videos` (season, episode, title, released), `behaviorHints.defaultVideoId`. The first add-on in collection order with a readable answer wins | `test_stremio`, `stremio_it` |
| `stream` | Every add-on answering `stream` for the type and id prefix is asked at once (one job each, 15 s each); answers arrive one by one with each add-on's state | `stremio_it_collection` |
| `subtitles` | Asked with `videoHash`, `videoSize` and `filename` extras when known (V7 computes the OpenSubtitles hash, including for torrents since NG27); at most 300 per answer read | `test_ng27`, `stremio_it` |
| search | Every catalog that answers a search, across the collection; titles listed twice appear once | `stremio_it` |
| Movies / series / episodes | `movie` and `series` types; episode ids `<id>:<season>:<episode>`; other types (`channel`, `tv`, `events`) are not listed | `test_stremio` |

## 3. Streams

| Stream form | V7 behaviour | Evidence |
|---|---|---|
| `url` (http / https) | Plays in V7's player (libmpv) | download-it, PC |
| `infoHash` + `fileIdx` + `sources` (`tracker:`, `dht:`) | **NG27:** plays with V7's own BitTorrent engine (TORRENT-ENGINE.md). `fileIdx` is used when given; otherwise the file is chosen by `behaviorHints.filename`, then the episode number, then the largest video | `test_torrent`, `torrent_tests`, `failure_it`, PC |
| `url` that is a `magnet:` link | **NG27:** as above | `test_ng27` |
| Same torrent from two add-ons | Joined into one option, trackers and peers merged | `test_ng27` |
| `ytId` | Not played (no YouTube scraping); counted as skipped, said clearly when it is the only kind | `failure_it` |
| `externalUrl` | Not played (no web browser); counted as skipped | `failure_it` |
| `nzbUrl`, `rarUrls`, `zipUrls`, `7zipUrls`, `tgzUrls`, `tarUrls` | Not played; counted as skipped | `test_stremio` |
| `behaviorHints.proxyHeaders.request` | Sent with the stream's requests (User-Agent and safe headers). A stream asking for a header V7 cannot send (one the player or the connection sets itself, such as `Host`, `Range` or `Connection`; control characters; more than 12 headers) is **not played** rather than played without it. Ignored for torrents (meaningless to peers) | `test_stremio`, `stremio_it` |
| `behaviorHints.notWebReady` | Played: the hint concerns browsers; V7's player plays MKV/HEVC/AC-3 itself | `test_stremio` |
| `behaviorHints.bingeGroup` | Next episode: the same bingeGroup is chosen first, then (NG27) the same torrent (season pack) | `test_ng27`, `test_addons` |
| `behaviorHints.countryWhitelist` | **NG27:** the console's country is unknown, so such a stream is never hidden. It is ranked lower (a +4 penalty) | `test_ng27` |
| `behaviorHints.filename`, `videoSize`, `videoHash` | Shown, used for the file choice and for subtitle matching | `stremio_it` |
| stream `subtitles` | Loaded with the stream | `stremio_it` |
| `name`, `title`, `description` | Quality, size, source and seeders read from them (`👤 N`, `👥 N`, `Seeders: N`) | `test_ng27`, `test_stream_quality` |

**Debrid** add-ons (Torrentio/Comet/MediaFusion with a debrid key, etc.) return https `url` streams, so they play as
before: unchanged by NG27, and no paid service is needed for torrents.

## 4. Choosing a source

Automatic order (`streamchoice::choose`):
1. The remembered choice for the title: the same `bingeGroup`, then the same torrent.
2. What the console plays best (the quality rules of NG19-NG26: a 4K Dolby Vision file listed first is passed over
   for a 1080p one the console decodes) and the preferred audio language.
3. Torrent penalty: +6, plus +4 when the seeders are unknown, +15 under 5 seeders, +3 under 20, and +30 at 0 seeders.
   So a direct link of the same quality is preferred, and a well-seeded torrent beats a poor direct link.
4. Country-limited streams: +4.

Torrents in the source list show "Torrent · N seeders", with 0 seeders marked as a problem. When a source fails
(no peers in 60 s, no data in 90 s, an HTTP error), the next one in the order is tried.

## 5. Subtitles

- Order of languages: the subtitle language picked in the player, then Settings → Subtitles language, then the audio
  language, then the app language. Turkish users therefore get Turkish first.
- In a language: a hash match first (V7 sends `videoHash`), then the most release-name tokens shared with the
  playing file (`1080p`, `web-dl`, the group), then the add-on's order. At most 2 per language and 8 in all.
- Torrents: subtitle files inside the torrent (beside the video or in `Subs/`) are downloaded first and offered as
  tracks, with the language taken from their names. The OpenSubtitles hash of the torrent video is computed from the
  stream (first and last 64 KiB; given up after 8 s, and the add-ons are then asked without it).

## 6. Errors, timeouts, cancellation

- Timeouts: manifest 15–20 s; catalog 30 s; meta 20 s; streams 15 s per add-on; search 12 s; subtitles 20 s;
  connect 10 s. 16 MiB answer limit.
- Redirects are followed one hop at a time: at most 8, never to a scheme other than http/https, never from https to
  http for a request with credentials, and requests with their own headers stay on the same host.
- Retries: GET only, at most 2, for quick temporary failures (refused, reset, DNS, 502/503/504); never after a
  timeout, a 4xx or a TLS error.
- Leaving a screen cancels its requests; a late answer for a closed screen is dropped (generation tokens).
- Messages say what failed ("The add-on did not answer", "Nobody is sharing this torrent right now", …) and never show
  the add-on's configured address.

## 7. Known limits (not claimed)

- No `addon_catalog`, no genre/filter extras, no `channel`/`tv`/`events` types.
- No YouTube, `externalUrl`, archive (rar/zip/7z/tar) or NZB streams.
- DRM-protected streams (Widevine, PlayReady, FairPlay) cannot play: the PS4 player has no DRM.
- Protocols other than http, https and BitTorrent (for example rtmp in a stream `url`, or acestream) are not played.
- Private torrents only play when their metadata is already known (see TORRENT-ENGINE.md §7).
- Add-ons whose streams need a header V7 will not send are skipped.
- Tested against the protocol, local mock add-ons and generated content only. No specific third-party add-on is
  claimed to work, and nothing here has run on a console yet.
