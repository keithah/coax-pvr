# Translator test cases — Plan B Task B2 (both Targets)

> **Errata (Dec 14 core review):** the original version of this case
> table had majority-wrong property spellings (`stream_url`,
> `isrealtime`, bare `license_*` / `manifest_headers` /
> `stream_headers` / `drm_legacy`). Case 2's `streamurl` was the one
> correctly spelled row. The table below is corrected to the REAL
> final property names, and code + tests were fixed together.
> Evidence: Kodi dev-kit constants cited by the reviewer —
> `PVR_STREAM_PROPERTY_STREAMURL = "streamurl"`,
> `PVR_STREAM_PROPERTY_ISREALTIMESTREAM = "isrealtimestream"`.
>
> **B3 header verification (Dec 14, superseding "reviewer evidence
> stands"):** real dev-kit headers were located on this machine
> (`~/src/xbmc`, extracted Omega+Piers trees in `.ref-headers/`;
> full record in `docs/B3-HEADERS.md`) and every literal above was
> confirmed in the headers themselves — `streamurl`/`mimetype`
> directly, `inputstream`/`isrealtimestream` via the
> `STREAM_PROPERTY_*` macros they alias, identical on Omega
> (PVR 8.3.0) and Piers (PVR 9.2.0). **No core string changed.**
> Constants table: docs/B3-HEADERS.md §"Header-verified constants".
> — and IA `CompKodiProps` constants verified locally in
> `~/src/inputstream.adaptive/src/CompKodiProps.cpp`:
> `PROP_LICENSE_TYPE = "inputstream.adaptive.license_type"`,
> `PROP_LICENSE_KEY`, `PROP_LICENSE_URL`, `PROP_LICENSE_URL_APPEND`,
> `PROP_MANIFEST_HEADERS`, `PROP_STREAM_HEADERS`,
> `PROP_COMMON_HEADERS`, `PROP_DRM_LEGACY` (all
> `inputstream.adaptive.*`). Wire JSON keys (`stream_url`,
> `license_url`, … in §A1 fixtures) are input shape, NOT emitted
> property names, and stay as-is on the wire side.

Pure-function string assertions for `coax::core::translate(stream, Target)`
(`src/core/Translate.h`). Both `Target::Omega` and `Target::Piers` must be
exercised on one machine; the Kodi-major branch only selects which
compile-time constant the adapter passes. Property names, header encoding
and DRM forms below are **B0-verified** (Dec 14, against IA Omega/Piers
`CompKodiProps.cpp` + iptvsimple `StreamUtils.cpp`) — do not re-derive.

## Pinned encoding (all header-bearing cases)

`encode_header_block(headers)` = `Name=UrlEncode(value)` pairs joined with
`&`; names raw, values percent-encoded, **sorted keys** (deterministic).

Example: `{"User-Agent":"Coax PVR/1.0", "X-Token":"a&b=c"}` →
`User-Agent=Coax%20PVR%2F1.0&X-Token=a%26b%3Dc` (exact percent-encoding
of reserved chars per the B0 encoder; assert byte-for-byte in B4).

## Case table

| # | Input `StreamDesc` | Target::Omega expected | Target::Piers expected |
|---|---|---|---|
| 1 | `ts`, no headers, no drm, `is_realtime=true` | `streamurl=<url>`, `mimetype=video/mp2t` (TS always), `isrealtimestream=true` | same |
| 1b | `ts`, `is_realtime=false` | `streamurl=<url>`, `mimetype=video/mp2t`, `isrealtimestream` omitted/false | same |
| 2 | `ts` + headers | `streamurl = <url>\|<encode_header_block(headers)>` (headers embedded in the stream URL as protocol options — iptvsimple pattern; there is **no** ffmpegdirect header property in reference usage); mimetype `video/mp2t` | same (`streamurl` pipe form; encoder identical) |
| 2a | `ts` + headers, empty header map | bare `streamurl=<url>` (no trailing `\|`), mimetype `video/mp2t` | same |
| 2b | `ts` + headers, unicode/special-char values | values percent-encoded by the one shared encoder; names raw | same |
| 3 | `hls` clear, no headers | `inputstream=inputstream.adaptive`, mimetype `application/x-mpegURL`, **never** `manifest_type`; `streamurl=<url>`, `isrealtimestream` per input | same (in particular: no header props at all) |
| 3a | `hls` clear + headers | adaptive base + headers **duplicated**: `inputstream.adaptive.manifest_headers=<block>` **and** `inputstream.adaptive.stream_headers=<block>` | adaptive base + single `inputstream.adaptive.common_headers=<block>` (only) |
| 3b | `hls` clear + `extra_properties` naming a different player (e.g. ffmpegdirect) | extra properties applied last/win (see #9); the named player wins over adaptive | same |
| 4 | `hls` or `dash` + `drm{type:"widevine", key_system:"com.widevine.alpha", license_url, license_headers:{...}}` | adaptive base + `inputstream.adaptive.license_type=com.widevine.alpha` (full-form keysystem; raw `"widevine"` is rejected by IA) + `inputstream.adaptive.license_key=<license_url>\|<urlenc-headers>\|R{SSM}\|R` when license_headers present, else bare `<license_url>`. **There is NO license-headers property.** Single-form only: never emit the pipe form and `inputstream.adaptive.drm_legacy` together (IA errors on the mix). Log any unexpressed optional field as a diagnostic — never silently | adaptive base + single property `inputstream.adaptive.drm` = JSON (schema below). **There is NO license-headers property** |
| 4a | `hls` + drm, wire `key_system` absent/short (`"widevine"`) | map: `widevine→com.widevine.alpha`, `playready→com.microsoft.playready`, `clearkey→org.w3.clearkey`; a wire `key_system` already full-form is preferred verbatim. **Clearkey on Omega is the exception:** emit `inputstream.adaptive.drm_legacy="<ks>\|<url>\|<headers>"` INSTEAD of license_type/license_key (IA rejects `license_key` for `org.w3.clearkey`); widevine/playready keep the pipe form; never both forms. Empty `drm.type` + valid full-form `key_system`: `key_system` is the type signal (mapped/known ⇒ DRM path, unknown ⇒ plain fallback) | same mapping into the JSON object's key (`org.w3.clearkey` on Piers is a JSON key; Piers still uses the single `inputstream.adaptive.drm` JSON) |
| 4b | `hls` + drm, no license_headers | `inputstream.adaptive.license_key=<license_url>` bare (WVCdmAdapter appends defaults); clearkey: `inputstream.adaptive.drm_legacy="<ks>\|<url>"` | JSON `license` object without `req_headers` (omit absent optionals) |
| 4c | `hls` + drm, optional fields present (`use_http_get:true`, `server_certificate`, `init_data`, `priority≠0`, `force_single_session:true`) | each field either expressed via pipe/`drm_legacy` or logged as a diagnostic naming the field (assert the diagnostic list, field by field) | expressed in JSON (schema below); `use_http_get:false` case asserts `use_http_get_request:false`; negative `priority` ⇒ `0` + diagnostic `negative_priority_defaulted` |
| 4d | `dash` + widevine/playready/clearkey drm | same as case 4 with `mimetype=application/dash+xml` (DASH MPD URL); never `manifest_type` | same as case 4 with `mimetype=application/dash+xml` |
| 4e | `hls` + `drm{type:"fairplay", key_system:"com.apple.fps", license_url, server_certificate or server_certificate_url, license_headers?, req_data?, wrapper?, unwrapper?, unwrapper_params?, content_id?}` | `fairplay_unsupported` diagnostic + plain fallback (Omega has no FairPlay path) | Piers AVPlayer only: `streamurl`, `mimetype=application/x-mpegURL`, `isrealtimestream`, `avplayer.manifest_headers`/`avplayer.stream_headers` when headers present, and `avplayer.drm` JSON `{"com.apple.fps":{"license":{...}}}`. No `inputstream`/`inputstream.adaptive.*`. Missing both certificate fields -> `drm_server_certificate_missing` + plain fallback. FairPlay on non-HLS -> `fairplay_requires_hls` + plain fallback |
| 5 | unknown `drm.type` (retained verbatim by parser; empty type + unknown key_system likewise) | log-diagnostic + plain fallback `{streamurl=<url>, isrealtimestream}` — **not** adaptive-without-license guessing | same |
| 6 | unknown `kind` (`StreamKind::Unknown`, url retained) | log-diagnostic + plain fallback `{streamurl=<url>, isrealtimestream}` | same |
| 7 | `extra_properties` present (any kind) | applied **last, verbatim**, overriding collisions from cases 1–4 | same |
| 8a | `hls`+drm where the emitted license value would exceed the Omega safe limit **1023 chars** (see note) | IA-style split of the **LICENSE URL ONLY**: `inputstream.adaptive.license_url` = first 1023 chars of the URL, `inputstream.adaptive.license_url_append` = remainder, and `inputstream.adaptive.license_key` with EMPTY first field `\|<headers>\|R{SSM}\|R` (IA replaces the empty field with license_url+append concatenated; clearkey: `drm_legacy` with empty URL field + the same license_url props). Diagnostic `license_url_long`. If the append part would exceed 1023 chars: diagnostic `license_url_too_long` + plain fallback (never silent overflow). Boundaries asserted exactly: URL 1023 ⇒ single prop; 1024 ⇒ 1023+1; 1025 ⇒ 1023+2; 2046 ⇒ 1023+1023; 2047/>2048 ⇒ too-long fallback | emit in full in the single JSON prop (Piers uses `const char*`; truncation fixed) |
| 8b | `hls`+drm, emitted license value ≤1023 chars | single prop as case 4; no `license_url_long` diagnostic | same |
| 9 | empty `url` (any kind) | empty property set + diagnostic `empty_url`. **Empty-url wins over `extra_properties`:** extras are dropped (not applied) with diagnostic `extra_properties_dropped_empty_url:<key,…>` naming the dropped keys | same |

Note on 8a's 1023: Omega `PVR_NAMED_VALUE.strValue` is `char[1024]`;
the safe limit assumes a NUL terminator is needed. The exact
off-by-one is unverified against a live Omega build, so 1023 is
used deliberately and documented here and in `Translate.cpp`.

## Piers `inputstream.adaptive.drm` JSON schema (B0-verified, case 4)

```json
{"<keysystem>": {
  "force_single_session": false,
  "persistent_storage": false,
  "secure_decoder": false,
  "init_data": "",
  "pre_init_data": "",
  "priority": 0,
  "license": {
    "server_certificate": "",
    "server_url": "",
    "use_http_get_request": false,
    "req_headers": "",
    "req_params": "",
    "req_data": "",
    "wrapper": "",
    "unwrapper": "",
    "unwrapper_params": {},
    "keyids": {}
  }}}
```

Wire mapping: `license_url→license.server_url`,
`license_headers→license.req_headers` (header-encoded, same encoder),
`use_http_get→license.use_http_get_request`,
`server_certificate→license.server_certificate`,
`init_data`/`priority`/`force_single_session` top-level within the
keysystem object; omit absent optionals. `unwrapper_params` and
`keyids` are objects (`{}`), not `""`/`[]`. Negative wire `priority`
⇒ emitted `0` + diagnostic `negative_priority_defaulted`. B4 asserts
the **exact string** for the full-field DRM fixture (Plan B B4:
headers/cert/initData all set).

## Piers `avplayer.drm` FairPlay JSON (case 4e)

```json
{"com.apple.fps": {"license": {
  "server_url": "https://lic.example/fps",
  "server_certificate": "...",
  "server_certificate_url": "https://lic/cert",
  "req_headers": "Name=UrlEncode(value)&...",
  "req_data": "...",
  "wrapper": "...",
  "unwrapper": "...",
  "unwrapper_params": {"path_data": "..."},
  "content_id": "..."
}}}
```

Optional keys are omitted when absent; `server_certificate` and/or
`server_certificate_url` must be present. Emitted only for Piers and
only for HLS. Headers go on `avplayer.manifest_headers` and
`avplayer.stream_headers` (same header encoder).

Cross-plan dependency (flagged, not resolved here): a coax-proxied short
license URL (Plan A D-A1 Option 2) remains the cleaner fix if the Omega
1024-char truncation bites in practice — see README, "Accounting tradeoff".

## B3-prep parse/client notes (Dec 14 review, core side)

- `CoaxClient::diagnostics()` returns a **by-value snapshot** (per-call
  reset kept); the client is not thread-safe — the adapter must
  serialize calls (see `CoaxClient.h`).
- Parsing skips lineup entries with empty `id`
  (`lineup_empty_id_skipped`) and channels with `uid == 0`
  (`channel_uid_zero_skipped`).
- EPG tolerates string season/episode fields: plain numeric strings,
  dotted `"s.e"` (`"3.7"` → season 3, episode 7, via the
  `parse_number`-style parser) and `"S03E07"` combined forms;
  unparseable strings note `epg.episode_wrong_type` and default 0.

## parse_number table (Plan B B1(c); tested alongside, B4)

| Input | `(major, minor)` | diagnostic |
|---|---|---|
| `"6001"` | `(6001, 0)` | no |
| `""` | `(0, 0)` | no |
| `"2.1"` | `(2, 1)` | no |
| `"2.10"` | `(2, 10)` | no |
| `"abc"` | `(0, 0)` | yes |
| `".1"` | `(0, 0)` | yes |
| `"2."` | `(0, 0)` | yes |
| `"2.1.3"` | `(0, 0)` | yes |

## B4 fixture list (Plan B B4 — for the implementer)

Byte-shaped per Plan A §A1: ts channel; hls-clear channel; DRM hls channel
(full `drm{}` incl. headers/cert/initData); unknown-kind channel; channel
with `"2.1"`/`""`/game-pool numbers + uid ≥ 10⁹; capabilities payloads
(`drm:true/false`); EPG payload (season/episode 0 and non-zero, year 0).
Harness: single test binary, framework via FetchContent pinned ⚠ or a
self-built assert main — builder's call, recorded in this repo; CI runs
it on Linux before the Kodi build. (Implemented: `tests/test_core.cpp`.)
