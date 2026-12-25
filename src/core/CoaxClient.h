// SPDX-License-Identifier: GPL-2.0-or-later
// Transport-injected HTTP client (Plan B, Task B1(a)) — declaration
// skeleton only. Production CurlTransport (Kodi-provided libcurl,
// still unverified ⚠) lives behind the adapter boundary so
// core tests link no Kodi and no curl.

#pragma once

#include "Parse.h"
#include "Types.h"

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace coax::core
{

struct HttpResponse
{
  int status = 0;
  std::string body;
};

struct ITransport
{
  virtual ~ITransport() = default;
  // GET url with headers. Non-JSON bodies and HTTP errors are data
  // for the caller (empty result + log), never exceptions out.
  virtual HttpResponse get(const std::string& url,
                           const std::map<std::string, std::string>& headers) = 0;
};

class CoaxClient
{
public:
  explicit CoaxClient(std::string baseUrl, ITransport& transport)
    : m_baseUrl(std::move(baseUrl)), m_transport(transport)
  {
  }

  // GET {base}/pvr/v1/lineups (Plan A §A1).
  std::vector<LineupDesc> lineups();

  // GET {base}/pvr/v1/lineups/{lineupId}/channels (Plan A §A1).
  // First-fetch 404 (bad lineup_id) -> empty + error log in adapter.
  std::vector<ChannelDesc> channels(const std::string& lineupId);

  // GET {base}/pvr/v1/lineups/{lineupId}/epg?channel=&start=&end=
  std::vector<EpgDesc> epg(const std::string& lineupId, std::uint32_t channelUid,
                           std::int64_t startEpoch, std::int64_t endEpoch);

  // GET {base}/pvr/v1/lineups/{lineupId}/channels/{uid}/stream?drm={drm}
  // The channel's stream as of now, for a player that can play `drm`
  // ("fairplay"): license data that only lasts minutes is not in
  // channels(). Empty on any failure; the caller plays the listed stream.
  std::optional<StreamDesc> stream(const std::string& lineupId, std::uint32_t channelUid,
                                   const std::string& drm);

  // GET {base}/pvr/v1/capabilities
  Capabilities capabilities();

  // Diagnostics from the most recent call only (reset at the start of
  // every call above), returned BY VALUE as a snapshot copy. Empty on
  // a clean fetch; HTTP errors, transport exceptions and
  // malformed/wrong-shaped bodies each add a note.
  // THREADING: CoaxClient is NOT thread-safe — the adapter must
  // serialize calls (no concurrent lineups/channels/epg fetches on
  // one client). The by-value snapshot stays valid after later
  // calls, but its contents describe only the call it followed.
  ParseDiagnostics diagnostics() const { return m_diagnostics; }

private:
  std::string m_baseUrl; // settings server_url, no trailing '/pvr/v1'
  ITransport& m_transport;
  ParseDiagnostics m_diagnostics;
};

} // namespace coax::core
