// SPDX-License-Identifier: GPL-2.0-or-later
// Transport-injected HTTP client (Plan B, Task B1(a)) and the pure URL
// and session helpers the adapter uses. The production CurlTransport
// lives behind the adapter boundary so core tests link no Kodi and no curl.

#pragma once

#include "Parse.h"
#include "Types.h"

#include <map>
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

std::string strip_trailing_slashes(std::string url);

// "coax_session=<value>" from the raw response headers of a sign-in, or "".
std::string session_cookie_from_headers(const std::string& headers);

// Points a coax stream URL (path starts with /stream/) at base, the address
// this client reached coax on; true when rewritten. A stream with a drm block
// is the provider's own manifest and is never touched.
bool rewrite_stream_url(StreamDesc& stream, const std::string& base);

// True for a stream coax itself serves at base: the only kind of URL that may
// carry the session cookie.
bool is_own_stream(const StreamDesc& stream, const std::string& base);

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

  // Diagnostics from the most recent call only (reset at the start of
  // every call above), returned BY VALUE as a snapshot copy. Empty on
  // a clean fetch; HTTP errors, transport exceptions and
  // malformed/wrong-shaped bodies each add a note and set `failed`.
  // THREADING: CoaxClient is NOT thread-safe: the adapter must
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
