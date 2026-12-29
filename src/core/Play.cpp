// SPDX-License-Identifier: GPL-2.0-or-later
#include "Play.h"

#include "Parse.h"

#include <algorithm>
#include <cstddef>

namespace coax::core
{
namespace
{

// Each returns "" when the stream is ready to play, else why it is not.
std::string prepare_clear(StreamDesc& s, std::uint32_t uid, const std::string& base,
                          Session& session)
{
  if (s.kind != StreamKind::Ts && s.kind != StreamKind::Hls)
    return "unknown_kind";
  if (s.url.empty())
    return "no_url";
  // At home a stream needs no token. With an account set, ask: coax answers 400 to a device it does not want one from.
  if (!session.has_account(base) || !starts_with(s.url, base + "/stream/"))
    return "";
  const HttpResponse answer =
      session.get(base + "/client/v1/channels/" + std::to_string(uid) + "/media-token", {});
  const std::string t = answer.status == 200 ? parse_string_field(answer.body, "t") : std::string();
  if (!t.empty())
    s.url += "?t=" + url_encode_value(t);
  else if (!session.authorization(base).empty())
    return "media_token_http_status:" + std::to_string(answer.status);
  return "";
}

// read: set when a DASH manifest was read, so its keys were judged.
std::string prepare_encrypted(StreamDesc& s, const std::string& base, Session& session,
                              const Player& player, bool* read = nullptr)
{
  const bool fairplay = s.drm.type == "fairplay";
  if (!fairplay && s.drm.type != "widevine")
    return "unknown_drm_type";
  if (fairplay && !player.fairplay)
    return "fairplay_unsupported";
  if (s.kind != StreamKind::Hls && (fairplay || s.kind != StreamKind::Dash))
    return "unknown_kind";
  // The license request carries the token, so it goes to coax or nowhere.
  const std::string own = base + "/client/v1/drm/";
  if (s.drm.keySystem.empty() || !starts_with(s.drm.manifestUrl, own) ||
      !starts_with(s.drm.licenseUrl, own))
    return "drm_incomplete";

  const HttpResponse manifest = session.get(s.drm.manifestUrl, {});
  if (manifest.status != 302 ||
      (!starts_with(manifest.location, "http://") && !starts_with(manifest.location, "https://")))
    return "manifest_http_status:" + std::to_string(manifest.status);
  s.url = manifest.location;

  // inputstream.adaptive does not follow keys that change inside a stream: it decrypts with the first
  // one, and the noise crashes Kodi. Such a DASH manifest says it is protected and names no key.
  // shortcut: judged from the manifest, not the segments; drop it when inputstream.adaptive can
  // rotate keys (xbmc/inputstream.adaptive#2146).
  if (!fairplay && s.kind == StreamKind::Dash)
  {
    const HttpResponse mpd = session.get_source(s.url);
    if (read)
      *read = mpd.status == 200;
    if (mpd.status == 200 && mpd.body.find("ContentProtection") != std::string::npos &&
        mpd.body.find("default_KID") == std::string::npos &&
        mpd.body.find("pssh>") == std::string::npos)
      return "rotating_keys_unsupported";
  }

  if (fairplay && s.drm.serverCert.empty())
  {
    if (!starts_with(s.drm.certificateUrl, own))
      return "drm_incomplete";
    const HttpResponse certificate = session.get(s.drm.certificateUrl, {});
    if (certificate.status != 200 || certificate.body.empty())
      return "certificate_http_status:" + std::to_string(certificate.status);
    s.drm.serverCert = base64_encode(certificate.body);
  }

  s.licenseHeaders["Content-Type"] = "application/octet-stream";
  const std::string bearer = session.authorization(base); // after the requests: one may have signed in
  if (!bearer.empty())
    s.licenseHeaders["Authorization"] = bearer;
  return "";
}

} // namespace

std::string base64_encode(const std::string& bytes)
{
  static const char* const kDigits =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (std::size_t i = 0; i < bytes.size(); i += 3)
  {
    const std::size_t have = std::min<std::size_t>(3, bytes.size() - i);
    std::uint32_t v = 0;
    for (std::size_t k = 0; k < 3; ++k)
      v = (v << 8) | (k < have ? static_cast<unsigned char>(bytes[i + k]) : 0u);
    for (std::size_t k = 0; k < 4; ++k)
      out.push_back(k <= have ? kDigits[(v >> (18 - 6 * k)) & 63] : '=');
  }
  return out;
}

TranslatedStream play(const ChannelDesc& channel, const std::string& base, Session& session,
                      const Player& player)
{
  std::vector<StreamDesc> streams = channel.streams; // coax's order: best first
  const auto widevine = [](const StreamDesc& s) { return s.drm.type == "widevine"; };
  // Widevine streams go ahead of clear ones; protected streams keep coax's order among themselves. Without the
  // library, Widevine goes last. A protected stream that did not play (player.drmFailed) goes after all the others:
  // the channel's next protected one is tried (coax's WARP twin), and the clear one once each has failed.
  const std::set<std::string>* gone = nullptr;
  if (player.drmFailed && player.drmFailed->count(channel.uid))
    gone = &player.drmFailed->at(channel.uid);
  const auto failed = [gone](const StreamDesc& s) {
    return gone && s.encrypted && (gone->count("") || gone->count(s.drm.manifestUrl));
  };
  if (player.widevine)
    std::stable_partition(streams.begin(), std::find_if(streams.rbegin(), streams.rend(), widevine).base(),
                          [](const StreamDesc& s) { return s.encrypted; });
  else
    std::stable_partition(streams.begin(), streams.end(),
                          [&widevine](const StreamDesc& s) { return !widevine(s); });
  std::stable_partition(streams.begin(), streams.end(), [&failed](const StreamDesc& s) { return !failed(s); });
  std::vector<std::string> passed;
  bool rotating = false;
  bool tried = false; // a Widevine DASH stream, the only kind judged for changing keys
  for (StreamDesc& s : streams)
  {
    std::string why = s.encrypted ? prepare_encrypted(s, base, session, player)
                                  : prepare_clear(s, channel.uid, base, session);
    if (why.empty())
    {
      TranslatedStream out = translate(s, player.target);
      // inputstream.adaptive stalls on the clear HLS copy of a key-changing channel; Kodi's own player does not,
      // as long as it is not told the stream is realtime (with the flag it kept losing seconds).
      if (!s.encrypted && s.kind == StreamKind::Hls)
      {
        // Clear came first (it failed before, or no Widevine library): ask the protected one why it would be skipped.
        // Only until one manifest is read: twins have the same keys, and each manifest request starts a play on
        // coax. One that cannot be read (the source refuses the viewer's place) leaves it to the next.
        bool read = tried;
        for (StreamDesc other : streams) // a copy: preparing changes it
          if (!read && other.encrypted && other.drm.type == "widevine" && other.kind == StreamKind::Dash)
            rotating = prepare_encrypted(other, base, session, player, &read) == "rotating_keys_unsupported";
        if (rotating)
        {
          out.properties.erase("inputstream");
          out.properties.erase("isrealtimestream");
        }
      }
      if (out.diagnostics.empty())
      {
        out.diagnostics = passed;
        out.stream = s.encrypted ? s.drm.type : s.kind == StreamKind::Ts ? "ts" : "hls";
        out.entry = s.encrypted ? s.drm.manifestUrl : std::string();
        // Not once it has failed: a clear stream that cannot be set up would have the two reopening for ever.
        out.fallback = s.encrypted && !failed(s) &&
                       std::any_of(streams.begin(), streams.end(), [&](const StreamDesc& o) {
                         return !o.encrypted || (&o != &s && !failed(o) && (widevine(o) || player.fairplay));
                       });
        return out;
      }
      why = out.diagnostics.front();
    }
    tried = tried || (s.encrypted && s.drm.type == "widevine" && s.kind == StreamKind::Dash);
    rotating = rotating || why == "rotating_keys_unsupported";
    passed.push_back(why);
  }
  return {{}, passed};
}

} // namespace coax::core
