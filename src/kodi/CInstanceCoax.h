// SPDX-License-Identifier: GPL-2.0-or-later
// Kodi PVR adapter (Plan B Task B3): one CInstancePVRClient per
// instance (= one coax lineup). Thin by design: every wire/parse/
// translate decision lives in src/core/; this class only maps
// core::*Desc values onto the Kodi C++ dev-kit types and serializes
// access to the (not thread-safe) core client.
//
// Header-verified facts this file relies on (2026-12-14, xbmc
// kodi-dev-kit trees extracted to .ref-headers/; full table in
// docs/B3-HEADERS.md):
//  * PVR API: Omega "8.3.0" (min "8.2.0"), Piers "9.2.0"
//    (versions.h ADDON_INSTANCE_VERSION_PVR*).
//  * Only 3 pure virtuals: GetCapabilities / GetBackendName /
//    GetBackendVersion. Everything else has a default.
//  * PVR_STREAM_PROPERTY_STREAMURL "streamurl", _MIMETYPE
//    "mimetype", _INPUTSTREAM -> STREAM_PROPERTY_INPUTSTREAM
//    "inputstream", _ISREALTIMESTREAM -> "isrealtimestream"
//    (pvr_general.h + stream_constants.h, identical both majors;
//    core translator strings confirmed, no change needed).
//  * EPG_TAG_INVALID_SERIES_EPISODE = -1 (pvr_epg.h, both majors).
//  * PVRChannel::SetUniqueId(unsigned int) — core uid is uint32_t.
//  * GetEPGForChannel(int, time_t, time_t, ...) — epoch seconds.
//  * kodi::Log(ADDON_LOG_WARNING, ...) is the logging call
//    (ADDON_LOG_* enum in c-api/addon_base.h; there is no
//    LOGWARNING symbol in the dev-kit).
//
// Per-major signature difference (the ONLY one this adapter hits):
// Piers' GetChannelStreamProperties takes an extra PVR_SOURCE
// parameter; Omega's does not. Detection below is header-derived,
// not guesswork: PVR_STREAM_PROPERTY_LIVEPLAYBACKASEPG is defined
// in Piers' pvr_general.h and absent from Omega's (verified by
// diffing the extracted trees — it is the sole #define difference
// between the two pvr_general.h files). COAX_KODI_TARGET (CMake,
// numeric PVR-API major: 8 = Omega, 9 = Piers) selects the core
// translator branch and must agree with the headers; a mismatch
// is a compile error, not a silent wrong branch.

#pragma once

#include <kodi/addon-instance/PVR.h>

#include "CurlTransport.h"
#include "PlayerEvents.h"
#include "LocalDiscovery.h"
#include "core/CoaxClient.h"
#include "core/Parse.h"
#include "core/Play.h"
#include "core/Session.h"
#include "core/Translate.h"
#include "core/Types.h"

#include <cstdint>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// --- Kodi-major detection (see header comment) -------------------------
#ifndef COAX_KODI_TARGET
#define COAX_KODI_TARGET 8 // Omega default (PVR API 8.x)
#endif

#if defined(PVR_STREAM_PROPERTY_LIVEPLAYBACKASEPG)
#define COAX_PVR_PIERS_HEADERS 1
#else
#define COAX_PVR_PIERS_HEADERS 0
#endif

#if COAX_PVR_PIERS_HEADERS && COAX_KODI_TARGET != 9
#error "pvr.coax: Piers headers detected but COAX_KODI_TARGET != 9; set COAX_KODI_TARGET=Piers in CMake"
#endif
#if !COAX_PVR_PIERS_HEADERS && COAX_KODI_TARGET == 9
#error "pvr.coax: Omega headers detected but COAX_KODI_TARGET=9; set COAX_KODI_TARGET=Omega in CMake"
#endif

// NOTE: our namespace coax::kodi shadows ::kodi, so every dev-kit
// name below is written ::kodi::... — unqualified kodi:: would
// resolve to coax::kodi (verified the hard way at first compile).
namespace coax::kodi
{

// Compile-time translator target handed to core::translate().
inline constexpr core::Target kCoaxTarget =
    (COAX_KODI_TARGET == 9) ? core::Target::Piers : core::Target::Omega;

class CInstanceCoax : public ::kodi::addon::CInstancePVRClient
{
public:
  explicit CInstanceCoax(const ::kodi::addon::IInstanceInfo& instance);
  ~CInstanceCoax() override = default;

  // Per-instance settings (server_url / lineup_id / username / password).
  ADDON_STATUS SetInstanceSetting(const std::string& settingName,
                                  const ::kodi::addon::CSettingValue& settingValue) override;

  // The only 3 pure virtuals in CInstancePVRClient.
  PVR_ERROR GetCapabilities(::kodi::addon::PVRCapabilities& capabilities) override;
  PVR_ERROR GetBackendName(std::string& name) override;
  PVR_ERROR GetBackendVersion(std::string& version) override;

  PVR_ERROR GetChannelsAmount(int& amount) override;
  PVR_ERROR GetChannels(bool radio, ::kodi::addon::PVRChannelsResultSet& results) override;

  PVR_ERROR GetChannelGroupsAmount(int& amount) override;
  PVR_ERROR GetChannelGroups(bool radio,
                             ::kodi::addon::PVRChannelGroupsResultSet& results) override;
  PVR_ERROR GetChannelGroupMembers(const ::kodi::addon::PVRChannelGroup& group,
                                   ::kodi::addon::PVRChannelGroupMembersResultSet& results) override;

#if COAX_PVR_PIERS_HEADERS
  PVR_ERROR GetChannelStreamProperties(const ::kodi::addon::PVRChannel& channel,
                                       PVR_SOURCE source,
                                       std::vector<::kodi::addon::PVRStreamProperty>& properties) override;
#else
  PVR_ERROR GetChannelStreamProperties(const ::kodi::addon::PVRChannel& channel,
                                       std::vector<::kodi::addon::PVRStreamProperty>& properties) override;
#endif

  PVR_ERROR GetEPGForChannel(int channelUid, time_t start, time_t end,
                             ::kodi::addon::PVREPGTagsResultSet& results) override;

  // Report a problem (Report.cpp), the one menu hook there is.
  PVR_ERROR CallSettingsMenuHook(const ::kodi::addon::PVRMenuhook& menuhook) override;
  PVR_ERROR CallChannelMenuHook(const ::kodi::addon::PVRMenuhook& menuhook,
                                const ::kodi::addon::PVRChannel& channel) override;

private:
  void reportProblem();
  // Helpers suffixed Locked require m_mutex to be held by the caller.
  // fetchChannelsLocked refreshes m_channels from the server and
  // returns true when the fetch worked (the cache is known-good, even
  // if legitimately empty). A failed fetch keeps the list it had, so a
  // server hiccup never empties Kodi's channels. It consumes the
  // client's diagnostics() snapshot in the same call, never discarding
  // a note.
  bool fetchChannelsLocked();
  bool ensureChannelsLocked();
  // The server's address: the setting, else what mDNS finds.
  bool resolveBaseLocked(std::string& base);
  bool resolveConnectionLocked(std::string& base, std::string& lineup);
  const core::ChannelDesc* findChannelLocked(unsigned int uid) const;
  void noteFetchLocked(const core::ParseDiagnostics& diag);
  void logDiagnostics(const core::ParseDiagnostics& diag, const char* what);
  static bool hasHttpStatusNote(const core::ParseDiagnostics& diag, const char* status);
  std::vector<std::string> groupNamesLocked() const;

  // Settings (resources/instance-settings.xml ids; defaults mirror
  // the XML — per-instance scope, see that file's header verdict).
  std::string m_serverUrl;      // empty: discover coax on the LAN (_coax._tcp.local)
  std::string m_lineupId;       // empty: first lineup coax offers
  std::string m_username;       // coax account, needed when coax asks for a sign-in
  std::string m_password;
  std::map<std::string, std::string> m_typed; // the settings as Kodi sends them, in use once the last one is here
  std::string m_discoveredUrl;
  std::string m_autoLineup;
  std::string m_autoLineupBase;
  std::time_t m_discoveryRetry{0};
  // Nothing answered the last request: every call fails at once until this time instead of waiting out a timeout
  // each (Kodi asks for the guide once per channel, under the same lock playback needs).
  std::time_t m_deadUntil{0};
  std::time_t m_channelsChecked{0};   // last channel fetch tried
  bool m_reloadOwed{false};           // m_channels is not what Kodi was given last
  bool m_guideOwed{false};            // the server changed: Kodi has to ask for the new one's guide
  std::string m_channelsBase;         // the base m_channels' coax stream URLs point at
  std::string m_lineupLogged;         // "using lineup" is logged when it changes, not per call
  // The base in use came from mDNS discovery, not from the setting: it is forgotten when it stops answering.
  bool m_baseFromDiscovery{false};

  CurlTransport m_transport;
  core::Session m_session{m_transport}; // the sign-in; every request but /client/v1/server goes through it

  // Channel cache from the last completed channels fetch.
  std::vector<core::ChannelDesc> m_channels;
  bool m_cacheValid{false};
  // Verify-at-connect: the 404-for-bad-lineup_id error is logged
  // once until a fetch succeeds or the setting changes (no spam).
  bool m_lineup404Logged{false};

  // Serializes ALL core-client calls (CoaxClient is not thread-safe)
  // and guards the cache/settings above.
  std::mutex m_mutex;

  PlayerEvents m_events; // last: its thread ends before the rest goes
};

} // namespace coax::kodi
