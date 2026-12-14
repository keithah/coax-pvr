# pvr.coax — Coax PVR Client for Kodi

A thin C++ Kodi PVR binary addon: live channels, EPG and channel
groups from a coax server's `/pvr/v1` JSON API, one addon instance
per coax lineup. Kodi plays the streams — the addon returns a URL
plus stream properties (see "Accounting tradeoff" below).

**Status: B1–B4 landed, B3 adapter syntax-verified, not yet
load-tested.** `src/core/` is the Kodi-independent client/parser/
translator (293 core checks, green); `src/kodi/` holds the thin
`CInstancePVRClient` adapter (`CInstanceCoax`, `CurlTransport`,
`ADDONCREATOR` entry), which compiles syntax-only against real
extracted Omega (PVR 8.3.0) and Piers (PVR 9.2.0) dev-kit headers
— see `docs/B3-HEADERS.md` for the header-verified constants
table. Nothing here has been linked by `build_addon` or loaded
into a running Kodi yet; that proof is the Linux CI skeleton
(`.github/workflows/build.yml`) and Plan B Task B5 in the coax
repo (`docs/superpowers/plans/2026-12-14-kodi-pvr-addon-plan.md`).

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

Linux compile-test recipe (from `kodi-pvr/pvr.hdhomerun` /
`kodi-pvr/pvr.iptvsimple`, recorded in `docs/CI-RECIPES.md`):
check out `xbmc/xbmc` (ref `Omega`; `master` on the Piers/Q branch)
next to this repo, register `pvr.coax` in
`xbmc/cmake/addons/addons/pvr.coax/pvr.coax.txt`, then configure
through `xbmc/cmake/addons` with `PACKAGE_ZIP=1` — exactly what
`.github/workflows/build.yml` does. That workflow is a skeleton
until B1/B3 land; non-Linux platforms and release zips are still
unverified (see `docs/CI-RECIPES.md`).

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

Before the first push, still outstanding (not scaffold blockers):
fetch the pinned nlohmann/json header (`third_party/README.md`),
add `icon.png`. (The settings filename was resolved 2026-12-14:
`resources/instance-settings.xml` on both Omega and Piers — the
two names are different scopes in Kodi, not aliases; citations in
that file's header.)

## Integration checklist

Manual check against a coax dev server, recorded per release:
[`docs/integration-checklist.md`](docs/integration-checklist.md)
(channels/EPG match, TS play, clear-HLS play, DRM behaviour item 5,
renumber survival, stream-limit slate item 7, clean-machine load
per OS item 8). Source: coax Plan B Task B5.
