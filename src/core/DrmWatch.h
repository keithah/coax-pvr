// SPDX-License-Identifier: GPL-2.0-or-later
// Kodi does not tell a PVR add-on that a stream it handed out failed to play. Its JSON-RPC player events do: a
// stream that ends by itself is announced as Player.OnStop with "end": true, a stop by the viewer with false.

#pragma once

#include "Types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace coax::core
{

// Takes the complete JSON objects off the front of what the socket has given so far.
std::vector<std::string> split_json(std::string& buffer);

class DrmWatch
{
public:
  // Every stream handed to Kodi: its channel, or 0 when it needs no watching, and which protected stream of it.
  void handed(std::uint32_t uid, const std::string& entry = "");
  // One JSON-RPC notification. Returns Kodi's channel id to open again after a failure, else 0.
  int notification(const std::string& json);

  bool idle() const { return !m_pending; }    // no watched stream is out
  unsigned handovers() const { return m_handovers; } // changes with every stream handed to Kodi

  DrmFailed failed; // the streams that failed: the channel's other protected ones come first now, then its clear one

private:
  std::uint32_t m_pending = 0;
  std::string m_entry;
  unsigned m_handovers = 0;
  bool m_started = false; // the stop of the stream played before comes ahead of this one's OnPlay
};

} // namespace coax::core
