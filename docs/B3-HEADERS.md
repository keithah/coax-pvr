# B3 header verification — dev-kit headers found, constants checked

Recorded 2026-12-14 (Plan B Task B3). This closes the re-review
risk #1: `streamurl`/`isrealtimestream` previously rested on
reviewer evidence ("no local PVR header was found to grep").
They are now confirmed in real Kodi dev-kit headers, on both
majors, with **no core string change required**.

## Headers found on this machine

| Candidate | Found? | Detail |
|---|---|---|
| `~/src/xbmc` | **yes** | Full xbmc checkout. Working tree is a `master`-based branch (Kodi 23.0 ALPHA1, `ADDON_INSTANCE_VERSION_PVR "9.2.1"` in `xbmc/addons/kodi-dev-kit/include/kodi/versions.h`). Remote branches `origin/Omega` and `origin/Piers` also present locally — used for the two trees below. No sparse checkout (whole tree present). |
| `~/src/pvr.hdhomerun`, `~/src/pvr.iptvsimple` | no | Absent. Reference shapes taken from `.ref-ci/` copies (B0) + GitHub raw fetches instead. |
| `~/src/inputstream.adaptive` | **yes** | Branch `fairplay-kodi-native` @ `348bb98e`. Used for: `CompKodiProps.cpp` PROP_* constants (re-confirmed), and the `CMyAddon`/`CreateInstance`/`ADDONCREATOR` entry shape in `src/main.cpp`. |
| `/opt/homebrew/include/kodi` | no | No Homebrew Kodi dev-kit installed. |
| `~/src/xbmc-device-tests` etc. | (skipped) | Not needed once `~/src/xbmc` checked out. |

### Extracted trees (scaffold `.ref-headers/`, gitignored)

Extracted with `git archive <ref> xbmc/addons/kodi-dev-kit/include`
from the local `~/src/xbmc` repo (no network fetch needed; same
effect as the sparse shallow clone the task prescribed):

| Tree | xbmc ref | Commit | PVR API (`versions.h`) |
|---|---|---|---|
| `.ref-headers/Omega/` | `origin/Omega` | `f8815ee40f49a700c047982d752be4b2a61420e2` | `ADDON_INSTANCE_VERSION_PVR "8.3.0"`, `_MIN "8.2.0"` |
| `.ref-headers/Piers/` | `origin/Piers` | `29ef095f537a6551477eb2fc19b344943f8067e7` | `ADDON_INSTANCE_VERSION_PVR "9.2.0"`, `_MIN "9.2.0"` |

Plan B0's "Omega 8.2.0 / Piers 9.2.0" is consistent: Omega's
shipped PVR version is 8.3.0 with minimum 8.2.0.

## Header-verified constants (both majors unless noted)

Source files are under `kodi/c-api/addon-instance/pvr/` and
`kodi/c-api/addon-instance/inputstream/` in each tree.

| Constant / macro | Value (both majors) | Where |
|---|---|---|
| `PVR_STREAM_PROPERTY_STREAMURL` | `"streamurl"` | `pvr_general.h` |
| `PVR_STREAM_PROPERTY_MIMETYPE` | `"mimetype"` | `pvr_general.h` |
| `PVR_STREAM_PROPERTY_INPUTSTREAM` | `STREAM_PROPERTY_INPUTSTREAM` = `"inputstream"` | `pvr_general.h` → `stream_constants.h` |
| `PVR_STREAM_PROPERTY_ISREALTIMESTREAM` | `STREAM_PROPERTY_ISREALTIMESTREAM` = `"isrealtimestream"` | `pvr_general.h` → `stream_constants.h` |
| `PVR_STREAM_PROPERTY_VALUE_INPUTSTREAMFFMPEG` | `"inputstream.ffmpeg"` | `stream_constants.h` |
| `EPG_TAG_INVALID_SERIES_EPISODE` | `-1` | `pvr_epg.h` |
| `EPG_TAG_INVALID_UID` | `0` | `pvr_epg.h` |
| `PVR_ERROR_NO_ERROR` / `_FAILED` / `_SERVER_ERROR` | `0` / `-9` / `-3` | `pvr_general.h` |
| `PVR_NAMED_VALUE.strValue` | Omega: `char[PVR_ADDON_NAME_STRING_LENGTH]`; Piers: `const char*` | `pvr_defines.h` (the known 1024-char Omega truncation; core translator already splits license URLs Omega-style) |
| IA props (`inputstream.adaptive.license_type`, `.license_key`, `.license_url`, `.license_url_append`, `.manifest_headers`, `.stream_headers`, `.common_headers`, `.drm_legacy`, `.drm`) | re-confirmed verbatim | `~/src/inputstream.adaptive/src/CompKodiProps.cpp` `PROP_*` |

**Conclusion: every literal the core translator emits is correct
as-is. No `src/core/` change was made for B3.**

Corrections to task-plan paraphrases found while verifying:

- Logging is `::kodi::Log(ADDON_LOG_WARNING, ...)` — enum
  `ADDON_LOG` in `c-api/addon_base.h`
  (`ADDON_LOG_DEBUG 0, INFO 1, WARNING 2, ERROR 3, FATAL 4`).
  There is no `LOGWARNING` symbol in the dev-kit. (Also: inside
  our `coax::kodi` namespace, unqualified `kodi::` resolves to
  `coax::kodi` — all dev-kit names in the adapter are written
  `::kodi::...`.)
- Plan B3's "cache miss ⇒ return false" maps to
  `PVR_ERROR_FAILED` in the real ABI (the override returns
  `PVR_ERROR`, not `bool`).

## Signatures the adapter overrides (verified in `addon-instance/PVR.h`)

Identical on Omega and Piers **except** GetChannelStreamProperties:

- `PVR_ERROR GetCapabilities(PVRCapabilities&)` — pure virtual
- `PVR_ERROR GetBackendName(std::string&)` — pure virtual
- `PVR_ERROR GetBackendVersion(std::string&)` — pure virtual
- `PVR_ERROR GetChannelsAmount(int&)`
- `PVR_ERROR GetChannels(bool, PVRChannelsResultSet&)`
- `PVR_ERROR GetChannelGroupsAmount(int&)`
- `PVR_ERROR GetChannelGroups(bool, PVRChannelGroupsResultSet&)`
- `PVR_ERROR GetChannelGroupMembers(const PVRChannelGroup&, PVRChannelGroupMembersResultSet&)`
- `PVR_ERROR GetEPGForChannel(int channelUid, time_t start, time_t end, PVREPGTagsResultSet&)`
- **Omega:** `GetChannelStreamProperties(const PVRChannel&, std::vector<PVRStreamProperty>&)`
- **Piers:** `GetChannelStreamProperties(const PVRChannel&, PVR_SOURCE, std::vector<PVRStreamProperty>&)`

The two `*Amount(int&)` overrides are declared on
`CInstancePVRClient` in `PVR.h` (Omega :912/:1122, Piers
:916/:1132 in the extracted trees — virtual, default
`PVR_ERROR_NOT_IMPLEMENTED`). The adapter also overrides
`ADDON_STATUS SetInstanceSetting(const std::string&,
const kodi::addon::CSettingValue&)` — that one is NOT in
`PVR.h`: it is `IAddonInstance::SetInstanceSetting` in
`kodi/AddonBase.h` (Omega :394-395, Piers :605-606), identical
on both majors, default `ADDON_STATUS_UNKNOWN`.

Setters used, all present both majors: `PVRCapabilities::
SetSupportsTV/SetSupportsEPG/SetSupportsChannelGroups`;
`PVRChannel::SetUniqueId(unsigned int)/SetIsRadio/
SetChannelNumber/SetSubChannelNumber/SetChannelName/SetIconPath`;
`PVRChannelGroup::SetGroupName/SetIsRadio/SetPosition`
(position 0 = "no sorting support", hence 1-based in the adapter);
`PVRChannelGroupMember::SetGroupName/SetChannelUniqueId/
SetChannelNumber/SetSubChannelNumber`; `PVREPGTag::
SetUniqueBroadcastId/SetUniqueChannelId/SetTitle/SetStartTime(time_t)/
SetEndTime/SetPlotOutline/SetPlot/SetYear/SetSeriesNumber/
SetEpisodeNumber/SetEpisodePartNumber`.

### Omega-vs-Piers detection used by the adapter

Diffing the two extracted `pvr_general.h` files: the **only**
`#define` present in Piers and absent in Omega is
`PVR_STREAM_PROPERTY_LIVEPLAYBACKASEPG "liveplaybackasepg"`.
`CInstanceCoax.h` therefore derives `COAX_PVR_PIERS_HEADERS` from
`defined(PVR_STREAM_PROPERTY_LIVEPLAYBACKASEPG)` after including
`<kodi/addon-instance/PVR.h>`, guards the `PVR_SOURCE` parameter
with it, and `#error`s if CMake's `COAX_KODI_TARGET` (8 = Omega,
9 = Piers, default 8) disagrees with the headers. The guard was
exercised both ways (see compile evidence).

## Entry point shape (addon.cpp)

Multi-instance pattern from PVR.h's documented example and
inputstream.adaptive's `src/main.cpp` (`CMyAddon`): a
`kodi::addon::CAddonBase` subclass whose `CreateInstance` news a
`CInstancePVRClient(const IInstanceInfo&)` for
`ADDON_INSTANCE_PVR`, plus `ADDONCREATOR(CCoaxAddon)`. The
single-instance default-ctor shortcut is deliberately not used —
it forbids a second lineup instance.

## CurlTransport / libcurl finding

- No Kodi-provided curl headers exist in the dev-kit
  (`kodi/tools/` = StringUtils, Timer, Thread, EndTime, DllHelper;
  repo-wide grep for `curl_easy`/`libcurl` under
  `kodi-dev-kit/include` is empty). xbmc's own
  `tools/depends/target/curl` builds curl for Kodi itself, not
  for addons.
- pvr.iptvsimple avoids libcurl entirely: its `CurlUtils` wraps
  `kodi::vfs::CFile` (Kodi's own HTTP stack) — hence no
  `find_package(CURL)` in its CMakeLists.
- B3 follows the task prescription instead: `<curl/curl.h>` +
  `find_package(CURL REQUIRED)` + `DEPLIBS ${CURL_LIBRARIES}`
  (same idiom as reference addons' pugixml/ZLIB deps).
  **Resolved in Linux CI (2026-12-20):** after installing
  `libcurl4-openssl-dev`, `find_package(CURL REQUIRED)` resolves in
  the cmake/addons flow for Omega/Piers x GCC/Clang and the addon
  links. Fallback remains available if a future runner differs:
  switch `CurlTransport` to `kodi::vfs::CFile` behind the same
  `ITransport` interface (status-code access is the awkward part;
  core only needs status + body).

## Per-instance settings filename — resolved (2026-12-14)

Verdict: **`resources/instance-settings.xml` on both Omega and
Piers.** The two candidate names are not aliases; Kodi loads them
for different instance ids. Evidence is `xbmc/xbmc` source at
`origin/Omega` (`f8815ee40f49a700c047982d752be4b2a61420e2`) and
`origin/Piers` (`29ef095f537a6551477eb2fc19b344943f8067e7`),
read with `git show <ref>:<path>` from the local `~/src/xbmc`
checkout (working tree is a Kodi 23/master-based branch; the
Omega/Piers refs above are the two majors this scaffold targets):

- `xbmc/addons/Addon.cpp` `CAddon::InitSettings`:
  `id == ADDON_SETTINGS_ID` → `resources/settings.xml`
  (user file `<profile>/settings.xml`); the `else` (per-instance)
  branch → `resources/instance-settings.xml`
  (user file `<profile>/instance-settings-<id>.xml`).
  Omega :605-606 vs :611-613; Piers :602-603 vs :608-610.
- `xbmc/addons/addoninfo/AddonInfoBuilder.cpp`: existence of
  `resources/settings.xml` sets `m_supportsAddonSettings`;
  existence of `resources/instance-settings.xml` sets
  `m_supportsInstanceSettings`. Omega :614-617; Piers :639-642.

pvr.coax settings (`server_url`/`lineup_id`/`username`/`password`) are
per-lineup-instance settings, so the shipped file is
`resources/instance-settings.xml` (renamed from the B0-era
`resources/settings.xml` placeholder; pvr.hdhomerun's
`settings.xml` is the global scope for its single instance,
pvr.iptvsimple's `instance-settings.xml` — copies in
`.ref-ci/` — is the applicable pattern). `build_addon` packages
`resources/` with no explicit file list in either the reference
CMakeLists or this one, so no CMake/addon.xml.in install entry
changed. Citations are also recorded in the shipped file's
header comment.

## Compile evidence (2026-12-14, this machine)

Syntax-only against both extracted trees (macOS SDK supplies
`<curl/curl.h>`; commands run from the scaffold root):

```
clang++ -std=c++17 -fsyntax-only -isysroot $(xcrun --show-sdk-path) \
  -I.ref-headers/Omega -Isrc -Isrc/core -Ithird_party \
  -DCOAX_KODI_TARGET=8 \
  src/kodi/CInstanceCoax.cpp src/kodi/CurlTransport.cpp src/kodi/addon.cpp
# exit 0, no diagnostics

clang++ ... -I.ref-headers/Piers ... -DCOAX_KODI_TARGET=9 ...  # exit 0

# mismatch guard: Piers headers + COAX_KODI_TARGET=8 ->
#   error: "pvr.coax: Piers headers detected but COAX_KODI_TARGET != 9..." (exit 1)
# default (no -D) against Omega headers: exit 0 (Omega default)
```

Object compiles (`-c`) of the same TUs also succeed on both
majors. One real bug was caught by this process before it
compiled: unqualified `kodi::` inside `coax::kodi` — fixed by
qualifying every dev-kit name `::kodi::...`.

**Verified later (2026-12-20):** a full `build_addon` link,
`find_package(CURL)` resolution in the cmake/addons Linux flow,
`make package-addons` producing the Omega zip, and a load in
Kodi 21.3-Omega (Flatpak, Linux x86_64) against production coax.
See `docs/integration-checklist.md` for the load record.
**Still unverified:** any non-Linux platform, release asset
upload, signing, and clean-machine unsigned-load behaviour.
