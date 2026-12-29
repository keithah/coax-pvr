# Integration checklist vs a coax dev server (Plan B Task B5)

Manual, recorded per release. Source of truth: coax repo
`docs/superpowers/plans/2026-12-14-kodi-pvr-addon-plan.md`, Task B5.
Wire shapes: coax's client API (`docs/client-api/openapi.yaml` in the coax
repo). The records below are from builds that used the removed `/pvr/v1`.

1. Channels/numbers/groups match coax `/output` M3U for the lineup.
2. EPG populates now→+3d; titles/subtitles/episode numbers sane
   (wire season/episode 0 → Kodi −1 sentinel, never shown as "0").
3. TS tune plays via Kodi (realtime, no long buffering).
4. Clear-HLS lineup tune plays titles/audio tracks through
   inputstream.adaptive.
5. **DRM:** a Widevine channel plays straight from its source, with manifest
   and license through coax, on Omega and Piers, at home without an account and away with one; the license
   request has a `Content-Length`. A channel that also has a FairPlay stream plays on a Mac.
   **Sign-in:** away from home and with *Require sign-in at home* on;
   one device in coax's list after several Kodi restarts; *Revoke*
   leads to one new sign-in; a changed URL signs the old one out.
6. Renumber a channel in coax ⇒ Kodi uid binding survives, number
   updates, no duplicate channel.
7. **Stream-limit slate:** exhaust provider lines with other
   clients ⇒ TS channel shows the 10 s "stream limit" clip;
   a DRM-direct channel (if any) demonstrably does **not** — the
   accounting tradeoff is observed, not assumed (see README).
8. Clean-machine load test per OS (macOS: quarantine/`xattr` on the
   unsigned dylib ⚠; Windows: AV false-positive check on the
   self-hosted zip). Still unverified until done.

## Verification record — 2026-12-20 (Linux x86_64)

- CI run `50698188649` (repo `keithah/coax-pvr`): Omega and Piers,
  GCC and Clang all passed core tests (293 checks), Configure,
  Build and `make package-addons`. The Omega GCC artifact is
  `pvr.coax-21.0.0.zip` (`pvr.coax+linux/`).
- Loaded the Omega zip in Kodi 21.3-Omega (Flatpak, Linux x86_64)
  against the production coax:
  - `pvr.coax` v21.0.0 enabled; PVR manager started and reported
    `available: true`.
  - 166 channels and 24 TV channel groups (including Kodi's
    `All channels`) loaded from `/pvr/v1/lineups/main/channels`.
  - EPG loaded: channel 1 returned 46 broadcasts and channel 36
    returned 108 through `PVR.GetBroadcasts`; title, plot,
    start/end and genre parsed.
  - TS tune on channel 105: Kodi opened
    `http://192.168.42.10:7780/stream/<uuid>.ts`; ffmpeg saw H.264
    1920x1080 and AC-3 5.1, the video player became active, and
    `Player.Stop` closed it. Coax's existing two sessions were
    unchanged before and after.
- Not tested in this record: visual/audio playback (headless Kodi
  had no audio sink), clear-HLS through inputstream.adaptive, DRM
  (production capabilities `drm: false`), renumber survival,
  stream-limit slate, and all non-Linux platforms or clean-machine
  unsigned-load behaviour (item 8).

## Verification record — 2026-12-20 (macOS ARM64, Kodi Piers 23.0-ALPHA1)

- Built `pvr.coax` 21.0.0 as a macOS ARM64 dylib with CMake against
  the Piers dev-kit (`~/src/isa-build/build/depends/lib/kodi`, PVR
  API 9.2.0, `-DCOAX_KODI_TARGET=Piers`) and installed it into the
  Piers portable profile (`~/src/kodi-macos-core-build/Kodi.app/.../
  portable_data`), with the FairPlay-branch `inputstream.adaptive`
  (23.0.1) and the arm64 Widevine CDM (`portable_data/cdm`).
- Piers loaded `pvr.coax` instance 1 (`server_url=http://192.168.42.10:7780`,
  `lineup_id=drm`): 10 DRM-lineup groups, 30 linear channels plus
  game channels (55 total), EPG entries populated.
- Production DRM lineup through Piers: Nat Geo (uid 580) tuned via
  coax `/stream/<uuid>.ts`; coax reported `FastChannels / DRM bridge`
  and H.264 1280x720 59.94 fps + AAC-LC stereo. Kodi had an active
  video player with the same codecs. Later in that run coax's bridge
  returned 503/empty playlists and coax retried; stopping playback
  released the bridge line. This path is bridge-clear TS, not
  client-side DRM.
- Direct Widevine: a temporary mock `/pvr/v1` lineup served one
  channel with `stream:{kind:"hls", url: FC NatGeo HLS, drm:{type:"widevine",
  key_system:"com.widevine.alpha", license_url: FC Disney license proxy}}`.
  Kodi loaded `inputstream.adaptive.drm`, selected `com.widevine.alpha`,
  initialized Widevine CDM 4.10.3112.0, POSTed to the license proxy
  (HTTP 200, 674 bytes), decrypted HLS and played H.264 1280x720 +
  AAC-LC 2.0. The mock instance was removed after the test.
- First Widevine attempt with FastChannels 2740 (`NBC Sports Now` DASH,
  `nbcsportspeacock`) reached the license proxy but the upstream
  returned HTTP 403 `Verified media path cannot be verified` (VMP
  rejection). Production coax currently reports `capabilities.drm:false`
  and emits `ts` for the `drm` lineup (fcsync marks FC 2740's DASH
  manifest unfetchable for pairing; hlsloop also rejects its redirected
  DASH MPD as not an m3u8 playlist). The mock test therefore verifies
  the addon/Kodi DRM path, not production DRM emission.
- FairPlay not tested: the addon translator has no FairPlay support
  (unknown type falls back to plain HLS), and no active FastChannels
  FairPlay source is available. Piers' AVPlayer/`avplayer.drm` path
  would need addon and server support.
- Not tested here: clear-HLS lineup, visual/audio review, renumber
  survival, stream-limit slate, other operating systems and clean-machine
  load (item 8).

## Verification record — 2026-12-20 (production direct DRM, no mock)

- Coax server changes deployed to production (`coax:directdrm2-20261220`):
  FastChannels manifest inspection derives Widevine from real HLS
  `EXT-X-KEY` key formats (following a master to its first variant) and
  DASH `ContentProtection`, captures the manifest kind, and supports
  optional FairPlay certificate/license fields. `pvr.v1` validates and
  emits complete DRM blocks for HLS and DASH; FairPlay requires
  `server_certificate` or `server_certificate_url`.
- Production `drm` lineup now reports `capabilities.drm: true` and 56
  channels: 28 regular channels with direct DRM (13 `hls`, 15 `dash`,
  Widevine) and 2 fallback `ts` channels (NBC Sports Bay Area is
  disabled/NotAuthorized in FastChannels; Disney Junior's coax main
  stream is from provider p1). Game channels remain `ts`.
- Piers loaded the updated macOS ARM64 dylib. Nat Geo HLS (channel 580)
  used the production `drm` descriptor: `inputstream.adaptive.drm`,
  `com.widevine.alpha`, CDM 4.10.3112.0, license proxy HTTP 200,
  `License update successful`, `OnKeyStatusChangeNotify ... USABLE`,
  H.264 1280x720 + AAC playback. No mock `/pvr/v1` remains.
- DASH DRM verified with CNBC (channel 602, Versant DASH):
  `com.widevine.alpha`, CDM initialized, license proxy returned USABLE,
  `License update successful`. CNN DASH initially selected a clear
  period; HBO DASH reached the license proxy but returned HTTP 400
  from FastChannels (provider-side).
- FairPlay addon support added for Piers only: `kind: "hls"` +
  `drm.type: "fairplay"` emits `avplayer.drm` JSON and
  `avplayer.manifest_headers`/`avplayer.stream_headers`; Omega falls
  back to plain with `fairplay_unsupported`. Unit tests cover the exact
  JSON contract and wire parsing. Live FairPlay was not verified
  because FastChannels exposes no FairPlay certificate or license URL.
  FastChannels' FairPlay-only Fubo channels also publish a DASH
  Widevine preview URL (e.g. `/play/fubo/19534/dash.mpd` with uppercase
  Widevine UUID); `_manifest_paired` on production returned
  `('paired', {'widevine', 'playready'}, 'dash')`, so those channels
  can use the new direct DASH Widevine path when added to coax.
- Not tested here: live FairPlay playback, clear-HLS lineup, visual/audio
  review, renumber survival, stream-limit slate, other operating systems
  and clean-machine unsigned load (item 8).

## Verification record — 2026-12-28 (0.0.3, macOS ARM64, Kodi 21.3 and 22.0 RC2)

- The published zips (build run 52392140931) in each Kodi with an empty profile, against a local coax with made-up
  channels: the add-on turned on, 9 channels loaded, two channels played.
- coax's Status followed each play: start, picture, frame rate, a channel change, a video file opened over a channel,
  stop, and quitting Kodi. No false buffering was counted.
- Not tested: DRM channels, *Report a problem*, pausing (Kodi refused it on this channel), sign-in, and installing on
  Linux, Windows, Android or an Intel Mac.

## Verification record — 2026-12-28 (0.0.4, macOS ARM64, Kodi 21.3 and 22.0 RC2)

- The published zips (build run 52426469567) in each Kodi with an empty profile, against a live coax with protected
  channels. A Widevine HLS channel played in both, with pause and resume, and coax's Status followed it.
- Kodi 22 skipped FairPlay and took Widevine. A channel whose license was refused went on with its clear copy by itself.
- Kodi 21 plays that second channel from its clear copy only (its protected address is over 1023 characters). That failed
  once in three plays: Kodi found no picture data at the start, closed the channel and did not try again. Cause not
  found; what 0.0.4 changes does not touch Kodi 21.
- Not tested: sound (Kodi was muted), DASH, *Report a problem*, sign-in, and Linux, Windows, Android or an Intel Mac.
