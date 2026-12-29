// SPDX-License-Identifier: GPL-2.0-or-later
// Makes a channel playable: the first of its streams this Kodi can play, with
// what each play needs fetched (a media token, or the manifest: the source's, or
// coax's own copy of it for a WARP entry). coax's order, except that Widevine
// streams go ahead of clear ones (last without the library).

#pragma once

#include "Session.h"
#include "Translate.h"
#include "Types.h"

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace coax::core
{

struct Player
{
  Target target = Target::Omega;
  bool fairplay = false; // AVPlayer: no Kodi before 23 has it
  bool widevine = true;  // false: none was found, so Widevine is tried last, else before clear streams
  const DrmFailed* drmFailed = nullptr; // the protected streams that did not play: they are tried last
};

std::string base64_encode(const std::string& bytes);

// Properties of the first stream that is ready, or none. The diagnostics name
// why each stream before it was passed over; they hold no address or token.
// base is the server the streams came from.
TranslatedStream play(const ChannelDesc& channel, const std::string& base, Session& session,
                      const Player& player);

} // namespace coax::core
