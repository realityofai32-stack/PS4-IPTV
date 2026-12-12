# NG27-FIX1 — Independent audit of the torrent engine (PC only)

Every result here was measured **on a PC** (Kubuntu, x86-64): V7's own engine code (`src/torrent/`), built with the
console's configuration (select reactor, portable disk I/O, explicit monotonic clock, `scripts/libtorrent-ps4/
defines.txt`) against the host build of the patched libtorrent 2.0.16. **Nothing here is verified on a PS4.** A
console procedure (kept with the development records) repeats the essential checks there.

Content used: only openly licensed films, as torrents published by the WebTorrent project for exactly this kind of
test. All three are Blender Foundation open movies under Creative Commons Attribution:

| Torrent | Info-hash (first 8) | Files | Licence |
|---|---|---|---|
| Sintel | 08ada5a7 | Sintel.mp4 (129 MB), subtitles, poster | CC BY 3.0 |
| Big Buck Bunny | dd8255ec | Big Buck Bunny.mp4 (276 MB), .en.srt, poster | CC BY 3.0 |
| Tears of Steel | 209c8226 | Tears of Steel.webm (571 MB), 8 subtitle files, poster | CC BY 3.0 |

The local tests use generated content only (`tests/torrent/test_engine.cpp`: random bytes from a seed, seeders on
127.0.0.1).

## 1. Method

1. The existing suites first, unchanged: `tests/torrent/build.sh` (engine against loopback swarms, 111 checks) and
   the libmpv player test (32 checks), plus the host suites (`test_torrent.cpp`, `test_ng27.cpp`): all passed.
2. A new probe, `tests/torrent/swarm_probe.cpp` (built and run by `tests/torrent/swarm_probe.sh`; engineering only,
   never in a package). It drives the engine like the player does, on a **real internet swarm**:
   - opens a magnet link and reports when the details and Ready arrive,
   - **plays it as mpv reads, without decoding**: a playhead at the film's average bitrate (`--seconds`, the
     film's length), a 30 s read-ahead (the demuxer cache), 1 s buffered before a frame. It plays 40 s from the
     start and 15 s after each of five jumps (60, 30, 85, 45, 72 %), counting the time to the first frame and the
     stalls,
   - reads the file's end (the container's index), lists the subtitle files inside the torrent,
   - closes, opens again from the cache, closes, clears the cache and checks that it is empty,
   - `--download`: a download the Download Manager's way (`wholeFile`, its own folder), stopped at 40 %, opened
     again, completed, discarded,
   - `--no-dht`, `--debug` (every libtorrent message, except the external-IP alert, which is never logged).
   Uploads are limited to 64 KiB/s, as in the app's lowest setting; the work folder is deleted afterwards.
3. Each finding was fixed and measured again in the same way: the same torrents, the old engine and the new one
   back to back, because a real swarm changes from minute to minute.

## 2. Findings

### 2.1 Magnet links without trackers never found a peer (fixed)

A Stremio source often gives only an info-hash. With the trackers removed from the Sintel link, the engine stayed
in "Finding peers…" for **240 s with 0 peers**, although DHT was on and its bootstrap completed in 0.2 s.

Cause (libtorrent 2.0.16 `torrent::start_announcing`, `session_impl::prioritize_dht`): a new torrent is queued for
an immediate DHT lookup only if the DHT is already running when the torrent starts. V7 starts the session at the
first `open()` and adds the torrent at once, while the DHT is still resolving its router names. The torrent then
waits for the regular timer, `dht_announce_interval` (900 s) divided by the number of torrents: **up to 15
minutes** for the first lookup. The debug log shows the DHT replying, but no lookup for the torrent's info-hash.

Fix (`engine.cpp`, `periodic`): once a second the engine checks `is_dht_running()`. When it turns true (at start, or
when DHT is turned on in Settings), every torrent in the session gets `force_dht_announce()`. libtorrent skips
private, paused and DHT-disabled torrents itself (`should_announce_dht`), so BEP 27 is kept.

After: the same link without trackers had the **details in 3.0 s and was Ready in 30 s**, and the jumps and the end
read worked (`evidence/torrent/probe-dht.txt` before, `probe-dht-fixed.txt` after).

### 2.2 Slow start and slow jumps: the background download filled every peer's queue (fixed)

On real swarms at 0.6–1.7 MB/s, a jump took **7–24 s before the first bytes arrived**, and once no data at all
within 15 s. Ready took 27–37 s. The debug log showed the reasons:

- The rest of the file downloads in the background at low priority. Every peer's request queue was full of
  background blocks, so a jump's first piece waited behind them. libtorrent re-requests a late time-critical block
  from a second peer only after the average piece time, several seconds.
- A deadline also makes a piece top priority for libtorrent's normal picker, which requests all of them in
  rarest-first order. With the full 20 s window, a jump's two urgent pieces competed with up to 32 others. Pieces at
  the far end of the window arrived before the urgent ones.
- A first attempt that narrowed the window exactly to the needed part caused another problem. At the moment that
  part was complete, nothing else was wanted, so libtorrent told its peers it was not interested. They choked it,
  and no piece arrived for 4 s afterwards.

Fix (`engine.cpp`, `stream_plan.*`):

- **Waiting window.** While the player waits (from the details until Ready, and after a jump into data that is not
  there, until it is ready), only what playback needs to go on gets deadlines: `readyBytes` (4 s of the film,
  1–24 MiB) plus two more pieces (`PlanSettings::extraPieces`). The extra pieces mean something is always wanted,
  so the connections stay interested.
- **Background held.** In the same period, the rest of the file is set to "do not download". It resumes when half
  the full window after the position is there, or after 30 s at most. Downloads (`wholeFile`) never wait.
  `Progress::backgroundHeld` reports the state.
- A jump counts as one when the reading position moves further than `readyBytes`, is not ready, and none of its
  pieces had a deadline. Normal playback never meets that condition. The earlier rule required existing deadlines,
  so a jump made after the whole window had arrived went unnoticed.

Measured with the playback simulation, before and after, the same torrents in turn (all runs reported):

| Run | Ready | Start (40 s) | First frame after the 5 jumps | Stalls after the jumps |
|---|---|---|---|---|
| Big Buck Bunny, before | 28.8 s | no stall | 11.5, 10.1, 10.9 s, then **none within 15 s** | 2 (4.4 s) |
| Big Buck Bunny, after (1st version) | 14.0 s | no stall | 3.9, 3.8, 4.7, 4.9, 4.2 s | 4 (11.6 s) |
| Big Buck Bunny, after | 25.6 s | no stall | 7.5, 0.6, 9.2, 6.8, 5.6 s | 3 (3.3 s) |
| Tears of Steel, before | 31.4 s | no stall | 7.3, 14.6 s, then **none within 15 s** | 0 |
| Tears of Steel, after | 11.2 s | 3 stalls (3.1 s) | 6.1, 4.2, 4.0, 5.0, 4.5 s | 3 (2.2 s) |
| Tears of Steel, after (again) | 34.6 s | no stall | 11.2, 7.4, 12.4 s, then **none within 15 s** | 2 (2.5 s) |

Across these runs, a jump with no frame within 15 s happened 2 times in 7 before the fix and 1 time in 19 after.
The median first frame after a jump went from about 11 s to about 5 s, and the median Ready from about 30 s to about
20 s. The variance stays high: the last run was as slow as the old engine, because the swarm itself was slow then.
The first version (ending the hold at once at readiness) stalled more after the jumps; the final version keeps the
background waiting until half the window is there. The short stalls at the start of the Tears of Steel run are what
a 1 MB/s link gives for a 0.78 MB/s film once Ready has 4 s buffered.

Earlier measurements with the direct-read probe (first bytes after a seek, before the playback simulation existed)
point the same way: `evidence/torrent/probe-bbb-seeks-*.txt`, `probe-v2..v4.txt`.

### 2.3 The debug log could contain the network's public address (fixed)

With `debug` on (tests and engineering runs only; the app never sets it), every libtorrent alert was logged,
including `external_ip_alert` (the public IP address). It is now never logged, even in debug. In normal runs the
engine logs no peer or tracker addresses (NG27 rule, still true).

## 3. Area by area

| Area | Evidence | Verdict |
|---|---|---|
| Magnet parsing (hex, base32, v2, `x.pe`, trackers) | `test_torrent.cpp` (host) | OK |
| Metadata from peers | real swarms: details in 1.8–3.0 s | OK |
| Trackers (UDP) | real swarms: 300+ seeds reported, peers within 5 s | OK |
| DHT | real swarm, no trackers | **was broken** (§2.1), fixed and measured |
| Multi-file torrents: which file | real: BBB picks the .mp4 (index 1) over the poster and .srt; ToS picks the .webm (index 8) over 8 subtitles and a poster | OK |
| Subtitle files inside the torrent | real: BBB 1, ToS 8 found and offered once complete | OK |
| Episode in a season pack | `engine_season_pack` (local), `test_ng27.cpp` (host) | OK, no real season pack tested (no openly licensed one at hand) |
| Start / buffering | real playback simulation | **slow** (§2.2), improved |
| Jumps, piece scheduling | real playback simulation, `engine_far_position_first`, `engine_background_waits_for_the_player` | **slow** (§2.2), improved |
| The file's end (MP4 index / Matroska cues) | real: last MiB in 0.10 s (asked for before Ready) | OK |
| Opening again from the cache | real: Ready in 0.01 s with 47–145 MB there | OK |
| Clearing the cache | real: 0 bytes 0.25 s after the close (closing is asynchronous) | OK |
| Downloads | real: Sintel 129.2 MB in 96 s at 1.35 MB/s, every piece SHA-1-checked by libtorrent, size exact | OK |
| Resume after an interruption | real: stopped at 40 % (51.9 MB), opened again, 51.9 MB there after 0.01 s, then completed | OK |
| Cancellation, shutdown | `engine_cancel_close_shutdown` (local, also ASan/TSan) | OK |
| Corrupt peers | `engine_corrupt_peer` (local) | OK |
| Cleanup after a download | real: discard removed the folder | OK |
| Memory, CPU | real, Tears of Steel, 139 s, 210 MB received: peak RSS 14.8 MB (probe and engine together), CPU 11.5 s (about 8 % of one PC core) | PC only: the console's slower CPU will need more |
| Uploading | 0 MB uploaded in every run: no incoming connections through the PC's NAT, and the peers were nearly all seeds | expected; limits checked in the local tests |
| Privacy (logs) | evidence files contain no address; debug no longer logs the public IP (§2.3) | OK |

## 4. Tests after the fixes

- `tests/torrent/build.sh`: **124 checks, 0 failures** (13 new in `engine_background_waits_for_the_player`), player
  test **32 checks, 0 failures**. Both also pass under **ASan + UBSan** and under **TSan**.
- Host suites (`scripts/test-host.sh`): **576 800 checks, 0 failures** (the waiting-window plan check is in
  `torrent_deadlines`).

## 5. Not verified, and why

- **The PS4.** Socket behaviour of the console's network stack, throughput to the internal HDD and to exFAT USB,
  CPU load on the Jaguar cores, memory under load. The console procedure measures Ready, jumps and a download.
- **NAT and routers.** No UPnP / NAT-PMP (NG27, unchanged). Incoming connections need a forwarded port. Outgoing
  connections, trackers, DHT and uTP do not.
- **Private torrents from a magnet link** cannot start (BEP 27; NG27 §7, unchanged).
- **Real season packs**: no openly licensed multi-episode torrent was used; the episode choice is covered by local
  and host tests.
- **Swarm variance**: the numbers in §2.2 come from six playback runs on three swarms at one time of day. They show
  a clear median improvement, not a guarantee for every swarm.

## 6. Reproducing

```sh
tests/torrent/build.sh                       # engine + player tests (also --san address / --san thread)
tests/torrent/swarm_probe.sh "<magnet>" /tmp/probe-work 240 --seconds 596   # Big Buck Bunny: 596 s
tests/torrent/swarm_probe.sh "<magnet>" /tmp/probe-work 500 --download
```

Only for content you have the right to download and share. The WebTorrent project lists the magnet links of these
three films in its documentation.
