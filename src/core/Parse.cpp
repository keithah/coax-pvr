// SPDX-License-Identifier: GPL-2.0-or-later
// Tolerant wire parsing (B1) + pure helpers (parse_number, header encoder).
// Never throws out: every entry point catches internally and reports
// through ParseDiagnostics. Values are never echoed into notes except
// the unknown stream-kind string, which is a shape token, not a secret.

#include "Parse.h"

#include <json.hpp>

static_assert(NLOHMANN_JSON_VERSION_MAJOR == 3 && NLOHMANN_JSON_VERSION_MINOR == 11 &&
                  NLOHMANN_JSON_VERSION_PATCH == 3,
              "vendored third_party/json.hpp must stay pinned at v3.11.3");

#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace coax::core
{
namespace
{

using Json = nlohmann::json;

void note(ParseDiagnostics& diag, const std::string& text)
{
  diag.notes.push_back(text);
}

bool parse_body(const std::string& body, Json& out, ParseDiagnostics& diag,
                const char* what)
{
  try
  {
    out = Json::parse(body);
    return true;
  }
  catch (...)
  {
    note(diag, std::string(what) + ":malformed_json");
    return false;
  }
}

const Json* field(const Json& obj, const char* key)
{
  if (!obj.is_object())
    return nullptr;
  const auto it = obj.find(key);
  if (it == obj.end())
    return nullptr;
  return &(*it);
}

// Wrong-typed present fields fall back to the default and add a note;
// absent fields fall back silently (they are the documented defaults).
std::string as_string(const Json& obj, const char* key, ParseDiagnostics& diag,
                      const char* ctx)
{
  const Json* v = field(obj, key);
  if (v == nullptr)
    return "";
  if (!v->is_string())
  {
    note(diag, std::string(ctx) + "." + key + "_wrong_type");
    return "";
  }
  return v->get<std::string>();
}

bool as_bool(const Json& obj, const char* key, ParseDiagnostics& diag,
             const char* ctx)
{
  const Json* v = field(obj, key);
  if (v == nullptr)
    return false;
  if (!v->is_boolean())
  {
    note(diag, std::string(ctx) + "." + key + "_wrong_type");
    return false;
  }
  return v->get<bool>();
}

bool as_int64(const Json& obj, const char* key, std::int64_t& out,
              ParseDiagnostics& diag, const char* ctx)
{
  const Json* v = field(obj, key);
  if (v == nullptr)
    return false;
  if (v->is_number_unsigned())
  {
    const std::uint64_t u = v->get<std::uint64_t>();
    if (u > static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)()))
    {
      note(diag, std::string(ctx) + "." + key + "_out_of_range");
      return false;
    }
    out = static_cast<std::int64_t>(u);
    return true;
  }
  if (v->is_number_integer())
  {
    out = v->get<std::int64_t>();
    return true;
  }
  note(diag, std::string(ctx) + "." + key + "_wrong_type");
  return false;
}

std::uint32_t as_uint32(const Json& obj, const char* key, ParseDiagnostics& diag,
                        const char* ctx)
{
  const Json* v = field(obj, key);
  if (v == nullptr)
    return 0;
  if (v->is_number_unsigned())
  {
    const std::uint64_t u = v->get<std::uint64_t>();
    if (u > (std::numeric_limits<std::uint32_t>::max)())
    {
      note(diag, std::string(ctx) + "." + key + "_out_of_range");
      return 0;
    }
    return static_cast<std::uint32_t>(u);
  }
  if (v->is_number_integer())
  {
    const std::int64_t i = v->get<std::int64_t>();
    if (i < 0)
    {
      note(diag, std::string(ctx) + "." + key + "_out_of_range");
      return 0;
    }
    return static_cast<std::uint32_t>(i);
  }
  note(diag, std::string(ctx) + "." + key + "_wrong_type");
  return 0;
}

int as_int(const Json& obj, const char* key, ParseDiagnostics& diag, const char* ctx)
{
  std::int64_t v = 0;
  if (!as_int64(obj, key, v, diag, ctx))
    return 0;
  if (v < (std::numeric_limits<int>::min)() || v > (std::numeric_limits<int>::max)())
  {
    note(diag, std::string(ctx) + "." + key + "_out_of_range");
    return 0;
  }
  return static_cast<int>(v);
}

std::map<std::string, std::string> as_string_map(const Json& obj, const char* key,
                                                 ParseDiagnostics& diag,
                                                 const char* ctx)
{
  std::map<std::string, std::string> out;
  const Json* v = field(obj, key);
  if (v == nullptr)
    return out;
  if (!v->is_object())
  {
    note(diag, std::string(ctx) + "." + key + "_wrong_type");
    return out;
  }
  for (auto it = v->begin(); it != v->end(); ++it)
  {
    if (!it.value().is_string())
    {
      note(diag, std::string(ctx) + "." + key + "_nonstring_entry");
      continue;
    }
    out[it.key()] = it.value().get<std::string>();
  }
  return out;
}

DrmDesc parse_drm(const Json& streamObj, ParseDiagnostics& diag)
{
  DrmDesc d;
  d.type = as_string(streamObj, "type", diag, "drm");
  d.keySystem = as_string(streamObj, "key_system", diag, "drm");
  d.licenseUrl = as_string(streamObj, "license_url", diag, "drm");
  d.licenseHeaders = as_string_map(streamObj, "license_headers", diag, "drm");
  d.useHttpGet = as_bool(streamObj, "use_http_get", diag, "drm");
  d.priority = as_int(streamObj, "priority", diag, "drm");
  d.forceSingleSession = as_bool(streamObj, "force_single_session", diag, "drm");
  if (const Json* v = field(streamObj, "server_certificate"))
  {
    if (v->is_string())
      d.serverCert = v->get<std::string>();
    else
      note(diag, "drm.server_certificate_wrong_type");
  }
  if (const Json* v = field(streamObj, "init_data"))
  {
    if (v->is_string())
      d.initData = v->get<std::string>();
    else
      note(diag, "drm.init_data_wrong_type");
  }
  const auto optional_string = [&streamObj, &diag](const char* key,
                                                   std::optional<std::string>& out) {
    if (const Json* v = field(streamObj, key))
    {
      if (v->is_string())
        out = v->get<std::string>();
      else
        note(diag, std::string("drm.") + key + "_wrong_type");
    }
  };
  optional_string("server_certificate_url", d.serverCertUrl);
  optional_string("content_id", d.contentId);
  optional_string("req_data", d.reqData);
  optional_string("wrapper", d.wrapper);
  optional_string("unwrapper", d.unwrapper);
  d.unwrapperParams = as_string_map(streamObj, "unwrapper_params", diag, "drm");
  return d;
}

StreamDesc parse_stream(const Json& channelObj, const std::string& mirror,
                        ParseDiagnostics& diag)
{
  StreamDesc out;
  const Json* v = field(channelObj, "stream");
  if (v == nullptr)
  {
    // Mirror used only when the stream object itself is absent (B4).
    note(diag, "stream_absent_using_mirror");
    out.kind = StreamKind::Unknown;
    out.url = mirror;
    return out;
  }
  if (!v->is_object())
  {
    note(diag, "stream_wrong_type_using_mirror");
    out.kind = StreamKind::Unknown;
    out.url = mirror;
    return out;
  }
  const Json& s = *v;
  if (const Json* k = field(s, "kind"))
  {
    if (k->is_string())
    {
      ParseDiagnostics kd = parse_stream_kind(k->get<std::string>(), out.kind);
      for (const std::string& n : kd.notes)
        note(diag, n);
    }
    else
    {
      note(diag, "stream.kind_wrong_type");
      out.kind = StreamKind::Unknown;
    }
  }
  else
  {
    note(diag, "stream.kind_missing");
    out.kind = StreamKind::Unknown;
  }
  if (field(s, "url") == nullptr)
    note(diag, "stream.url_missing");
  out.url = as_string(s, "url", diag, "stream"); // authoritative over mirror
  out.isRealtime = as_bool(s, "is_realtime", diag, "stream");
  out.headers = as_string_map(s, "headers", diag, "stream");
  out.extraProperties = as_string_map(s, "extra_properties", diag, "stream");
  if (const Json* d = field(s, "drm"))
  {
    if (d->is_object())
      out.drm = parse_drm(*d, diag);
    else
      note(diag, "stream.drm_wrong_type");
  }
  return out;
}

// --- string season/episode tolerance (B3 prep, Dec 14 review) --------
// Plan A sends ints, but the addon tolerates a string episode field
// if ever sent, with the same parse_number-style parser: "S03E07",
// dotted "3.7" (season.episode, via parse_number) and plain "7"
// (episode only) are accepted; anything else -> note + 0.
bool parse_plain_int_string(const std::string& s, int& out);

bool digits_to_uint(const std::string& s, unsigned& out)
{
  if (s.empty())
    return false;
  std::uint64_t v = 0;
  for (const char c : s)
  {
    if (c < '0' || c > '9')
      return false;
    v = v * 10u + static_cast<unsigned>(c - '0');
    if (v > (std::numeric_limits<unsigned>::max)())
      return false;
  }
  out = static_cast<unsigned>(v);
  return true;
}

bool parse_plain_int_string(const std::string& s, int& out)
{
  unsigned u = 0;
  if (!digits_to_uint(s, u) || u > static_cast<unsigned>((std::numeric_limits<int>::max)()))
    return false;
  out = static_cast<int>(u);
  return true;
}

// Accepts "S03E07"/"s3e7" (both), "3.7" dotted via parse_number
// (both), and plain "7" (episode only; hasSeason stays false).
bool parse_episode_string(const std::string& s, int& seasonOut, int& episodeOut,
                          bool& hasSeason)
{
  hasSeason = false;
  if (s.empty())
    return false;
  std::string::size_type i = 0;
  if (s[i] == 's' || s[i] == 'S')
    ++i;
  const std::string::size_type seasonStart = i;
  while (i < s.size() && s[i] >= '0' && s[i] <= '9')
    ++i;
  if (i > seasonStart && i < s.size() && (s[i] == 'e' || s[i] == 'E'))
  {
    const std::string::size_type epStart = ++i;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9')
      ++i;
    if (i > epStart && i == s.size() &&
        parse_plain_int_string(s.substr(seasonStart, epStart - 1 - seasonStart), seasonOut) &&
        parse_plain_int_string(s.substr(epStart), episodeOut))
    {
      hasSeason = true;
      return true;
    }
    return false;
  }
  const NumberParts p = parse_number(s);
  if (p.diagnostic)
    return false;
  if (p.major > static_cast<unsigned>((std::numeric_limits<int>::max)()) ||
      p.minor > static_cast<unsigned>((std::numeric_limits<int>::max)()))
    return false;
  if (s.find('.') != std::string::npos)
  {
    seasonOut = static_cast<int>(p.major);
    episodeOut = static_cast<int>(p.minor);
    hasSeason = true;
    return true;
  }
  episodeOut = static_cast<int>(p.major);
  return true;
}

} // namespace

NumberParts parse_number(const std::string& wire)
{
  NumberParts out;
  if (wire.empty())
    return out; // (0,0), no diagnostic (pinned)

  const std::string::size_type dot = wire.find('.');
  if (dot == std::string::npos)
  {
    unsigned major = 0;
    if (digits_to_uint(wire, major))
    {
      out.major = major;
      return out;
    }
    out.diagnostic = true;
    return out;
  }
  if (wire.find('.', dot + 1) != std::string::npos)
  {
    out.diagnostic = true; // e.g. "2.1.3"
    return out;
  }
  unsigned major = 0;
  unsigned minor = 0;
  if (!digits_to_uint(wire.substr(0, dot), major) ||
      !digits_to_uint(wire.substr(dot + 1), minor))
  {
    out.diagnostic = true; // ".1", "2.", "abc", ...
    return out;
  }
  out.major = major;
  out.minor = minor;
  return out;
}

std::string url_encode_value(const std::string& value)
{
  static const char* HEX = "0123456789ABCDEF";
  std::string out;
  out.reserve(value.size());
  for (const unsigned char c : value)
  {
    const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                            (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                            c == '.' || c == '~';
    if (unreserved)
    {
      out.push_back(static_cast<char>(c));
    }
    else
    {
      out.push_back('%');
      out.push_back(HEX[(c >> 4) & 0xF]);
      out.push_back(HEX[c & 0xF]);
    }
  }
  return out;
}

std::string encode_header_block(const std::map<std::string, std::string>& headers)
{
  std::string out;
  bool first = true;
  for (const auto& kv : headers) // std::map: sorted keys (pinned)
  {
    if (!first)
      out.push_back('&');
    first = false;
    out += kv.first; // names raw (pinned)
    out.push_back('=');
    out += url_encode_value(kv.second);
  }
  return out;
}

ParseDiagnostics parse_stream_kind(const std::string& s, StreamKind& out)
{
  ParseDiagnostics diag;
  if (s == "ts")
  {
    out = StreamKind::Ts;
  }
  else if (s == "hls")
  {
    out = StreamKind::Hls;
  }
  else if (s == "dash")
  {
    out = StreamKind::Dash;
  }
  else
  {
    out = StreamKind::Unknown; // url is retained by the caller
    note(diag, "unknown_kind:" + s);
  }
  return diag;
}

std::vector<LineupDesc> parse_lineups_json(const std::string& body, ParseDiagnostics& diag)
{
  std::vector<LineupDesc> out;
  try
  {
    Json root;
    if (!parse_body(body, root, diag, "lineups"))
      return out;
    if (!root.is_array())
    {
      note(diag, "lineups_not_array");
      return out;
    }
    for (const Json& e : root)
    {
      if (!e.is_object())
      {
        note(diag, "lineup_entry_not_object");
        continue;
      }
      LineupDesc d;
      d.id = as_string(e, "id", diag, "lineup");
      d.name = as_string(e, "name", diag, "lineup");
      d.enabled = as_bool(e, "enabled", diag, "lineup");
      if (d.id.empty())
      {
        note(diag, "lineup_empty_id_skipped");
        continue;
      }
      out.push_back(std::move(d));
    }
  }
  catch (...)
  {
    note(diag, "lineups:parse_exception");
  }
  return out;
}

std::vector<ChannelDesc> parse_channels_json(const std::string& body, ParseDiagnostics& diag)
{
  std::vector<ChannelDesc> out;
  try
  {
    Json root;
    if (!parse_body(body, root, diag, "channels"))
      return out;
    if (!root.is_array())
    {
      note(diag, "channels_not_array");
      return out;
    }
    for (const Json& e : root)
    {
      if (!e.is_object())
      {
        note(diag, "channel_entry_not_object");
        continue;
      }
      ChannelDesc d;
      d.uid = as_uint32(e, "uid", diag, "channel");
      d.number = as_string(e, "number", diag, "channel");
      d.name = as_string(e, "name", diag, "channel");
      d.logo = as_string(e, "logo", diag, "channel");
      const std::string group = as_string(e, "group", diag, "channel");
      if (const Json* g = field(e, "groups"))
      {
        if (g->is_array())
        {
          for (const Json& item : *g)
          {
            if (item.is_string())
              d.groups.push_back(item.get<std::string>());
            else
              note(diag, "channel.groups_nonstring_entry");
          }
        }
        else
        {
          note(diag, "channel.groups_wrong_type");
        }
      }
      if (d.groups.empty() && !group.empty())
        d.groups.push_back(group);
      const std::string mirror = as_string(e, "stream_url", diag, "channel");
      d.stream = parse_stream(e, mirror, diag);
      if (d.uid == 0)
      {
        note(diag, "channel_uid_zero_skipped");
        continue;
      }
      out.push_back(std::move(d));
    }
  }
  catch (...)
  {
    note(diag, "channels:parse_exception");
  }
  return out;
}

bool parse_stream_json(const std::string& body, StreamDesc& out, ParseDiagnostics& diag)
{
  try
  {
    Json root;
    if (!parse_body(body, root, diag, "stream"))
      return false;
    if (!root.is_object())
    {
      note(diag, "stream_not_object");
      return false;
    }
    Json channel = Json::object();
    channel["stream"] = root;
    out = parse_stream(channel, "", diag);
    if (out.url.empty())
    {
      note(diag, "stream_url_missing");
      return false;
    }
    return true;
  }
  catch (...)
  {
    note(diag, "stream_parse_exception");
    return false;
  }
}

std::vector<EpgDesc> parse_epg_json(const std::string& body, ParseDiagnostics& diag)
{
  std::vector<EpgDesc> out;
  try
  {
    Json root;
    if (!parse_body(body, root, diag, "epg"))
      return out;
    if (!root.is_array())
    {
      note(diag, "epg_not_array");
      return out;
    }
    for (const Json& e : root)
    {
      if (!e.is_object())
      {
        note(diag, "epg_entry_not_object");
        continue;
      }
      EpgDesc d;
      d.epgUid = as_uint32(e, "epg_uid", diag, "epg");
      d.channelUid = as_uint32(e, "channel_uid", diag, "epg");
      std::int64_t v = 0;
      if (as_int64(e, "start", v, diag, "epg"))
        d.start = v;
      if (as_int64(e, "end", v, diag, "epg"))
        d.end = v;
      d.title = as_string(e, "title", diag, "epg");
      d.subtitle = as_string(e, "subtitle", diag, "epg");
      d.plot = as_string(e, "plot", diag, "epg");
      // String season/episode tolerance (B3 prep): plain numeric
      // strings accepted; a combined "S03E07"/"3.7" episode string
      // sets both and wins over the season field.
      if (const Json* sv = field(e, "season"); sv != nullptr && sv->is_string())
      {
        int parsed = 0;
        if (parse_plain_int_string(sv->get<std::string>(), parsed))
          d.season = parsed;
        else
          note(diag, "epg.season_wrong_type");
      }
      else
      {
        d.season = as_int(e, "season", diag, "epg");
      }
      if (const Json* ev = field(e, "episode"); ev != nullptr && ev->is_string())
      {
        int sOut = 0;
        int eOut = 0;
        bool hasSeason = false;
        if (parse_episode_string(ev->get<std::string>(), sOut, eOut, hasSeason))
        {
          d.episode = eOut;
          if (hasSeason)
            d.season = sOut;
        }
        else
        {
          note(diag, "epg.episode_wrong_type");
        }
      }
      else
      {
        d.episode = as_int(e, "episode", diag, "epg");
      }
      d.year = as_int(e, "year", diag, "epg");
      out.push_back(d);
    }
  }
  catch (...)
  {
    note(diag, "epg:parse_exception");
  }
  return out;
}

Capabilities parse_capabilities_json(const std::string& body, ParseDiagnostics& diag)
{
  Capabilities out;
  try
  {
    Json root;
    if (!parse_body(body, root, diag, "capabilities"))
      return out;
    if (!root.is_object())
    {
      note(diag, "capabilities_not_object");
      return out;
    }
    out.recorder = as_string(root, "recorder", diag, "capabilities");
    out.recordings = as_bool(root, "recordings", diag, "capabilities");
    out.timers = as_bool(root, "timers", diag, "capabilities");
    out.drm = as_bool(root, "drm", diag, "capabilities");
  }
  catch (...)
  {
    note(diag, "capabilities:parse_exception");
  }
  return out;
}

} // namespace coax::core
