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
    // (when the instance carries any) win.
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
      m_loginRefused = false;
      m_deadUntil = 0;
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
      m_loginRefused = false;
      m_deadUntil = 0;
      m_transport.clearSession();
      m_cacheValid = false;
      return ADDON_STATUS_OK;
    }
    if (settingName == "password")
    {
      m_password = settingValue.GetString();
      m_loginBase.clear();
      m_loginRetry = 0;
      m_loginRefused = false;
      m_deadUntil = 0;
      m_transport.clearSession();
      m_cacheValid = false;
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
  if (m_loginRefused || (m_loginRetry != 0 && now < m_loginRetry))
    return false;
  const int status = m_transport.login(base, m_username, m_password);
  if (status >= 200 && status < 300)
  {
    m_loginBase = base;
    m_loginRetry = 0;
    return true;
  }
  m_loginBase.clear();
  if (status == 401 || status == 403)
  {
    // Wrong name or password, or no accounts yet: asking again cannot work, and every try counts toward coax's
    // lockout of this address.
    m_loginRefused = true;
    ::kodi::Log(ADDON_LOG_ERROR,
                "pvr.coax: coax refused the sign-in (HTTP %d); not trying again until the URL, username or "
                "password is changed",
                status);
  }
  else
    m_loginRetry = now + (status == 429 ? 900 : 30);   // 429: locked out for 15 minutes; else one try per 30 s
  return false;
}

// A request answered 401 says the kept session is gone; ask for a new one once. The account credentials only ever go
// to the server the user configured: a base found by mDNS is answered by whoever wins the race on the LAN, and coax
// lets a LAN client in without a sign-in anyway. The backoff of a failed sign-in stays (a wrong password is not
// tried on every poll), and a session that worked a moment ago has a zero deadline, so it is renewed at once.
bool CInstanceCoax::renewSessionLocked(const std::string& base)
{
  if (m_baseFromDiscovery || (m_username.empty() && m_password.empty()))
    return false;
  m_transport.clearSession();
  m_loginBase.clear();
  return loginLocked(base);
}

// After every request: only "nothing answered" (no HTTP status at all) says the server is gone. An HTTP error or a
// note about one field came from a live server and changes nothing here. A dead server fails every call at once for
// 30 s, and a discovered address (a new DHCP lease) is forgotten and looked for again; the address from the setting
// is the user's and is never dropped.
void CInstanceCoax::noteFetchLocked(const core::ParseDiagnostics& diag)
{
  if (!hasHttpStatusNote(diag, "0") &&
      std::find(diag.notes.begin(), diag.notes.end(), "transport_exception") == diag.notes.end())
    return;
  m_deadUntil = std::time(nullptr) + 30;
  if (!m_baseFromDiscovery)
    return;
  m_discoveredUrl.clear();
  m_discoveryRetry = m_deadUntil;
  m_baseFromDiscovery = false;
}

bool CInstanceCoax::resolveConnectionLocked(std::string& base, std::string& lineup)
{
  const std::time_t now = std::time(nullptr);
  if (now < m_deadUntil)
    return false;
  base = core::strip_trailing_slashes(m_serverUrl);
  m_baseFromDiscovery = false;
  if (base.empty())
  {
    m_baseFromDiscovery = true;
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
      {
        m_discoveryRetry = now + 30;   // do not stall every poll while no coax answers
        ::kodi::Log(ADDON_LOG_WARNING,
                    "pvr.coax: no Coax server URL set and no local coax found by mDNS; set Server URL");
      }
    }
    if (base.empty())
      return false;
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
      noteFetchLocked(diag);
      m_autoLineup.clear();
      if (diag.failed)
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
    if (m_lineupLogged != base + " " + lineup)
    {
      m_lineupLogged = base + " " + lineup;
      ::kodi::Log(ADDON_LOG_INFO, "pvr.coax: using lineup '%s' on %s", lineup.c_str(), base.c_str());
    }
  }
  return true;
}

// The cached stream entry with the session cookie that is current now, as playback properties are built from it. The
// cookie is not kept in the cache: a renewed session (a 401 on the guide) or a change of account would otherwise
// leave playback sending the old one.
core::StreamDesc CInstanceCoax::withSessionLocked(const core::StreamDesc& stream)
{
  core::StreamDesc out = stream;
  const std::string cookie = m_transport.cookie();
  // Only a stream coax itself serves: a provider's manifest never sees the coax session.
  if (!cookie.empty() && core::is_own_stream(out, m_channelsBase))
    out.headers["Cookie"] = cookie;
  return out;
}

bool CInstanceCoax::fetchChannelsLocked()
{
  m_channelsChecked = std::time(nullptr);
  m_cacheValid = false;
  // The lineup picked for an empty Lineup ID is read again with every channel list: the one picked before may have
  // been turned off in coax since (it would answer an empty list for good).
  m_autoLineup.clear();
  std::string base, lineup;
  if (!resolveConnectionLocked(base, lineup))
    return false;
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
  noteFetchLocked(diag);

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

  // A failed fetch (no answer, an HTTP error, an unreadable body) keeps the list from the last good one and leaves
  // the cache invalid, so the next ensure asks again. A note about one field of one channel is not a failure.
  if (diag.failed)
    return false;

  m_channels = std::move(channels);
  for (auto& ch : m_channels)
    core::rewrite_stream_url(ch.stream, base);
  m_channelsBase = base;
  m_streamByUid.clear();
  for (const auto& ch : m_channels)
    m_streamByUid[ch.uid] = ch.stream;
  m_cacheValid = true;
  return true;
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
    if (!ensureChannelsLocked())
      return PVR_ERROR_SERVER_ERROR;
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
    // Kodi-initiated (re)load: always fetch fresh. A failed fetch is
    // an error, never "no channels": Kodi keeps the channels it has
    // for a client that failed, and removes them for an empty answer.
    if (!fetchChannelsLocked())
      return PVR_ERROR_SERVER_ERROR;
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
    if (!ensureChannelsLocked())
      return PVR_ERROR_SERVER_ERROR;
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
    if (!ensureChannelsLocked())
      return PVR_ERROR_SERVER_ERROR;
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
    if (!ensureChannelsLocked())
      return PVR_ERROR_SERVER_ERROR;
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

    const core::TranslatedStream translated = core::translate(withSessionLocked(it->second), kCoaxTarget);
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
    // Kodi reloads channels only at its start or when asked to, and coax's list moves (game channels come and go,
    // numbers change). Guide requests arrive on Kodi's own schedule, so they double as the check: at most one
    // channel fetch per 5 minutes, and Kodi is asked to reload only when the list really changed.
    if (std::time(nullptr) - m_channelsChecked > 300)
    {
      const std::vector<core::ChannelDesc> before = m_channels;
      const auto same = [](const core::ChannelDesc& a, const core::ChannelDesc& b) {
        return a.uid == b.uid && a.number == b.number && a.name == b.name && a.groups == b.groups;
      };
      if (fetchChannelsLocked() &&
          !std::equal(before.begin(), before.end(), m_channels.begin(), m_channels.end(), same))
      {
        ::kodi::Log(ADDON_LOG_INFO, "pvr.coax: the channel list changed in coax; asking Kodi to reload it");
        TriggerChannelUpdate();
        TriggerChannelGroupsUpdate();
      }
    }
    std::string base, lineup;
    if (!resolveConnectionLocked(base, lineup))
      return PVR_ERROR_SERVER_ERROR;
    // coax refuses a window over 14 days (HTTP 400); Kodi's past + future guide days can add up to more.
    const std::int64_t from = static_cast<std::int64_t>(start);
    const std::int64_t to = std::min(static_cast<std::int64_t>(end), from + 14 * 86400);
    const auto fetch = [&]() {
      core::CoaxClient client(base, m_transport);
      std::vector<core::EpgDesc> got =
          client.epg(lineup, static_cast<std::uint32_t>(channelUid), from, to);
      return std::make_pair(std::move(got), client.diagnostics());
    };
    auto [entries, diag] = fetch();
    if (hasHttpStatusNote(diag, "401") && renewSessionLocked(base))
      std::tie(entries, diag) = fetch();   // the kept session expired: renewed once, then the EPG again
    logDiagnostics(diag, "epg");
    noteFetchLocked(diag);
    if (diag.failed)
      return PVR_ERROR_SERVER_ERROR;   // not "no programs": Kodi asks again later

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
