// SPDX-License-Identifier: GPL-2.0-or-later
// Transport-injected client (B1). Never throws out: HTTP errors,
// transport exceptions and malformed bodies become empty results plus
// a note in diagnostics() (most-recent-call scope) with `failed` set.

#include "CoaxClient.h"

#include "Parse.h"

#include <cstdint>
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
    const HttpResponse resp = transport.get(base + path, {});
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

std::string typed_server_url(const std::string& typed)
{
  const std::string url = strip_trailing_slashes(typed);
  return url.empty() || url.find("://") != std::string::npos ? url : "http://" + url;
}

bool starts_with(const std::string& text, const std::string& prefix)
{
  return text.compare(0, prefix.size(), prefix) == 0;
}

void rewrite_to_base(std::string& url, const std::string& path, const std::string& base)
{
  const std::size_t scheme = url.find("://");
  if (scheme == std::string::npos)
    return;
  const std::size_t slash = url.find('/', scheme + 3);
  if (slash != std::string::npos && url.compare(slash, path.size(), path) == 0)
    url = base + url.substr(slash);
}

std::string CoaxClient::server_version()
{
  return fetch(m_transport, m_baseUrl, "/client/v1/server", m_diagnostics,
               [](const std::string& body, ParseDiagnostics&) {
                 return parse_string_field(body, "version");
               });
}

std::vector<LineupDesc> CoaxClient::lineups()
{
  return fetch(m_transport, m_baseUrl, "/client/v1/lineups", m_diagnostics, parse_lineups_json);
}

std::vector<ChannelDesc> CoaxClient::channels(const std::string& lineupId)
{
  std::vector<ChannelDesc> out =
      fetch(m_transport, m_baseUrl,
            "/client/v1/lineups/" + url_encode_value(lineupId) + "/channels", m_diagnostics,
            parse_channels_json);
  for (ChannelDesc& channel : out)
    for (StreamDesc& stream : channel.streams)
    {
      rewrite_to_base(stream.url, "/stream/", m_baseUrl);
      for (std::string* url :
           {&stream.drm.manifestUrl, &stream.drm.licenseUrl, &stream.drm.certificateUrl})
        rewrite_to_base(*url, "/client/v1/drm/", m_baseUrl);
    }
  return out;
}

std::vector<EpgDesc> CoaxClient::epg(const std::string& lineupId, std::uint32_t channelUid,
                                     std::int64_t startEpoch, std::int64_t endEpoch)
{
  return fetch(m_transport, m_baseUrl,
               "/client/v1/lineups/" + url_encode_value(lineupId) + "/epg?channel=" +
                   std::to_string(channelUid) + "&start=" + std::to_string(startEpoch) +
                   "&end=" + std::to_string(endEpoch),
               m_diagnostics, parse_epg_json);
}

} // namespace coax::core
