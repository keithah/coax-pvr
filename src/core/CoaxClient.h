// SPDX-License-Identifier: GPL-2.0-or-later
// Client of coax's client API (/client/v1) over an injected transport, and
// the address helpers. The curl transport lives in src/kodi/, so the core
// tests link no Kodi and no curl.

#pragma once

#include "Parse.h"
#include "Types.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace coax::core
{

using Headers = std::map<std::string, std::string>;

struct HttpResponse
{
  int status = 0; // 0: nothing answered
  std::string body;
  std::string location = {}; // where a 3xx answer points; never followed
};

struct ITransport
{
  virtual ~ITransport() = default;
  // HTTP errors are data for the caller, never exceptions. No redirect is
  // followed: a header meant for coax must not reach another host.
  virtual HttpResponse get(const std::string& url, const Headers& headers) = 0;
  virtual HttpResponse post(const std::string& url, const std::string& body,
                            const Headers& headers) = 0;
};

std::string strip_trailing_slashes(std::string url);
// The Server URL setting as an address: "192.168.1.10:7780" means http.
std::string typed_server_url(const std::string& typed);
bool starts_with(const std::string& text, const std::string& prefix);

// Points an address of coax's own (its path starts with `path`) at base, the
// address this client reached coax on. Any other address stays as it is.
void rewrite_to_base(std::string& url, const std::string& path, const std::string& base);

class CoaxClient
{
public:
  explicit CoaxClient(std::string baseUrl, ITransport& transport)
    : m_baseUrl(strip_trailing_slashes(std::move(baseUrl))), m_transport(transport)
  {
  }

  // GET /client/v1/server: coax's version, or "". Give this client the plain
  // transport: the request goes out before any sign-in and carries no token.
  std::string server_version();

  // GET /client/v1/lineups
  std::vector<LineupDesc> lineups();

  // GET /client/v1/lineups/{id}/channels, stream addresses pointed at base.
  std::vector<ChannelDesc> channels(const std::string& lineupId);

  // GET /client/v1/lineups/{id}/epg?channel=&start=&end=
  std::vector<EpgDesc> epg(const std::string& lineupId, std::uint32_t channelUid,
                           std::int64_t startEpoch, std::int64_t endEpoch);

  // Diagnostics of the most recent call only, by value. HTTP errors,
  // transport exceptions and malformed bodies each add a note and set
  // `failed`. Not thread-safe: the adapter serializes calls.
  ParseDiagnostics diagnostics() const { return m_diagnostics; }

private:
  std::string m_baseUrl;
  ITransport& m_transport;
  ParseDiagnostics m_diagnostics;
};

} // namespace coax::core
