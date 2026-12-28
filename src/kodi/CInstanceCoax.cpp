// SPDX-License-Identifier: GPL-2.0-or-later
// Kodi PVR adapter implementation (Plan B B3). See CInstanceCoax.h
// for the header-verified API facts and the Omega/Piers detection.
//
// Invariants held here:
//  * Every CoaxClient call runs under m_mutex (the core client is
//    not thread-safe) and its diagnostics() snapshot is consumed
//    (logged) immediately after the call — never discarded.
//  * No exception crosses the Kodi ABI boundary: every override
//    body is wrapped in try/catch(...). A failed fetch is an error
//    plus a Kodi log line, never an empty result.
//  * Recordings/timers/stream-handling are NOT stubbed: their
//    CInstancePVRClient defaults return PVR_ERROR_NOT_IMPLEMENTED,
//    which is correct while the matching capabilities stay off.

#include "CInstanceCoax.h"

#include <kodi/Filesystem.h>
#include <kodi/General.h>
#include <kodi/Network.h>

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

#include <algorithm>
#include <ctime>
#include <string>
#include <utility>

namespace coax::kodi
{
namespace
{

core::Player playerOfThisKodi()
{
  core::Player player;
  player.target = kCoaxTarget;
#if defined(__APPLE__)
  player.fairplay = kCoaxTarget == core::Target::Piers;
#endif
#if defined(__APPLE__) && TARGET_OS_IPHONE
  player.widevine = false;
#elif !defined(__ANDROID__) // Android has its own
#if defined(_WIN32)
  const char* const library = "widevinecdm.dll";
#elif defined(__APPLE__)
  const char* const library = "libwidevinecdm.dylib";
#else
  const char* const library = "libwidevinecdm.so";
#endif
  // Where inputstream.adaptive looks unless its own setting says otherwise.
  player.widevine = ::kodi::vfs::FileExists(std::string("special://home/cdm/") + library);
#endif
  return player;
}

std::string readFile(const std::string& path)
{
  std::string out;
  ::kodi::vfs::CFile file;
  if (!::kodi::vfs::FileExists(path) || !file.OpenFile(path))
    return out;
  char buffer[1024];
  for (ssize_t got = 0; (got = file.Read(buffer, sizeof(buffer))) > 0 && out.size() < 65536;)
    out.append(buffer, static_cast<size_t>(got));
  return out;
}

} // namespace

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
    m_typed = {{"server_url", m_serverUrl}, {"lineup_id", m_lineupId}, {"username", m_username}, {"password", m_password}};

    // A file and not a setting: Kodi answers a saved setting by calling SetInstanceSetting, under m_mutex here.
    // GetUserPath() ends in a slash and GetUserPath(name) adds another. Kodi writes to "//" but does not open it for
    // reading, so the stored sign-in was never read back and every start made a new device in coax.
    const std::string folder = ::kodi::addon::GetUserPath();
    const std::string path =
        folder + "signin-" + std::to_string(instance.GetNumber()) + ".json";
    m_session.deviceName = core::device_name(::kodi::network::GetHostname());
    m_session.save = [folder, path](const core::SavedToken& saved) {
      if (saved.token.empty())
      {
        if (::kodi::vfs::FileExists(path))
          ::kodi::vfs::DeleteFile(path);
        return;
      }
      ::kodi::vfs::CreateDirectory(folder);
      const std::string body = core::saved_token_json(saved);
      ::kodi::vfs::CFile file;
      if (!file.OpenFileForWrite(path, true) ||
          file.Write(body.data(), body.size()) != static_cast<ssize_t>(body.size()))
        ::kodi::Log(ADDON_LOG_WARNING,
                    "pvr.coax: could not store the sign-in; the next start of Kodi signs in again");
    };
    m_session.log = [](bool attention, const std::string& text) {
      ::kodi::Log(attention ? ADDON_LOG_ERROR : ADDON_LOG_INFO, "pvr.coax: %s", text.c_str());
      if (attention)
        ::kodi::QueueNotification(QUEUE_ERROR, "Coax", text);
    };
    m_session.restore(core::parse_saved_token(readFile(path)));
    m_session.configure(m_serverUrl, m_username, m_password);
    m_events.start();
    AddMenuHook(::kodi::addon::PVRMenuhook(1, 30700, PVR_MENUHOOK_SETTING));
    AddMenuHook(::kodi::addon::PVRMenuhook(2, 30700, PVR_MENUHOOK_CHANNEL));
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
    const auto typed = m_typed.find(settingName);
    if (typed == m_typed.end())
      return ADDON_STATUS_UNKNOWN;
    typed->second = settingValue.GetString();
    // Kodi sends every setting on every save, changed or not, in the order of instance-settings.xml. They count
    // together, at the last one: a request in between must not take the old account to the new server.
    if (settingName != "password")
      return ADDON_STATUS_OK;
    const bool server = m_typed["server_url"] != m_serverUrl;
    const bool lineup = m_typed["lineup_id"] != m_lineupId;
    const bool account = m_typed["username"] != m_username || m_typed["password"] != m_password;
    if (!server && !lineup && !account)
      return ADDON_STATUS_OK;
    m_serverUrl = m_typed["server_url"];
    m_lineupId = m_typed["lineup_id"];
    m_username = m_typed["username"];
    m_password = m_typed["password"];
    m_cacheValid = false;
    m_deadUntil = 0;
    m_discoveryRetry = 0;
    m_autoLineup.clear();
    m_lineup404Logged = false;
    m_session.configure(m_serverUrl, m_username, m_password);
    if (server || account) // a play on the old server or sign-in ends there
      m_events.endPlay();
    if (server)
    {
      m_events.forget();
      m_discoveredUrl.clear();
      m_guideOwed = true;
      // The other server's channels: the same uid is another channel here, and a failed fetch keeps the list it had.
      m_channels.clear();
      m_channelsBase.clear();
    }
    // Kodi asks for the guide only of channels it has, so after a first load that failed nothing else would ask again.
    m_reloadOwed = true;
    m_channelsChecked = 0;
    TriggerChannelUpdate(); // both only queue a job in Kodi
    TriggerChannelGroupsUpdate();
    return ADDON_STATUS_OK;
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
    // no stubs for that.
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
    // Never an error: Kodi gives up on a client that has no version, and coax may only be starting.
    version = "unknown";
    std::lock_guard<std::mutex> lock(m_mutex);
    std::string base;
    // Kodi loads the channels right after this: a miss here must not make that fail without a try.
    const std::time_t discoveryRetry = m_discoveryRetry;
    if (!resolveBaseLocked(base))
    {
      m_discoveryRetry = discoveryRetry;
      return PVR_ERROR_NO_ERROR;
    }
    core::CoaxClient client(base, m_transport); // not the session: this request carries no token
    const std::string got = client.server_version();
    logDiagnostics(client.diagnostics(), "server");
    if (!got.empty())
      version = got;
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
  m_cacheValid = false; // its stream addresses are the lost ones
}

bool CInstanceCoax::resolveBaseLocked(std::string& base)
{
  const std::time_t now = std::time(nullptr);
  if (now < m_deadUntil)
    return false;
  base = core::typed_server_url(m_serverUrl);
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
  return true;
}

bool CInstanceCoax::resolveConnectionLocked(std::string& base, std::string& lineup)
{
  if (!resolveBaseLocked(base))
    return false;
  lineup = m_lineupId;
  if (lineup.empty())
  {
    if (m_autoLineupBase != base || m_autoLineup.empty())
    {
      core::CoaxClient client(base, m_session);
      const std::vector<core::LineupDesc> lineups = client.lineups();
      const core::ParseDiagnostics diag = client.diagnostics();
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
  core::CoaxClient client(base, m_session);
  std::vector<core::ChannelDesc> channels = client.channels(lineup);
  const core::ParseDiagnostics diag = client.diagnostics();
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

  const auto same = [](const core::ChannelDesc& a, const core::ChannelDesc& b) {
    return a.uid == b.uid && a.number == b.number && a.name == b.name && a.groups == b.groups;
  };
  if (!std::equal(m_channels.begin(), m_channels.end(), channels.begin(), channels.end(), same))
    m_reloadOwed = true; // until GetChannels hands Kodi this list, whichever call fetched it
  m_channels = std::move(channels);
  m_channelsBase = base;
  m_cacheValid = true;
  return true;
}

bool CInstanceCoax::ensureChannelsLocked()
{
  if (m_cacheValid)
    return true;
  return fetchChannelsLocked();
}

const core::ChannelDesc* CInstanceCoax::findChannelLocked(unsigned int uid) const
{
  const auto it = std::find_if(m_channels.begin(), m_channels.end(),
                               [uid](const core::ChannelDesc& ch) { return ch.uid == uid; });
  return it == m_channels.end() ? nullptr : &*it;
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
      m_reloadOwed = false;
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
      // The same uid is another channel on another server, and Kodi would keep the guide it has until its next guide
      // update.
      if (m_guideOwed)
        for (const auto& ch : m_channels)
          TriggerEpgUpdate(ch.uid); // only queues a request in Kodi
      m_guideOwed = false;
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
    const std::int64_t tapped = PlayerEvents::now();
    std::lock_guard<std::mutex> lock(m_mutex);
    const unsigned int uid = channel.GetUniqueId();
    // An address found by mDNS changes with a DHCP lease, and a play that fails reports nothing back: ask it first.
    if (m_cacheValid && m_baseFromDiscovery)
    {
      core::CoaxClient client(m_channelsBase, m_transport);
      client.server_version();
      noteFetchLocked(client.diagnostics());
      if (!m_cacheValid)
        m_deadUntil = m_discoveryRetry = 0; // gone: look for it now, not in 30 s
    }
    const core::ChannelDesc* ch = findChannelLocked(uid);
    if (ch == nullptr || !m_cacheValid)
    {
      // One refetch on a cache miss (Kodi may ask before any
      // GetChannels, or after coax moved), then what there is.
      fetchChannelsLocked();
      ch = findChannelLocked(uid);
    }
    if (ch == nullptr)
    {
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: stream properties for unknown channel uid=%u", uid);
      return PVR_ERROR_FAILED;
    }

    // Only what fails here moves on to the next stream. What fails inside Kodi, m_events sees.
    core::Player player = playerOfThisKodi();
    const std::set<std::uint32_t> drmFailed = m_events.failed();
    player.drmFailed = &drmFailed;
    const core::TranslatedStream translated = core::play(*ch, m_channelsBase, m_session, player);
    // The sign-in is read after play(), which may have signed in.
    m_events.handed(uid, translated.fallback, translated.stream,
                    {m_channelsBase, m_session.authorization(m_channelsBase)}, tapped);
    ::kodi::Log(ADDON_LOG_INFO, "pvr.coax: play uid=%u '%s'%s", uid, ch->name.c_str(),
                translated.fallback ? ", protected with a clear fallback" : "");
    for (const auto& note : translated.diagnostics)
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: play uid=%u: skipped a stream: %s", uid, note.c_str());

    if (translated.properties.empty())
    {
      ::kodi::Log(ADDON_LOG_WARNING, "pvr.coax: channel uid=%u has no stream this Kodi can play", uid);
      ::kodi::QueueNotification(QUEUE_ERROR, "Coax", ch->name + ": no stream this Kodi can play");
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
      if (fetchChannelsLocked() && m_reloadOwed)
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
    constexpr std::int64_t kWindow = 14 * 86400;
    core::CoaxClient client(base, m_session);
    std::vector<core::EpgDesc> entries;
    for (std::int64_t from = start; from < end; from += kWindow)
    {
      const std::vector<core::EpgDesc> part =
          client.epg(lineup, static_cast<std::uint32_t>(channelUid), from,
                     std::min<std::int64_t>(end, from + kWindow));
      const core::ParseDiagnostics diag = client.diagnostics();
      logDiagnostics(diag, "epg");
      noteFetchLocked(diag);
      if (diag.failed)
        return PVR_ERROR_SERVER_ERROR;   // not "no programs": Kodi asks again later
      entries.insert(entries.end(), part.begin(), part.end());
    }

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
