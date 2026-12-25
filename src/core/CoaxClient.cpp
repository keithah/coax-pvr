// SPDX-License-Identifier: GPL-2.0-or-later
// Transport-injected client (B1). Never throws out: HTTP errors,
// transport exceptions and malformed bodies become empty/default
// results plus a note in diagnostics() (most-recent-call scope).

#include "CoaxClient.h"

#include "Parse.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace coax::core
{
namespace
{

std::string strip_trailing_slashes(std::string base)
{
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  return base;
}

// Percent-encode one path segment (unreserved bytes pass through).
std::string encode_path_segment(const std::string& s)
{
  static const char* HEX = "0123456789ABCDEF";
  std::string out;
  for (const unsigned char c : s)
  {
    const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                            (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                            c == '.' || c == '~';
    if (unreserved)
      out.push_back(static_cast<char>(c));
    else
    {
      out.push_back('%');
      out.push_back(HEX[(c >> 4) & 0xF]);
      out.push_back(HEX[c & 0xF]);
    }
  }
  return out;
}

} // namespace

std::vector<LineupDesc> CoaxClient::lineups()
{
  m_diagnostics = ParseDiagnostics{};
  try
  {
    const std::string url = strip_trailing_slashes(m_baseUrl) + "/pvr/v1/lineups";
    const HttpResponse resp = m_transport.get(url, {});
    if (resp.status < 200 || resp.status >= 300)
    {
      m_diagnostics.notes.push_back("http_status:" + std::to_string(resp.status));
      return {};
    }
    return parse_lineups_json(resp.body, m_diagnostics);
  }
  catch (...)
  {
    m_diagnostics.notes.push_back("transport_exception");
    return {};
  }
}

std::vector<ChannelDesc> CoaxClient::channels(const std::string& lineupId)
{
  m_diagnostics = ParseDiagnostics{};
  try
  {
    const std::string url = strip_trailing_slashes(m_baseUrl) + "/pvr/v1/lineups/" +
                            encode_path_segment(lineupId) + "/channels";
    const HttpResponse resp = m_transport.get(url, {});
    if (resp.status < 200 || resp.status >= 300)
    {
      m_diagnostics.notes.push_back("http_status:" + std::to_string(resp.status));
      return {};
    }
    return parse_channels_json(resp.body, m_diagnostics);
  }
  catch (...)
  {
    m_diagnostics.notes.push_back("transport_exception");
    return {};
  }
}

std::vector<EpgDesc> CoaxClient::epg(const std::string& lineupId, std::uint32_t channelUid,
                                     std::int64_t startEpoch, std::int64_t endEpoch)
{
  m_diagnostics = ParseDiagnostics{};
  try
  {
    const std::string url = strip_trailing_slashes(m_baseUrl) + "/pvr/v1/lineups/" +
                            encode_path_segment(lineupId) + "/epg?channel=" +
                            std::to_string(channelUid) + "&start=" +
                            std::to_string(startEpoch) + "&end=" +
                            std::to_string(endEpoch);
    const HttpResponse resp = m_transport.get(url, {});
    if (resp.status < 200 || resp.status >= 300)
    {
      m_diagnostics.notes.push_back("http_status:" + std::to_string(resp.status));
      return {};
    }
    return parse_epg_json(resp.body, m_diagnostics);
  }
  catch (...)
  {
    m_diagnostics.notes.push_back("transport_exception");
    return {};
  }
}

std::optional<StreamDesc> CoaxClient::stream(const std::string& lineupId,
                                             std::uint32_t channelUid, const std::string& drm)
{
  m_diagnostics = ParseDiagnostics{};
  try
  {
    const std::string url = strip_trailing_slashes(m_baseUrl) + "/pvr/v1/lineups/" +
                            encode_path_segment(lineupId) + "/channels/" +
                            std::to_string(channelUid) + "/stream?drm=" +
                            encode_path_segment(drm);
    const HttpResponse resp = m_transport.get(url, {});
    if (resp.status < 200 || resp.status >= 300)
    {
      m_diagnostics.notes.push_back("http_status:" + std::to_string(resp.status));
      return std::nullopt;
    }
    StreamDesc out;
    if (!parse_stream_json(resp.body, out, m_diagnostics))
      return std::nullopt;
    return out;
  }
  catch (...)
  {
    m_diagnostics.notes.push_back("transport_exception");
    return std::nullopt;
  }
}

Capabilities CoaxClient::capabilities()
{
  m_diagnostics = ParseDiagnostics{};
  try
  {
    const std::string url = strip_trailing_slashes(m_baseUrl) + "/pvr/v1/capabilities";
    const HttpResponse resp = m_transport.get(url, {});
    if (resp.status < 200 || resp.status >= 300)
    {
      m_diagnostics.notes.push_back("http_status:" + std::to_string(resp.status));
      return Capabilities{};
    }
    return parse_capabilities_json(resp.body, m_diagnostics);
  }
  catch (...)
  {
    m_diagnostics.notes.push_back("transport_exception");
    return Capabilities{};
  }
}

} // namespace coax::core
