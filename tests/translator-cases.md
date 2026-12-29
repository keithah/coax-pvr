# Stream properties: the cases

What `play()` (`src/core/Play.cpp`) and `translate()` (`src/core/Translate.cpp`) give Kodi for one stream of coax's
client API. Both Kodi versions are tested on one machine; the build only selects which one the adapter passes.
The property names were checked in the Kodi headers and in inputstream.adaptive (`docs/B3-HEADERS.md`).

`TOKEN` is this device's token, there only when coax asked for a sign-in. Header blocks are `Name=UrlEncode(value)`
joined with `&`, sorted by name.

| Stream | Omega | Piers |
|---|---|---|
| `ts` | `streamurl`, `mimetype=video/mp2t`, `isrealtimestream=true` | same |
| `hls` | `streamurl`, `mimetype=application/x-mpegURL`, `inputstream=inputstream.adaptive`, `isrealtimestream=true`; never `manifest_type`, never a header property | same |
| `ts` or `hls` with an account | the same, `streamurl` ending in `?t=<media token>`; `TOKEN` in no property | same |
| Widevine `dash` whose source manifest is protected and names no key (keys change inside the stream) | skipped, `rotating_keys_unsupported` | skipped, `rotating_keys_unsupported` |
| the clear `hls` stream after that skip | as `hls` but without `inputstream` or `isrealtimestream` (Kodi's own player) | same |
| Widevine, `hls` or `dash` | as `hls` (`application/dash+xml` for DASH), `streamurl` the source's manifest, `inputstream.adaptive.license_type=com.widevine.alpha`, `inputstream.adaptive.license_key=<license_url>\|Authorization=Bearer%20TOKEN&Content-Type=application%2Foctet-stream\|R{SSM}\|R` | as Omega, but one `inputstream.adaptive.drm` JSON with `server_url` and `req_headers` |
| Widevine through coax's WARP endpoint (`manifest_url` ends `warp/manifest`) | as Widevine, `streamurl` coax's own address with its `t=`, so playlists, MPD and segments come from coax; the license address and headers are the direct entry's; `TOKEN` in no other property | same |
| FairPlay, `hls` | skipped: `fairplay_unsupported` | skipped too; with `Player.fairplay` on (nothing before Kodi 23): `streamurl`, `mimetype`, `isrealtimestream` and one `avplayer.drm` JSON (`server_url`, `server_certificate`, `req_headers`, `content_id`) |

A stream is skipped, and the next one tried, with one of these notes:

| Note | Why |
|---|---|
| `unknown_kind`, `unknown_drm_type`, `fairplay_unsupported` | this Kodi or this version cannot play it |
| `no_url`, `drm_incomplete` | an address is missing, or a DRM address is not coax's own |
| `media_token_http_status:N` | coax gave no media token (0: no answer) |
| `manifest_http_status:N`, `certificate_http_status:N` | coax could not reach the source |
| `rotating_keys_unsupported` | the source changes keys inside the stream; inputstream.adaptive cannot follow |
| `value_too_long:<property>` | Omega cuts a property at 1023 characters |

Two Widevine entries of a channel are tried in coax's order (the WARP one is first for a viewer abroad). The second is
tried when the first is skipped here, and also when Kodi got the first and it failed to play: the next play of the
channel then goes to the other Widevine entry, and to the clear stream once each has failed. With no clear stream the
entries are handed out again, coax's first one first. After a crash of Kodi the clear stream comes first at once.

Without a Widevine CDM where inputstream.adaptive looks for it, Widevine streams are tried last.

## Channel numbers

| Input | `(major, minor)` | note |
|---|---|---|
| `"6001"` | `(6001, 0)` | no |
| `""` | `(0, 0)` | no |
| `"2.1"` | `(2, 1)` | no |
| `"2.10"` | `(2, 10)` | no |
| `"abc"`, `".1"`, `"2."`, `"2.1.3"` | `(0, 0)` | yes |
