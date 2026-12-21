# pvr.coax — Coax PVR Client for Kodi

A thin C++ Kodi PVR binary addon: live channels, EPG and channel
groups from a coax server's `/pvr/v1` JSON API, one addon instance
per coax lineup. Kodi plays the streams — the addon returns a URL
plus stream properties (see "Accounting tradeoff" below).

**Status: B1–B4 landed; Linux CI build and Kodi load verified
(2026-12-20).** `src/core/` is the Kodi-independent client/parser/
translator (293 core checks, green); `src/kodi/` holds the thin
`CInstancePVRClient` adapter (`CInstanceCoax`, `CurlTransport`,
`ADDONCREATOR` entry). CI compiles, links and packages the addon
for Omega (PVR 8.3.0) and Piers (PVR 9.2.0) with GCC and Clang.
The Omega zip loaded in Kodi 21.3-Omega (Flatpak, Linux x86_64)
against the production coax: 24 channel groups, 166 channels,
EPG programs, and a TS tune opened through coax's `/stream` URL.
On 2026-12-20 the addon was also built for macOS ARM64 against
the Piers dev-kit, installed in the Piers 23 portable profile on
mbpdev, and its direct Widevine path was verified against the
production coax `drm` lineup without any mock: production coax
now emits `hls` and `dash` streams with real `drm` blocks captured
from FastChannels manifests. Piers selected `com.widevine.alpha`,
initialized Widevine CDM 4.10.3112.0, got a USABLE license, and
played live H.264/AAC (HLS) and a live DASH channel with a
successful license update. FairPlay is implemented in the server
and Piers AVPlayer translator (`avplayer.drm`, `com.apple.fps`),
but live FairPlay was not verified: FastChannels has no FairPlay
certificate or license endpoint.
See `docs/integration-checklist.md` for the record and what is
still untested (clear-HLS, live FairPlay, other platforms).

Licensed GPL-2.0-or-later (see `LICENSE`) — the Kodi-repo convention,
deliberately asymmetric with the MIT-licensed coax server.

## How it works

- **Core (`src/core/`, Kodi-independent):** transport-injected HTTP
  client (`ITransport`/`CoaxClient`), tolerant parsing with the
  vendored single-header nlohmann/json (pinned v3.11.3 — see
  `third_party/README.md`), pure `StreamDesc`/`DrmDesc` types, and a
  pure per-Kodi-major property translator (`translate()`,
  `Target::Omega` | `Target::Piers`) unit-testable on one machine.
  No `kodi/` header may be included under `src/core/`.
- **Adapter (`src/kodi/`):** a thin `CInstancePVRClient`. Only
  `GetCapabilities`, `GetBackendName`, `GetBackendVersion` are pure
  virtuals; capabilities are TV + EPG + channel groups only.
  Recordings/timers are not stubbed — Kodi defaults return
  NOT_IMPLEMENTED.
- **Instances:** one addon instance per coax lineup (the
  pvr.iptvsimple pattern). Per instance set `server_url` and
  `lineup_id` (`resources/instance-settings.xml` — the per-instance
  filename Kodi reads on both Omega and Piers; `settings.xml` is the
  separate global-addon scope, see that file's header verdict with
  xbmc citations). `api_token` exists in the
  schema but is **reserved and unused in v1** — coax `/pvr/v1` auth
  is LAN/session parity with `/stream`; the token is sent nowhere.
- **Branches:** one per Kodi major (`Omega`, `Piers`); addon version
  is `<kodimajor>.0.0` (PVR API 8.2.0 on Omega, 9.2.0 on Piers —
  B0-verified; see the comment in `addon.xml.in`).

Wire shapes are pinned identically in the coax server plan (§A1 /
§B1): `GET /pvr/v1/lineups`, `…/lineups/{id}/channels`,
`…/epg?channel=&start=&end=`, `…/capabilities`, with
`stream{kind,url,is_realtime,headers?,drm?,extra_properties?}`.
The header-comment copy in `src/core/Types.h` is the normative
summary inside this repo.

## Accounting tradeoff (D-A1) — read this

For a channel whose `stream.drm{}` is present, Kodi plays the
provider's DRM manifest **directly** — bypassing coax's hub tune
accounting, failover, and the stream-limit slate. The play is
invisible in coax Status. This addon does not hide that: the
translator implements DRM-direct end-to-end (fixture-tested), while
whether coax may *emit* `drm{}` is the server plan's gated decision
(D-A1; until sign-off the server emits no `drm{}` and
`capabilities.drm:false`, and the addon degrades to the plain
bridge-clear fallback). Clear-HLS and TS kinds always go through
coax URLs, so their accounting stays intact. The tradeoff is
verified by observation in the integration checklist
(`docs/integration-checklist.md` item 7), not assumed.

## Building

Linux build recipe (from `kodi-pvr/pvr.hdhomerun` /
`kodi-pvr/pvr.iptvsimple`, recorded in `docs/CI-RECIPES.md`):
check out `xbmc/xbmc` (ref `Omega` or `Piers`) next to this repo,
register `pvr.coax` in `xbmc/cmake/addons/addons/pvr.coax/pvr.coax.txt`,
then configure through `xbmc/cmake/addons` with `PACKAGE_ZIP=1`.
`.github/workflows/build.yml` also installs the libcurl headers,
runs the core tests, builds, runs `make package-addons`, and
uploads the resulting zip artifact. This is Linux x86_64 only;
non-Linux platforms and tag-triggered release assets are still
unverified (see `docs/CI-RECIPES.md`).

The addon tree lives in `pvr.coax/` (`addon.xml.in`, `icon.png`,
`resources/`); `build_addon` expects `${PROJECT_SOURCE_DIR}/${target}/`.

Translator behaviour is pinned as a test-case table for both
Kodi-major targets in `tests/translator-cases.md` (B0-verified
literal strings — do not re-derive them from memory).

## Maintainer: creating this repo (NOT executed during scaffold prep)

This scaffold was prepared **outside** the coax tree with no remote
created. Verified 2026-12-14: `gh` is logged in as `keithah` and
`keithah/coax-pvr` does not exist. Creation + first push is a
maintainer step, one step once this directory is in place:

```sh
# NOT EXECUTED during scaffold preparation — commands for the maintainer.
cd <this scaffold directory>          # /private/var/folders/.../coax-pvr-scaffold at prep time
gh repo create keithah/coax-pvr --public --source=. --remote=origin --push
# then, per Kodi major:
#   git branch Omega master   (set addon.xml.in version 21.0.0, PVR API 8.2.0)
#   git branch Piers master   (set addon.xml.in version <kodimajor>.0.0, PVR API 9.2.0)
```

The repo is published and `icon.png` plus the pinned
nlohmann/json header are present. The settings filename remains
`pvr.coax/resources/instance-settings.xml` on both Omega and Piers
— the two names are different scopes in Kodi, not aliases;
citations are in that file's header.

## Integration checklist

Manual check against a coax dev server, recorded per release:
[`docs/integration-checklist.md`](docs/integration-checklist.md)
(channels/EPG match, TS play, clear-HLS play, DRM behaviour item 5,
renumber survival, stream-limit slate item 7, clean-machine load
per OS item 8). Source: coax Plan B Task B5.
