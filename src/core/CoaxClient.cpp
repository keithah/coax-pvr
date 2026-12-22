// SPDX-License-Identifier: GPL-2.0-or-later
// Transport-injected client (B1). Never throws out: HTTP errors,
// transport exceptions and malformed bodies become empty results plus
// a note in diagnostics() (most-recent-call scope) with `failed` set.

#include "CoaxClient.h"

#include "Parse.h"

#include <cctype>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace coax::core
{
namespace
{

// One GET of base + path, parsed by `parse`: the shape every call shares.
template <typename Parse>
auto fetch(ITransport& transport, const std::string& base, const std::string& path,
           ParseDiagnostics& diag, Parse parse) -> decltype(parse(std::string(), diag))
{
  diag = ParseDiagnostics{};
  try
  {
    const HttpResponse resp = transport.get(strip_trailing_slashes(base) + path, {});
    if (resp.status < 200 || resp.status >= 300)
    {
      diag.notes.push_back("http_status:" + std::to_string(resp.status));
      diag.failed = true;
      return {};
    }
    return parse(resp.body, diag);
  }
  catch (...)
  {
    diag.notes.push_back("transport_exception");
    diag.failed = true;
    return {};
  }
}

} // namespace

std::string strip_trailing_slashes(std::string url)
{
  while (!url.empty() && url.back() == '/')
    url.pop_back();
  return url;
}

std::string session_cookie_from_headers(const std::string& headers)
{
  const std::string prefix = "set-cookie:";
  std::size_t pos = 0;
  while (pos < headers.size())
  {
    const std::size_t nl = headers.find('\n', pos);
    const std::size_t end = nl == std::string::npos ? headers.size() : nl;
    std::string line = headers.substr(pos, end - pos);
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    std::string lower = line.substr(0, prefix.size());
    for (char& c : lower)
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower == prefix)
    {
      std::size_t p = prefix.size();
      while (p < line.size() && (line[p] == ' ' || line[p] == '\t'))
        ++p;
      std::string pair = line.substr(p);
      pair = pair.substr(0, pair.find(';'));
      if (pair.compare(0, 13, "coax_session=") == 0)
        return pair;
    }
    if (nl == std::string::npos)
      break;
    pos = nl + 1;
  }
  return "";
}

bool rewrite_stream_url(StreamDesc& stream, const std::string& base)
{
  if (stream.drm.has_value() || stream.url.empty() || base.empty())
    return false;
  const std::size_t scheme = stream.url.find("://");
  if (scheme == std::string::npos)
    return false;
  const std::size_t slash = stream.url.find('/', scheme + 3);
  if (slash == std::string::npos || stream.url.compare(slash, 8, "/stream/") != 0)
    return false;
  stream.url = base + stream.url.substr(slash);
  return true;
}

bool is_own_stream(const StreamDesc& stream, const std::string& base)
{
  const std::string prefix = base + "/stream/";
  return !base.empty() && !stream.drm.has_value() &&
         stream.url.compare(0, prefix.size(), prefix) == 0;
}

std::vector<LineupDesc> CoaxClient::lineups()
{
  return fetch(m_transport, m_baseUrl, "/pvr/v1/lineups", m_diagnostics, parse_lineups_json);
}

std::vector<ChannelDesc> CoaxClient::channels(const std::string& lineupId)
{
  return fetch(m_transport, m_baseUrl,
               "/pvr/v1/lineups/" + url_encode_value(lineupId) + "/channels", m_diagnostics,
               parse_channels_json);
}

std::vector<EpgDesc> CoaxClient::epg(const std::string& lineupId, std::uint32_t channelUid,
                                     std::int64_t startEpoch, std::int64_t endEpoch)
{
  return fetch(m_transport, m_baseUrl,
               "/pvr/v1/lineups/" + url_encode_value(lineupId) + "/epg?channel=" +
                   std::to_string(channelUid) + "&start=" + std::to_string(startEpoch) +
                   "&end=" + std::to_string(endEpoch),
               m_diagnostics, parse_epg_json);
}

} // namespace coax::core
