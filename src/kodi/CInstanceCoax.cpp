// SPDX-License-Identifier: GPL-2.0-or-later
// Kodi PVR adapter implementation (Plan B B3). See CInstanceCoax.h
// for the header-verified API facts and the Omega/Piers detection.
//
// Invariants held here:
//  * Every CoaxClient call runs under m_mutex (the core client is
//    not thread-safe) and its diagnostics() snapshot is consumed
//    (logged) immediately after the call — never discarded.
//  * No exception crosses the Kodi ABI boundary: every override
//    body is wrapped in try/catch(...). HTTP errors and malformed
//    bodies are empty results plus a Kodi log line (the core
//    already converts them to empty + diagnostic notes).
//  * Recordings/timers/stream-handling are NOT stubbed: their
//    CInstancePVRClient defaults return PVR_ERROR_NOT_IMPLEMENTED,
//    which is correct while the matching capabilities stay off.

#include "CInstanceCoax.h"

#include <algorithm>
#include <ctime>
#include <string>
#include <tuple>
#include <utility>

namespace coax::kodi
{

CInstanceCoax::CInstanceCoax(const ::kodi::addon::IInstanceInfo& instance)
  : CInstancePVRClient(instance)
{
  try
  {
    // Defaults mirror resources/instance-settings.xml; the setting values
    // (when the instance carries any) win. api_token is deliberately
    // not read: reserved and unused in v1 (sent nowhere).
    m_serverUrl = GetInstanceSettingString("server_url", m_serverUrl);
    m_lineupId = GetInstanceSettingString("lineup_id", m_lineupId);
    m_username = GetInstanceSettingString("username", m_username);
    m_password = GetInstanceSettingString("password", m_password);
  }
  catch (...)
  {
    // Keep the member defaults; a later SetInstanceSetting can
    // still correct them. Construction must not throw out of
    // CreateInstance into the Kodi loader.
  }
}

ADDON_STATUS CInstanceCoax::SetInstanceSetting(const std::string& settingName,
                                               const ::kodi::addon::CSettingValue& settingValue)
{
  try
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (settingName == "server_url")
    {
      m_serverUrl = settingValue.GetString();
      m_discoveredUrl.clear();
      m_loginBase.clear();
      m_loginRetry = 0;
      m_discoveryRetry = 0;
      m_transport.clearSession();
      m_cacheValid = false;
      return ADDON_STATUS_OK;
    }
    if (settingName == "lineup_id")
    {
      m_lineupId = settingValue.GetString();
      m_autoLineup.clear();
      m_cacheValid = false;
      m_lineup404Logged = false;
      return ADDON_STATUS_OK;
    }
    if (settingName == "username")
    {
      m_username = settingValue.GetString();
      m_loginBase.clear();
      m_loginRetry = 0;
      m_transport.clearSession();
      m_cacheValid = false;
      return ADDON_STATUS_OK;
    }
    if (settingName == "password")
    {
      m_password = settingValue.GetString();
      m_loginBase.clear();
      m_loginRetry = 0;
      m_transport.clearSession();
      m_cacheValid = false;
      return ADDON_STATUS_OK;
    }
    if (settingName == "api_token")
    {
      // Reserved, unused in v1: accept the setting, store nothing,
      // send it nowhere.
      return ADDON_STATUS_OK;
    }
    return ADDON_STATUS_UNKNOWN;
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_ERROR, "pvr.coax: SetInstanceSetting('%s') exception swallowed",
              settingName.c_str());
    return ADDON_STATUS_UNKNOWN;
  }
}

PVR_ERROR CInstanceCoax::GetCapabilities(::kodi::addon::PVRCapabilities& capabilities)
{
  try
  {
    // TV + EPG + channel groups ONLY (Plan B B3/v1). Every other
    // capability stays at its default (off); recordings/timers need
    // no stubs for that. The server's /capabilities payload is not
    // consulted here: TV/EPG/groups are unconditional in v1, and
    // DRM handling is per-channel data (translator), not a
    // capability gate.
    capabilities.SetSupportsTV(true);
    capabilities.SetSupportsEPG(true);
    capabilities.SetSupportsChannelGroups(true);
    return PVR_ERROR_NO_ERROR;
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_ERROR, "pvr.coax: GetCapabilities exception swallowed");
    return PVR_ERROR_SERVER_ERROR;
  }
}

PVR_ERROR CInstanceCoax::GetBackendName(std::string& name)
{
  try
  {
    name = "Coax";
    return PVR_ERROR_NO_ERROR;
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_ERROR, "pvr.coax: GetBackendName exception swallowed");
    return PVR_ERROR_SERVER_ERROR;
  }
}

PVR_ERROR CInstanceCoax::GetBackendVersion(std::string& version)
{
  try
  {
    // The /pvr/v1 capabilities payload carries no server version in
    // v1, so this is the addon's own v1 wire version, not firmware
    // detection. Revisit if Plan A adds a version field.
    version = "1.0.0";
    return PVR_ERROR_NO_ERROR;
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_ERROR, "pvr.coax: GetBackendVersion exception swallowed");
    return PVR_ERROR_SERVER_ERROR;
  }
}

bool CInstanceCoax::hasHttpStatusNote(const core::ParseDiagnostics& diag, const char* status)
{
  const std::string wanted = std::string("http_status:") + status;
  return std::any_of(diag.notes.begin(), diag.notes.end(),
                     [&wanted](const std::string& note) { return note == wanted; });
}

void CInstanceCoax::logDiagnostics(const core::ParseDiagnostics& diag, const char* what)
{
  for (const auto& note : diag.notes)
    ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: %s: %s", what, note.c_str());
}

bool CInstanceCoax::loginLocked(const std::string& base)
{
  const std::time_t now = std::time(nullptr);
  if (m_loginRetry != 0 && now < m_loginRetry)
    return false;
  if (m_transport.login(base, m_username, m_password))
  {
    m_loginBase = base;
    m_loginRetry = 0;
    return true;
  }
  m_loginBase.clear();
  m_loginRetry = now + 30;   // one attempt per 30 s while sign-in fails
  return false;
}

// A request answered 401 says the kept session is gone; ask for a new one once. The account credentials only ever go
// to the server the user configured: a base found by mDNS is answered by whoever wins the race on the LAN, and coax
// lets a LAN client in without a sign-in anyway. The 30 s backoff of a failed sign-in stays (a wrong password is not
// tried on every poll), and a session that worked a moment ago has a zero deadline, so it is renewed at once.
bool CInstanceCoax::renewSessionLocked(const std::string& base)
{
  if (m_baseFromDiscovery || (m_username.empty() && m_password.empty()))
    return false;
  m_transport.clearSession();
  m_loginBase.clear();
  return loginLocked(base);
}

// A discovered address that stopped answering (a new DHCP lease) is forgotten, and looked for again after 30 s.
// The address from the setting is the user's and is never dropped; a fetch that answered cleanly changes nothing.
void CInstanceCoax::dropDeadDiscoveryLocked(bool fetchOk)
{
  if (fetchOk || !m_baseFromDiscovery)
    return;
  m_discoveredUrl.clear();
  m_discoveryRetry = std::time(nullptr) + 30;
  m_baseFromDiscovery = false;
}

bool CInstanceCoax::resolveConnectionLocked(std::string& base, std::string& lineup)
{
  base = m_serverUrl;
  while (!base.empty() && base.back() == '/')
    base.pop_back();
  m_baseFromDiscovery = false;
  if (base.empty())
  {
    m_baseFromDiscovery = true;
    const std::time_t now = std::time(nullptr);
    if (!m_discoveredUrl.empty() && m_discoveryRetry == 0)
      base = m_discoveredUrl;
    else if (m_discoveryRetry == 0 || now >= m_discoveryRetry)
    {
      m_discoveredUrl = discoverCoaxUrl();
      if (!m_discoveredUrl.empty())
      {
        base = m_discoveredUrl;
        m_discoveryRetry = 0;
      }
      else
        m_discoveryRetry = now + 30;   // do not stall every poll while no coax answers
    }
    if (base.empty())
    {
      ::kodi::Log(ADDON_LOG_WARNING,
                  "pvr.coax: no Coax server URL set and no local coax found by mDNS; set Server URL");
      return false;
    }
  }
  // Credentials go only to the server the user configured, never to one an mDNS answer named.
  if (!m_baseFromDiscovery && (!m_username.empty() || !m_password.empty()) && m_loginBase != base)
    loginLocked(base);
  else if (m_username.empty() && m_password.empty() && !m_loginBase.empty())
  {
    m_transport.clearSession();
    m_loginBase.clear();
  }
  lineup = m_lineupId;
  if (lineup.empty())
  {
    if (m_autoLineupBase != base || m_autoLineup.empty())
    {
      const auto fetchLineups = [&]() {
        core::CoaxClient client(base, m_transport);
        std::vector<core::LineupDesc> got = client.lineups();
        return std::make_pair(std::move(got), client.diagnostics());
      };
      auto [lineups, diag] = fetchLineups();
      if (hasHttpStatusNote(diag, "401") && renewSessionLocked(base))
        std::tie(lineups, diag) = fetchLineups();   // the kept session expired: renew it once, then retry
      logDiagnostics(diag, "lineups");
      dropDeadDiscoveryLocked(diag.notes.empty());
      m_autoLineup.clear();
      if (!diag.notes.empty())
      {
        ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: could not read the lineup list from %s", base.c_str());
      }
      else
      {
        for (const auto& item : lineups)
          if (item.enabled)
          {
            m_autoLineup = item.id;
            break;
          }
        if (m_autoLineup.empty() && !lineups.empty())
          m_autoLineup = lineups.front().id;
        m_autoLineupBase = base;
      }
    }
    lineup = m_autoLineup;
    if (lineup.empty())
      return false;
    ::kodi::Log(ADDON_LOG_INFO, "pvr.coax: using lineup '%s' on %s", lineup.c_str(), base.c_str());
  }
  return true;
}

void CInstanceCoax::rewriteStreamLocked(core::StreamDesc& stream, const std::string& base)
{
  if (stream.url.empty() || base.empty())
    return;
  const std::size_t scheme = stream.url.find("://");
  if (scheme == std::string::npos)
    return;
  const std::size_t slash = stream.url.find('/', scheme + 3);
  if (slash == std::string::npos)
    return;
  const std::string path = stream.url.substr(slash);
  if (path.compare(0, 8, "/stream/") != 0)
    return;   // provider DRM URLs stay verbatim
  stream.url = base + path;
}

// The cached stream entry with the session cookie that is current now, as playback properties are built from it. The
// cookie is not kept in the cache: a renewed session (a 401 on the guide) or a change of account would otherwise
// leave playback sending the old one.
core::StreamDesc CInstanceCoax::withSessionLocked(const core::StreamDesc& stream)
{
  core::StreamDesc out = stream;
  const std::string cookie = m_transport.cookie();
  if (!cookie.empty() && out.url.find("/stream/") != std::string::npos)
    out.headers["Cookie"] = cookie;
  return out;
}

bool CInstanceCoax::fetchChannelsLocked()
{
  std::string base, lineup;
  if (!resolveConnectionLocked(base, lineup))
  {
    m_channels.clear();
    m_streamByUid.clear();
    m_cacheValid = false;
    return false;
  }
  // A fresh CoaxClient per fetch: its base URL is fixed at
  // construction in core, while server_url is a mutable setting.
  core::ParseDiagnostics diag;
  std::vector<core::ChannelDesc> channels;
  const auto fetch = [&]() {
    core::CoaxClient client(base, m_transport);
    channels = client.channels(lineup);
    diag = client.diagnostics();
  };
  fetch();
  if (hasHttpStatusNote(diag, "401") && renewSessionLocked(base))
    fetch();   // the kept session expired: renewed once, then the fetch again
  logDiagnostics(diag, "channels");
  dropDeadDiscoveryLocked(diag.notes.empty());

  const bool saw404 = hasHttpStatusNote(diag, "404");
  if (saw404 && !m_lineup404Logged)
  {
    // Verify-at-connect: a bad lineup_id must surface once, loudly,
    // not on every poll. Cleared by any non-404 fetch or a
    // lineup_id setting change.
    ::kodi::Log(ADDON_LOG_ERROR,
              "pvr.coax: lineup '%s' not found at %s (HTTP 404); check the lineup_id setting",
              lineup.c_str(), base.c_str());
    m_lineup404Logged = true;
  }
  if (!saw404)
    m_lineup404Logged = false;

  m_channels = std::move(channels);
  for (auto& ch : m_channels)
    rewriteStreamLocked(ch.stream, base);
  m_streamByUid.clear();
  for (const auto& ch : m_channels)
    m_streamByUid[ch.uid] = ch.stream;

  // Known-good cache <=> no diagnostics at all: any HTTP-status
  // note (a 404 included) or parse note on a 200 (payload was not
  // the pinned shape) leaves the cache invalid, so the next ensure
  // retries instead of serving an empty/stale lineup forever.
  m_cacheValid = diag.notes.empty();
  return m_cacheValid;
}

bool CInstanceCoax::ensureChannelsLocked()
{
  if (m_cacheValid)
    return true;
  return fetchChannelsLocked();
}

std::vector<std::string> CInstanceCoax::groupNamesLocked() const
{
  std::vector<std::string> names;
  for (const auto& ch : m_channels)
  {
    for (const auto& group : ch.groups)
    {
      if (std::find(names.begin(), names.end(), group) == names.end())
        names.push_back(group);
    }
  }
  return names;
}

PVR_ERROR CInstanceCoax::GetChannelsAmount(int& amount)
{
  try
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    ensureChannelsLocked();
    amount = static_cast<int>(m_channels.size());
    return PVR_ERROR_NO_ERROR;
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_ERROR, "pvr.coax: GetChannelsAmount exception swallowed");
    return PVR_ERROR_SERVER_ERROR;
  }
}

PVR_ERROR CInstanceCoax::GetChannels(bool radio, ::kodi::addon::PVRChannelsResultSet& results)
{
  try
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    // Kodi-initiated (re)load: always fetch fresh, then serve the
    // cache. On HTTP error the cache is empty and Kodi shows an
    // empty channel list; PVR_ERROR_NO_ERROR with zero results is
    // the documented shape (verify-at-connect 404 included).
    fetchChannelsLocked();
    if (!radio)
    {
      for (const auto& ch : m_channels)
      {
        const core::NumberParts num = core::parse_number(ch.number);
        if (num.diagnostic)
        {
          ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: channel uid=%u has unparsable number '%s'",
                    ch.uid, ch.number.c_str());
        }
        ::kodi::addon::PVRChannel channel;
        channel.SetUniqueId(ch.uid); // uint32_t -> unsigned int (both majors)
        channel.SetIsRadio(false);
        channel.SetChannelNumber(num.major);
        channel.SetSubChannelNumber(num.minor);
        channel.SetChannelName(ch.name);
        if (!ch.logo.empty())
          channel.SetIconPath(ch.logo);
        results.Add(channel);
      }
    }
    return PVR_ERROR_NO_ERROR;
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_ERROR, "pvr.coax: GetChannels exception swallowed");
    return PVR_ERROR_SERVER_ERROR;
  }
}

PVR_ERROR CInstanceCoax::GetChannelGroupsAmount(int& amount)
{
  try
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    ensureChannelsLocked();
    amount = static_cast<int>(groupNamesLocked().size());
    return PVR_ERROR_NO_ERROR;
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_ERROR, "pvr.coax: GetChannelGroupsAmount exception swallowed");
    return PVR_ERROR_SERVER_ERROR;
  }
}

PVR_ERROR CInstanceCoax::GetChannelGroups(bool radio,
                                          ::kodi::addon::PVRChannelGroupsResultSet& results)
{
  try
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    ensureChannelsLocked();
    if (!radio)
    {
      const std::vector<std::string> names = groupNamesLocked();
      for (size_t i = 0; i < names.size(); ++i)
      {
        ::kodi::addon::PVRChannelGroup group;
        group.SetGroupName(names[i]);
        group.SetIsRadio(false);
        // 1-based: position 0 means "backend does not support
        // sorting" in the dev-kit docs; first-appearance order is
        // the sort we synthesize from groups[].
        group.SetPosition(static_cast<unsigned int>(i + 1));
        results.Add(group);
      }
    }
    return PVR_ERROR_NO_ERROR;
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_ERROR, "pvr.coax: GetChannelGroups exception swallowed");
    return PVR_ERROR_SERVER_ERROR;
  }
}

PVR_ERROR CInstanceCoax::GetChannelGroupMembers(
    const ::kodi::addon::PVRChannelGroup& group,
    ::kodi::addon::PVRChannelGroupMembersResultSet& results)
{
  try
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    ensureChannelsLocked();
    const std::string wanted = group.GetGroupName();
    for (const auto& ch : m_channels)
    {
      if (std::find(ch.groups.begin(), ch.groups.end(), wanted) == ch.groups.end())
        continue;
      const core::NumberParts num = core::parse_number(ch.number);
      ::kodi::addon::PVRChannelGroupMember member;
      member.SetGroupName(wanted);
      member.SetChannelUniqueId(ch.uid);
      member.SetChannelNumber(num.major);
      member.SetSubChannelNumber(num.minor);
      results.Add(member);
    }
    return PVR_ERROR_NO_ERROR;
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_ERROR, "pvr.coax: GetChannelGroupMembers exception swallowed");
    return PVR_ERROR_SERVER_ERROR;
  }
}

#if COAX_PVR_PIERS_HEADERS
PVR_ERROR CInstanceCoax::GetChannelStreamProperties(
    const ::kodi::addon::PVRChannel& channel,
    PVR_SOURCE /*source*/,
    std::vector<::kodi::addon::PVRStreamProperty>& properties)
#else
PVR_ERROR CInstanceCoax::GetChannelStreamProperties(
    const ::kodi::addon::PVRChannel& channel,
    std::vector<::kodi::addon::PVRStreamProperty>& properties)
#endif
{
  try
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    const unsigned int uid = channel.GetUniqueId();
    auto it = m_streamByUid.find(uid);
    if (it == m_streamByUid.end())
    {
      // One refetch on a cache miss (Kodi may ask before any
      // GetChannels, or after a long idle), then give up.
      fetchChannelsLocked();
      it = m_streamByUid.find(uid);
    }
    if (it == m_streamByUid.end())
    {
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: stream properties for unknown channel uid=%u", uid);
      return PVR_ERROR_FAILED;
    }

    // The listed stream, with the session that is current now.
    core::StreamDesc stream = withSessionLocked(it->second);
#if COAX_KODI_TARGET == 9 && defined(__APPLE__)
    // Kodi's AVPlayer plays FairPlay on Apple devices. Its license data
    // lasts minutes, so coax hands it out per tune, not in the channel
    // list. Only a DRM answer replaces the listed stream: that one is the
    // service's own URL and never carries the coax session. Any failure
    // plays the listed stream.
    {
      std::string base, lineup;
      if (resolveConnectionLocked(base, lineup))
      {
        core::CoaxClient client(base, m_transport);
        auto live = client.stream(lineup, uid, "fairplay");
        if (live && live->drm.has_value())
          stream = std::move(*live);
        logDiagnostics(client.diagnostics(), "stream");
      }
    }
#endif
    const core::TranslatedStream translated = core::translate(stream, kCoaxTarget);
    for (const auto& note : translated.diagnostics)
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: translate uid=%u: %s", uid, note.c_str());

    if (translated.properties.empty())
    {
      // Empty stream URL (core already diagnosed it): Kodi cannot
      // play a property-less channel, so report failure rather
      // than NO_ERROR with nothing.
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: channel uid=%u produced no stream properties", uid);
      return PVR_ERROR_FAILED;
    }
    for (const auto& [name, value] : translated.properties)
      properties.emplace_back(name, value);
    return PVR_ERROR_NO_ERROR;
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_ERROR, "pvr.coax: GetChannelStreamProperties exception swallowed");
    return PVR_ERROR_SERVER_ERROR;
  }
}

PVR_ERROR CInstanceCoax::GetEPGForChannel(int channelUid, time_t start, time_t end,
                                          ::kodi::addon::PVREPGTagsResultSet& results)
{
  try
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    // Fresh client per call (see fetchChannelsLocked): diagnostics
    // belong to exactly this fetch and the setting URL is current.
    std::string base, lineup;
    if (!resolveConnectionLocked(base, lineup))
      return PVR_ERROR_NO_ERROR;
    const auto fetch = [&]() {
      core::CoaxClient client(base, m_transport);
      std::vector<core::EpgDesc> got = client.epg(
          lineup, static_cast<std::uint32_t>(channelUid),
          static_cast<std::int64_t>(start), static_cast<std::int64_t>(end));
      return std::make_pair(std::move(got), client.diagnostics());
    };
    auto [entries, diag] = fetch();
    if (hasHttpStatusNote(diag, "401") && renewSessionLocked(base))
      std::tie(entries, diag) = fetch();   // the kept session expired: renewed once, then the EPG again
    logDiagnostics(diag, "epg");
    dropDeadDiscoveryLocked(diag.notes.empty());

    unsigned int skippedZeroUid = 0;
    for (const auto& entry : entries)
    {
      if (entry.epgUid == 0)
      {
        // EPG_TAG_INVALID_UID (0): Kodi requires broadcast uids
        // greater than it. Core keeps such entries, so drop here.
        ++skippedZeroUid;
        continue;
      }
      ::kodi::addon::PVREPGTag tag;
      tag.SetUniqueBroadcastId(entry.epgUid);
      tag.SetUniqueChannelId(entry.channelUid != 0
                                 ? entry.channelUid
                                 : static_cast<unsigned int>(channelUid));
      tag.SetTitle(entry.title);
      tag.SetStartTime(static_cast<time_t>(entry.start)); // epoch seconds / time_t
      tag.SetEndTime(static_cast<time_t>(entry.end));
      tag.SetPlotOutline(entry.subtitle);
      tag.SetPlot(entry.plot);
      tag.SetYear(entry.year);
      // Wire 0 means "unknown": the dev-kit sentinel is -1
      // (EPG_TAG_INVALID_SERIES_EPISODE, verified both majors).
      // String "s.e" episodes, if ever sent, are already split
      // into these ints by the core parser (Plan A sends ints).
      tag.SetSeriesNumber(entry.season == 0 ? EPG_TAG_INVALID_SERIES_EPISODE : entry.season);
      tag.SetEpisodeNumber(entry.episode == 0 ? EPG_TAG_INVALID_SERIES_EPISODE : entry.episode);
      tag.SetEpisodePartNumber(EPG_TAG_INVALID_SERIES_EPISODE);
      results.Add(tag);
    }
    if (skippedZeroUid > 0)
    {
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: dropped %u EPG entries with epg_uid 0 for channel %d",
                skippedZeroUid, channelUid);
    }
    return PVR_ERROR_NO_ERROR;
  }
  catch (...)
  {
    ::kodi::Log(ADDON_LOG_ERROR, "pvr.coax: GetEPGForChannel exception swallowed");
    return PVR_ERROR_SERVER_ERROR;
  }
}

} // namespace coax::kodi
