// SPDX-License-Identifier: GPL-2.0-or-later
//
// Kodi-independent core types for pvr.coax (Plan B, Task B1).
//
// PINNED WIRE SHAPE = Plan A §A1 ≡ Plan B §B1 (field-for-field; any
// change requires editing both plans first):
//
//   GET /pvr/v1/lineups
//     -> [{"id":"main","name":"Main","enabled":true}, ...]
//   GET /pvr/v1/lineups/{id}/channels
//     -> [{"uid":int,"number":"2.1","name":str,"logo":str,
//          "group":str,"groups":[str],
//          "stream_url":str,                       // flat mirror == stream.url
//          "stream":{"kind":"ts"|"hls"|"dash","url":str,"is_realtime":bool,
//                    "headers":{str:str}?,         // only when non-empty
//                    "drm":{...}?,                 // only when present (D-A1 gated)
//                    "extra_properties":{str:str}?}}]
//   GET /pvr/v1/lineups/{id}/epg?channel={uid}&start={epoch}&end={epoch}
//     -> [{"epg_uid":int,"channel_uid":int,"start":int,"end":int,
//          "title":str,"subtitle":str,"plot":str,
//          "season":int,"episode":int,"year":int}]
//   GET /pvr/v1/capabilities
//     -> {"recorder":"none","recordings":false,"timers":false,"drm":false}
//
// drm block (only fields the server has data for, always
// type/key_system/license_url):
//   {"type":"widevine"|"playready"|"clearkey"|"fairplay",
//    "key_system":str,"license_url":str,"license_headers":{str:str},
//    "use_http_get":bool,"server_certificate":str?,"init_data":str?,
//    "priority":int,"force_single_session":bool,
//    "server_certificate_url":str?,"content_id":str?,"req_data":str?,
//    "wrapper":str?,"unwrapper":str?,"unwrapper_params":{str:str}?}
//
// INVARIANT: no Kodi header may be included from anything under
// src/core/ (Plan B B1(d); CI include-grep guard proves it —
// the guard greps for include lines, so keep prose Kodi-free too).

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace coax::core
{

enum class StreamKind
{
  Ts,
  Hls,
  Dash,
  Unknown, // unknown wire "kind": url retained, translator falls back plain
};

struct DrmDesc
{
  std::string type;       // wire verbatim, e.g. "widevine" (retained if unknown)
  std::string keySystem;  // wire key_system; full-form preferred, e.g. "com.widevine.alpha"
  std::string licenseUrl; // wire license_url
  std::map<std::string, std::string> licenseHeaders; // wire license_headers
  bool useHttpGet = false;
  std::optional<std::string> serverCert;  // wire server_certificate
  std::optional<std::string> initData;    // wire init_data
  int priority = 0;
  bool forceSingleSession = false;
  // FairPlay (Piers AVPlayer) optional wire fields.
  std::optional<std::string> serverCertUrl; // wire server_certificate_url
  std::optional<std::string> contentId;     // wire content_id
  std::optional<std::string> reqData;       // wire req_data (base64 template)
  std::optional<std::string> wrapper;       // wire wrapper
  std::optional<std::string> unwrapper;     // wire unwrapper
  std::map<std::string, std::string> unwrapperParams; // wire unwrapper_params
};

struct StreamDesc
{
  StreamKind kind = StreamKind::Unknown;
  std::string url; // authoritative; channel-level stream_url is only a mirror
  bool isRealtime = false;
  std::map<std::string, std::string> headers;
  std::optional<DrmDesc> drm;
  std::map<std::string, std::string> extraProperties; // applied last, verbatim (B2)
};

struct ChannelDesc
{
  std::uint32_t uid = 0; // B0-verified: Kodi iUniqueId is unsigned 32-bit.
                         // Game uids (~1.0e9+) fit; core uid type is uint32_t.
  std::string number;    // verbatim wire string, e.g. "2.1", "6001", ""
  std::string name;
  std::string logo;
  std::vector<std::string> groups; // wire groups[] (first entry mirrors "group")
  StreamDesc stream;
};

struct EpgDesc
{
  std::uint32_t epgUid = 0;
  std::uint32_t channelUid = 0;
  std::int64_t start = 0; // epoch seconds (wire int)
  std::int64_t end = 0;   // epoch seconds (wire int)
  std::string title;
  std::string subtitle; // -> Kodi plotOutline
  std::string plot;     // -> Kodi plot
  int season = 0;       // wire 0 -> -1 sentinel in adapter (EPG_TAG_INVALID_SERIES_EPISODE)
  int episode = 0;      // wire 0 -> -1 sentinel in adapter
  int year = 0;         // -> Kodi iYear
};

struct LineupDesc
{
  std::string id;
  std::string name;
  bool enabled = false;
};

struct Capabilities
{
  std::string recorder; // wire "recorder", "none" while inert
  bool recordings = false;
  bool timers = false;
  bool drm = false; // Plan A: false until D-A1 sign-off AND FC data exists
};

} // namespace coax::core
