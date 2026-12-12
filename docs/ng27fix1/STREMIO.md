# NG27-FIX1 — Stremio in V7 Player: the account, one unified source, every kind of add-on

Status words: **PC** means host and integration tests and the UI preview on the PC, against a local stand-in of
the Stremio services. **Live** means a request to the real Stremio services from the PC, with no account (only
answers that need no sign-in). **Nothing in this document has run on a console**; `CONSOLE-TEST.md` Part C does
that, with your own Stremio account.

NG27's protocol audit (`docs/ng27/STREMIO-AUDIT.md`) still describes streams, subtitles, source choice, errors and
limits. This document covers what NG27-FIX1 changes: the account, the single Stremio source, and the add-on kinds
NG27 refused.

## 1. What the console test found, and why the PC tests had missed it

- **Cinemeta was refused.** In NG27, every add-on was its own source, and a source had to offer catalogs together
  with streams (or be subtitles-only). Cinemeta (catalogs and details only) was turned away with "This add-on offers
  no streams" (console log, `log.prev.txt` at 443.761 s). That message is wrong for the most common add-on of all:
  in Stremio, add-ons work together, one gives the titles and others give the streams.
- **Why it escaped.** The PC tests' mock add-ons all offered streams. The rule matched what the tests used, not what
  real collections look like. The console Validation tests the player, not add-ons. **Fixed and covered:** a
  Cinemeta-like stand-in (`/addonmeta`: catalogs with `skip`, details, no streams) is now part of the integration
  tests, and the tests assert that such an add-on is accepted and paired with stream add-ons.
- **Two empty log fields.** The NG27 log read "testing connection to " (no name) and ended in an empty "()". The
  first came from the server-and-password edit screen, which NG27 also used for add-ons, whose address is kept
  elsewhere. NG27-FIX1 no longer shows add-ons that screen: the Stremio source opens its own manager. The "()" is now
  left out when there is no detail.
- **No convenient sign-in.** Every add-on address had to be typed with the controller. Configured add-ons
  (debrid, for example) have long private addresses.

## 2. Architecture (as Stremio itself does it)

Researched from stremio-core (the official client library) and checked live against the services:

| Service | Use in V7 | Checked |
|---|---|---|
| `POST https://api.strem.io/api/login` | e-mail sign-in → `authKey` | live: an unknown address answers `{"error":{"code":2,"message":"User not found","wrongEmail":true}}`; a wrong password `{"error":{"code":3,"message":"Wrong passphrase","wrongPass":true}}` |
| `.../getUser`, `.../logout` | account name, sign-out | live: for an invalid key, getUser answers code 1 "Session does not exist"; logout answers code 40 with the same message (sign-out does not depend on the answer) |
| `.../addonCollectionGet` | the account's add-ons (manifest, `transportUrl`, flags) | live: code 1 for an invalid key |
| `.../datastoreGet`, `.../datastorePut` (collection `libraryItem`) | library, favorites, Continue Watching, progress | live: code 1 for an invalid key |
| `GET https://link.stremio.com/api/v2/create?type=Create`, `.../read?type=Read&code=` | sign-in by phone: a code and a link; read answers 101 until the phone signs in, then the `authKey` | live: create answers a code and link; read answers 101 |

All of them answer over TLS 1.2, the console's limit (checked from the PC). V7 uses only these official endpoints:
nothing is scraped, and no password is stored.

**One Stremio source.** The account (or, without an account, the add-ons added on the console) is **one** source in
V7, "Stremio". Its add-ons work together as one collection, as in stremio-core:
- catalogs come from every add-on that has them (with their extras: `skip` paging, `search`);
- details come from the first add-on that answers for the type and id prefix (for example Cinemeta for `tt…`);
- streams are asked from every stream add-on that fits the type and id prefix, all at once;
- subtitles are asked from every subtitle add-on.

An add-on is no longer refused for lacking a resource. The source opens when at least one add-on offers catalogs,
search, details or streams. Messages say exactly what is missing: "no add-ons", "none of your add-ons lists movies
or series", or "unreachable".

**Migration.** NG27's per-add-on sources are joined at the first start into that one source. The first one's id is
kept (its history and downloads stay attached), and the active source stays active (`stremio_account_it_migration`,
screenshots 12–14).

## 3. Signing in (screenshots 01–05)

- **With your phone (recommended, nothing to type).** The console shows a QR code and a short code. The QR code is
  drawn on the console itself (nayuki qrcodegen, MIT; no image service). Scanning it opens `link.stremio.com/<code>`;
  you sign in there, and the console signs in by itself. It asks every 3 s (6 s after an error), and the code is
  renewed after 10 minutes. Triangle asks for a new code; Back cancels.
- **With e-mail.** V7's own keyboard (the PS4 system keyboard is not used). Wrong address and wrong password get their
  own messages. Both answers were seen live: code 2 / `wrongEmail`, and code 3 / `wrongPass` (the latter once, by
  accident: a made-up test address turned out to be registered; it was not tried again). V7 reads the flag and the
  code.
- **Without an account.** Cinemeta and OpenSubtitles v3 are added, and you can add more add-ons by address.
- **Session.** The `authKey` is kept in the profile's password field in `/data/PS4IPTV/profiles.json`, as V7 has
  always kept IPTV passwords. That file is in the app's private data, but it is **not encrypted**; the password
  itself is never stored. The e-mail is
  shown in Profiles and in the manager. When the key stops working (code 1: you signed out elsewhere), V7 says so
  ("Your Stremio session has ended…"), signs out locally, and keeps everything that was saved.
- **Sign out** (Stremio manager → Account): `logout` is sent, the key and the e-mail are removed, and the account's
  add-ons and library leave the console. Add-ons added on the console stay.

## 4. Sync

On every connection: pending changes go out first, then `getUser`, `addonCollectionGet` and `datastoreGet`. If sync
fails (offline, a timeout), V7 opens with what it saved last and says so ("Stremio could not be synced: … Your saved
add-ons and library are used").

| What | Direction | How |
|---|---|---|
| Add-ons | account → console | the account's collection, in its order; an add-on can be turned off on the console only; add-ons added on the console are kept beside them |
| Library | both | a Library category at the top of Movies and Series (`ItemCatalog::shareCategory`); adding or removing a favorite on the console adds it to or removes it from the Stremio library (local-only favorites stay local) |
| Continue Watching | account → console | titles with a position in the account appear in V7's Continue Watching, with their position |
| Progress | console → account | stremio-core's rules: while playing every 180 s, on pause, seek, stop and finish; watched after 70 %; at the end of an episode the next one is set (`video_id`), so Stremio on the phone continues where the console stopped |
| Conflicts | | the newer `_mtime` wins; changes made during a push are sent after it, never lost (found and fixed with the integration test) |

## 5. Add-on kinds (all accepted; screenshots 08–11)

| Kind | Example | In V7 |
|---|---|---|
| Catalogs and details, no streams | Cinemeta | titles, details, seasons and episodes; streams come from the other add-ons |
| Streams only | Torrentio, debrid add-ons | streams for the titles of the other add-ons (http, https and torrents: TORRENT-ENGINE.md) |
| Details only | | used for its id prefix |
| Subtitles only | OpenSubtitles v3 | subtitles while a title plays, Turkish first when the app or the subtitle language is Turkish |
| Catalogs, details and streams | Public Domain Movies, Internet Archive (V7's own) | everything at once |
| Local-only | Stremio's "Local Files" (127.0.0.1:11470) | shown as "Not usable" (it needs the Stremio desktop app on the same machine) |
| Needs configuration | `configurationRequired` | refused with "configure it first", as in NG27 |

**Management.**
- Account add-ons: "From your account". They can be turned on and off on the console; removing them or changing
  their settings is done in the Stremio app, and the console follows at the next sync.
- Console add-ons: "Added on this console". Added by address (a few characters: V7 completes `https://`, `stremio://`
  and `/manifest.json`), turned on and off, removed with Triangle.
- The add-on details show only the server (host:port), never the path: a configured add-on's path can hold a debrid
  key.

**Many add-ons together.** Up to 12 at once, as in NG27. One that fails is left out and the others go on. Search runs
across every catalog that searches; titles listed twice appear once. Seasons, episodes and the next episode come from
the details add-on. Source choice, debrid, and Turkish audio and subtitles work as described in
`docs/ng27/STREMIO-AUDIT.md` §3–5.

## 6. Privacy

- Never in logs, diagnostics, source archives or published files: the `authKey`, the e-mail, the password, add-on
  addresses (`transportUrl` with its configuration). Each is registered with the log redactor (`redact::addSecret`,
  `redact::addUrl`). The account file (`/data/PS4IPTV/stremio/<id>.json`) is not part of a diagnostics export.
- The integration test reads the whole log after sign-ins, sync, progress pushes and sign-out, and fails if a key,
  the e-mail, the password or an API address is in it (`tests/host/stremio_account_it.cpp`).
- The address overrides used by the PC tests (`V7_STREMIO_API`, `V7_STREMIO_LINK`) do not exist in console builds.

## 7. Tests (PC)

- `tests/host/test_stremio_account.cpp`: the API's answers, the link flow, library rules (progress, seek, watched,
  next episode), the QR encoder (a 29-character link → version 3, 29 modules), the Library category.
- `tests/host/stremio_account_it.cpp` against `scripts/download-test-server.py`'s stand-in (a synthetic account
  `viewer@example.invalid`; no real account):
  - sign-in by e-mail (right, wrong address, wrong password) and by phone,
  - sync, add-on facts, the source opening with a catalog-only add-on, the Library category, paging,
  - resolve, subtitles, search,
  - progress pushes (two changes in a row), favorites,
  - an outage, signing in again, an expired session, sign-out,
  - the log check, migration.
- Results after the last change: host suites 576 800 checks, 0 failures; download integration 62 + 19 + 43 + 210 +
  191 checks, 0 failures.
- UI preview (the real interface on the PC, `tests/ui-preview/session.sh account`): screenshots 01–14 in
  `docs/ng27fix1/screens/`. The phone was simulated by approving the code at the stand-in after 8 s.

## 8. Not verified, and why

- **A real account.** Signing in, sync and progress were tested against the stand-in, which follows the documented
  answers. The real services were only asked questions that need no account. CONSOLE-TEST.md Part C uses your
  account.
- **Scanning the QR code with a phone.** The PC test checks the encoder (version, size, the link inside). An
  independent decode on the PC was not possible: installing a decoder was blocked in this environment. The console
  procedure scans it with a real phone.
- No specific third-party add-on is claimed to work beyond the protocol; debrid add-ons return https streams and
  play like any other.
