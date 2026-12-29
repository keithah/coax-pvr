// SPDX-License-Identifier: GPL-2.0-or-later
//
// Kodi-independent core types for pvr.coax: coax's client API (/client/v1),
// as docs/client-api/openapi.yaml in the coax repository describes it. The
// answers in tests/fixtures/ are copies of the ones coax's own tests record.
//
// INVARIANT: nothing under src/core/ includes a Kodi header.

#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace coax::core
{

enum class StreamKind
{
  Ts,
  Hls,
  Dash,
  Unknown, // a kind this version does not know: never played
};

// An encrypted stream. Every address is coax's own (/client/v1/drm/...).
struct DrmDesc
{
  std::string type;           // "widevine" or "fairplay"
  std::string keySystem;      // "com.widevine.alpha" or "com.apple.fps"
  std::string manifestUrl;    // answers a redirect to the manifest: the source's, or coax's own (warp/manifest)
  std::string licenseUrl;     // takes the player's raw key request
  std::string certificateUrl; // FairPlay only
  std::string serverCert;     // FairPlay only: base64, or empty (then certificateUrl has it)
  std::string contentId;      // FairPlay only, may be empty
};

// One way to play a channel: `url` for a clear stream, `drm` for an encrypted one.
struct StreamDesc
{
  StreamKind kind = StreamKind::Unknown;
  std::string url; // for an encrypted stream: the manifest, filled in at each play
  bool isRealtime = false;
  bool encrypted = false;
  DrmDesc drm;
  std::map<std::string, std::string> licenseHeaders; // filled in at each play
};

struct ChannelDesc
{
  std::uint32_t uid = 0; // Kodi's iUniqueId is unsigned 32-bit; 0 is not a channel
  std::string number;    // verbatim, e.g. "2.1", "6001", ""
  std::string name;
  std::string logo;
  std::vector<std::string> groups;
  std::vector<StreamDesc> streams; // best first; empty: the channel cannot be played
};

// Per channel, the protected streams that did not play inside Kodi, by manifest_url; "" is every one of them.
using DrmFailed = std::map<std::uint32_t, std::set<std::string>>;

struct EpgDesc
{
  std::uint32_t epgUid = 0;
  std::uint32_t channelUid = 0;
  std::int64_t start = 0; // epoch seconds
  std::int64_t end = 0;   // epoch seconds
  std::string title;
  std::string subtitle; // -> Kodi plotOutline
  std::string plot;     // -> Kodi plot
  int season = 0;       // 0 = not known -> EPG_TAG_INVALID_SERIES_EPISODE in the adapter
  int episode = 0;      // the same
  int year = 0;         // -> Kodi iYear
};

struct LineupDesc
{
  std::string id;
  std::string name;
  bool enabled = false;
};

} // namespace coax::core
