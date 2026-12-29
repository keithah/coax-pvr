// SPDX-License-Identifier: GPL-2.0-or-later
// A stream that is ready to play -> Kodi stream properties, per Kodi version.
// Pure; both branches are unit-tested on one machine (tests/translator-cases.md).
//
//  * Kodi: streamurl, mimetype, isrealtimestream, inputstream.
//  * TS: mimetype video/mp2t. HLS and DASH: inputstream.adaptive, never
//    `manifest_type`.
//  * Widevine: Omega license_type + license_key
//    "<url>|<headers>|R{SSM}|R"; Piers one JSON property,
//    inputstream.adaptive.drm.
//  * FairPlay (off: no Kodi before 23 plays it): one JSON property, avplayer.drm.
//  * Omega cuts a property value at 1023 characters (char[1024]): the
//    diagnostic `value_too_long:<property>` says such a stream cannot play.

#pragma once

#include "Types.h"

#include <map>
#include <string>
#include <vector>

namespace coax::core
{

enum class Target
{
  Omega, // PVR API 8.x
  Piers, // PVR API 9.x
};

struct TranslatedStream
{
  std::map<std::string, std::string> properties;
  std::vector<std::string> diagnostics;
  bool fallback = false; // protected, and the channel has another stream to fall back to
  std::string stream{};  // what plays: fairplay, widevine, hls or ts
  std::string entry{};   // a protected stream's manifest_url: which one of the channel's it is
};

// Any diagnostic means: this stream does not play here.
TranslatedStream translate(const StreamDesc& stream, Target target);

} // namespace coax::core
