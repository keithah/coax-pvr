// SPDX-License-Identifier: GPL-2.0-or-later
// Pure per-target property translator (B2), implemented exactly per
// tests/translator-cases.md. Ambiguities in that table and the
// decisions taken are recorded at the bottom of this file's logic
// and in the B4 test comments — never silently.

#include "Translate.h"

#include "Parse.h"

#include <cctype>
#include <cstddef>
#include <map>
#include <string>

namespace coax::core
{
namespace
{

const std::map<std::string, std::string>& shortKeySystems()
{
  static const std::map<std::string, std::string> m = {
      {"widevine", "com.widevine.alpha"},
      {"playready", "com.microsoft.playready"},
      {"clearkey", "org.w3.clearkey"},
      {"fairplay", "com.apple.fps"},
  };
  return m;
}

std::string lower_of(const std::string& s)
{
  std::string out = s;
  for (char& c : out)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

bool is_known_drm_type(const std::string& type)
{
  const std::string t = lower_of(type);
  if (shortKeySystems().count(t) != 0)
    return true;
  for (const auto& kv : shortKeySystems())
    if (kv.second == t)
      return true;
  if (t.rfind("com.apple.fps", 0) == 0 || t == "com.apple.fairplay")
    return true;
  return false;
}

bool is_fairplay(const DrmDesc& drm, const std::string& keySystem)
{
  const auto fp = [](const std::string& raw) {
    const std::string t = lower_of(raw);
    return t == "fairplay" || t == "com.apple.fairplay" ||
           t.rfind("com.apple.fps", 0) == 0;
  };
  return fp(drm.type) || fp(drm.keySystem) || fp(keySystem);
}

// Known-DRM gate: a non-empty wire type decides (unknown retained
// verbatim -> fallback). An EMPTY type falls back to key_system as
// the type signal (short or full-form); wire drm{} always carries
// key_system, so this is not a guess at an absent signal.
bool drm_type_known(const DrmDesc& drm)
{
  if (!drm.type.empty())
    return is_known_drm_type(drm.type);
  return is_known_drm_type(drm.keySystem);
}

// Omega PVR_NAMED_VALUE.strValue is char[1024]; a safe value limit
// is 1023 (NUL terminator). The exact off-by-one is unverified
// against a live Omega build, so 1023 is used deliberately.
constexpr std::size_t kOmegaNamedValueSafe = 1023;

// Full-form wire key_system wins verbatim; then a full-form type;
// then the pinned short-name map (by type, then by key_system).
std::string resolve_key_system(const DrmDesc& drm)
{
  if (drm.keySystem.find('.') != std::string::npos)
    return drm.keySystem;
  if (drm.type.find('.') != std::string::npos)
    return drm.type;
  const auto byType = shortKeySystems().find(lower_of(drm.type));
  if (byType != shortKeySystems().end())
    return byType->second;
  const auto byKey = shortKeySystems().find(lower_of(drm.keySystem));
  if (byKey != shortKeySystems().end())
    return byKey->second;
  return "";
}

void put_realtime(std::map<std::string, std::string>& props, const StreamDesc& s)
{
  if (s.isRealtime)
    props["isrealtimestream"] = "true";
  // is_realtime=false: property omitted (case 1b: "omitted/false").
}

void put_plain(std::map<std::string, std::string>& props, const StreamDesc& s)
{
  props["streamurl"] = s.url;
  if (s.kind == StreamKind::Ts)
    props["mimetype"] = "video/mp2t"; // TS always (iptvsimple HasMimeType(TS))
  put_realtime(props, s);
}

void put_adaptive_base(std::map<std::string, std::string>& props, const StreamDesc& s)
{
  props["inputstream"] = "inputstream.adaptive";
  props["mimetype"] = s.kind == StreamKind::Dash ? "application/dash+xml" : "application/x-mpegURL";
  props["streamurl"] = s.url;
  put_realtime(props, s);
  // NEVER manifest_type (pinned, both targets).
}

void put_stream_headers(std::map<std::string, std::string>& props, const StreamDesc& s,
                        Target target)
{
  if (s.headers.empty())
    return; // no header properties at all (case 3)
  const std::string block = encode_header_block(s.headers);
  if (target == Target::Omega)
  {
    props["inputstream.adaptive.manifest_headers"] = block;
    props["inputstream.adaptive.stream_headers"] = block;
  }
  else
  {
    props["inputstream.adaptive.common_headers"] = block;
  }
}

std::string json_escape(const std::string& s)
{
  static const char* HEX = "0123456789abcdef";
  std::string out;
  out.push_back('"');
  for (const unsigned char c : s)
  {
    switch (c)
    {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20)
        {
          out += "\\u00";
          out.push_back(HEX[(c >> 4) & 0xF]);
          out.push_back(HEX[c & 0xF]);
        }
        else
        {
          out.push_back(static_cast<char>(c));
        }
        break;
    }
  }
  out.push_back('"');
  return out;
}

// Piers single-property DRM JSON. Key order follows the pinned schema
// exactly. Absent wire optionals are omitted (init_data,
// server_certificate, req_headers when there are no license headers);
// every other schema field is always emitted with its wire value or
// the pinned default (false / "" / 0 / []).
std::string piers_drm_json(const DrmDesc& drm, const std::string& keySystem,
                           int effectivePriority)
{
  std::string out = "{";
  out += json_escape(keySystem);
  out += ":{\"force_single_session\":";
  out += drm.forceSingleSession ? "true" : "false";
  out += ",\"persistent_storage\":false,\"secure_decoder\":false";
  if (drm.initData.has_value())
  {
    out += ",\"init_data\":";
    out += json_escape(*drm.initData);
  }
  out += ",\"pre_init_data\":\"\"";
  out += ",\"priority\":";
  out += std::to_string(effectivePriority);
  out += ",\"license\":{";
  bool first = true;
  const auto add_raw = [&out, &first](const std::string& piece) {
    if (!first)
      out.push_back(',');
    first = false;
    out += piece;
  };
  if (drm.serverCert.has_value())
    add_raw("\"server_certificate\":" + json_escape(*drm.serverCert));
  add_raw("\"server_url\":" + json_escape(drm.licenseUrl));
  add_raw(std::string("\"use_http_get_request\":") + (drm.useHttpGet ? "true" : "false"));
  if (!drm.licenseHeaders.empty())
    add_raw("\"req_headers\":" + json_escape(encode_header_block(drm.licenseHeaders)));
  add_raw("\"req_params\":\"\"");
  add_raw("\"req_data\":\"\"");
  add_raw("\"wrapper\":\"\"");
  add_raw("\"unwrapper\":\"\"");
  add_raw("\"unwrapper_params\":{}");
  add_raw("\"keyids\":{}");
  out += "}}}";
  return out;
}

// Piers' AVPlayer FairPlay JSON (docs/HOWTO.FairPlay.md): only the
// license fields AVPlayer needs; absent optionals are omitted.
std::string piers_fairplay_json(const DrmDesc& drm, const std::string& keySystem)
{
  std::string out = "{";
  out += json_escape(keySystem);
  out += ":{\"license\":{";
  bool first = true;
  const auto add_raw = [&out, &first](const std::string& piece) {
    if (!first)
      out.push_back(',');
    first = false;
    out += piece;
  };
  add_raw("\"server_url\":" + json_escape(drm.licenseUrl));
  if (drm.serverCert.has_value())
    add_raw("\"server_certificate\":" + json_escape(*drm.serverCert));
  if (drm.serverCertUrl.has_value())
    add_raw("\"server_certificate_url\":" + json_escape(*drm.serverCertUrl));
  if (!drm.licenseHeaders.empty())
    add_raw("\"req_headers\":" + json_escape(encode_header_block(drm.licenseHeaders)));
  if (drm.reqData.has_value())
    add_raw("\"req_data\":" + json_escape(*drm.reqData));
  if (drm.wrapper.has_value())
    add_raw("\"wrapper\":" + json_escape(*drm.wrapper));
  if (drm.unwrapper.has_value())
    add_raw("\"unwrapper\":" + json_escape(*drm.unwrapper));
  if (!drm.unwrapperParams.empty())
  {
    std::string params = "{";
    bool pfirst = true;
    for (const auto& kv : drm.unwrapperParams)
    {
      if (!pfirst)
        params.push_back(',');
      pfirst = false;
      params += json_escape(kv.first) + ":" + json_escape(kv.second);
    }
    params.push_back('}');
    add_raw("\"unwrapper_params\":" + params);
  }
  if (drm.contentId.has_value())
    add_raw("\"content_id\":" + json_escape(*drm.contentId));
  out += "}}}";
  return out;
}

} // namespace

TranslatedStream translate(const StreamDesc& stream, Target target)
{
  TranslatedStream out;
  try
  {
    if (stream.url.empty())
    {
      // Empty-url WINS over extra_properties (safer for Kodi than
      // emitting orphan properties): empty set, extras dropped
      // loudly by key (pinned case 9, Dec 14 review).
      out.diagnostics.push_back("empty_url");
      if (!stream.extraProperties.empty())
      {
        std::string dropped;
        for (const auto& kv : stream.extraProperties)
        {
          if (!dropped.empty())
            dropped.push_back(',');
          dropped += kv.first;
        }
        out.diagnostics.push_back("extra_properties_dropped_empty_url:" + dropped);
      }
      return out;
    }

    std::map<std::string, std::string>& props = out.properties;
    const auto apply_extra = [&props, &stream]() {
      for (const auto& kv : stream.extraProperties)
        props[kv.first] = kv.second; // applied last, verbatim (case 7)
    };

    if (stream.kind == StreamKind::Unknown)
    {
      out.diagnostics.push_back("unknown_kind");
      put_plain(props, stream);
      apply_extra();
      return out;
    }

    if (stream.kind == StreamKind::Ts)
    {
      if (stream.headers.empty())
      {
        put_plain(props, stream);
      }
      else
      {
        // URL pipe modality: headers embedded in the stream URL
        // (`streamurl`, the real PVR property — case 2 was the one
        // correctly spelled row in the original table).
        props["streamurl"] = stream.url + "|" + encode_header_block(stream.headers);
        props["mimetype"] = "video/mp2t";
        put_realtime(props, stream);
      }
      apply_extra();
      return out;
    }

    // HLS or DASH.
    if (!stream.drm.has_value())
    {
      put_adaptive_base(props, stream);
      put_stream_headers(props, stream, target);
      apply_extra();
      return out;
    }

    const DrmDesc& drm = *stream.drm;
    if (!drm_type_known(drm))
    {
      const std::string signal = !drm.type.empty() ? drm.type : drm.keySystem;
      out.diagnostics.push_back("unknown_drm_type:" + signal);
      put_plain(props, stream);
      apply_extra();
      return out;
    }
    if (drm.licenseUrl.empty())
    {
      // No pinned case; adaptive-without-license is never guessed.
      out.diagnostics.push_back("drm_license_url_missing");
      put_plain(props, stream);
      apply_extra();
      return out;
    }
    const std::string keySystem = resolve_key_system(drm);
    if (keySystem.empty())
    {
      out.diagnostics.push_back("unknown_drm_type:" + drm.type);
      put_plain(props, stream);
      apply_extra();
      return out;
    }

    if (is_fairplay(drm, keySystem))
    {
      if (stream.kind != StreamKind::Hls)
      {
        out.diagnostics.push_back("fairplay_requires_hls");
        put_plain(props, stream);
        apply_extra();
        return out;
      }
      if (target == Target::Omega)
      {
        out.diagnostics.push_back("fairplay_unsupported");
        put_plain(props, stream);
        apply_extra();
        return out;
      }
      if (!drm.serverCert.has_value() && !drm.serverCertUrl.has_value())
      {
        out.diagnostics.push_back("drm_server_certificate_missing");
        put_plain(props, stream);
        apply_extra();
        return out;
      }
      if (drm.useHttpGet)
        out.diagnostics.push_back("unexpressed_drm_field:use_http_get");
      if (drm.initData.has_value())
        out.diagnostics.push_back("unexpressed_drm_field:init_data");
      if (drm.priority != 0)
        out.diagnostics.push_back("unexpressed_drm_field:priority");
      if (drm.forceSingleSession)
        out.diagnostics.push_back("unexpressed_drm_field:force_single_session");
      props["streamurl"] = stream.url;
      props["mimetype"] = "application/x-mpegURL";
      put_realtime(props, stream);
      if (!stream.headers.empty())
      {
        const std::string block = encode_header_block(stream.headers);
        props["avplayer.manifest_headers"] = block;
        props["avplayer.stream_headers"] = block;
      }
      props["avplayer.drm"] = piers_fairplay_json(drm, keySystem);
      apply_extra();
      return out;
    }

    put_adaptive_base(props, stream);
    put_stream_headers(props, stream, target); // manifest/stream headers, if any

    if (target == Target::Omega)
    {
      // Unexpressed-on-this-branch fields are diagnosed by wire name,
      // in this fixed order — never silently (case 4c).
      if (drm.useHttpGet)
        out.diagnostics.push_back("unexpressed_drm_field:use_http_get");
      if (drm.serverCert.has_value())
        out.diagnostics.push_back("unexpressed_drm_field:server_certificate");
      if (drm.initData.has_value())
        out.diagnostics.push_back("unexpressed_drm_field:init_data");
      if (drm.priority != 0)
        out.diagnostics.push_back("unexpressed_drm_field:priority");
      if (drm.forceSingleSession)
        out.diagnostics.push_back("unexpressed_drm_field:force_single_session");

      // Single-form rule (IA errors on a mix): widevine/playready use
      // license_type+license_key pipe; clearkey uses drm_legacy ONLY
      // (IA rejects license_key for org.w3.clearkey).
      const std::string headerBlock =
          drm.licenseHeaders.empty() ? std::string() : encode_header_block(drm.licenseHeaders);
      const bool isClearkey = (keySystem == "org.w3.clearkey");
      // IA-style Omega split: split the LICENSE URL ONLY (first
      // kOmegaNamedValueSafe chars + remainder); the pipe/legacy
      // form carries an EMPTY url field and IA replaces it with
      // license_url+license_url_append concatenated. Never split
      // the whole pipe value (that would put headers/suffix into
      // the server URI).
      const std::string urlFirst = drm.licenseUrl.substr(0, kOmegaNamedValueSafe);
      const std::string urlAppend =
          drm.licenseUrl.size() > kOmegaNamedValueSafe
              ? drm.licenseUrl.substr(kOmegaNamedValueSafe)
              : std::string();
      const auto too_long_fallback = [&]() {
        out.diagnostics.push_back("license_url_too_long");
        props.clear();
        put_plain(props, stream);
        apply_extra();
        return out;
      };

      if (isClearkey)
      {
        std::string legacy = keySystem + "|" + drm.licenseUrl;
        if (!headerBlock.empty())
          legacy += "|" + headerBlock;
        if (legacy.size() <= kOmegaNamedValueSafe)
        {
          props["inputstream.adaptive.drm_legacy"] = legacy;
        }
        else
        {
          out.diagnostics.push_back("license_url_long");
          std::string splitLegacy = keySystem + "|";
          if (!headerBlock.empty())
            splitLegacy += "|" + headerBlock;
          if (urlAppend.size() > kOmegaNamedValueSafe ||
              splitLegacy.size() > kOmegaNamedValueSafe)
            return too_long_fallback();
          props["inputstream.adaptive.drm_legacy"] = splitLegacy;
          props["inputstream.adaptive.license_url"] = urlFirst;
          if (!urlAppend.empty())
            props["inputstream.adaptive.license_url_append"] = urlAppend;
        }
      }
      else
      {
        std::string licenseValue = drm.licenseUrl;
        if (!headerBlock.empty())
          licenseValue += "|" + headerBlock + "|R{SSM}|R";
        if (licenseValue.size() <= kOmegaNamedValueSafe)
        {
          props["inputstream.adaptive.license_type"] = keySystem;
          props["inputstream.adaptive.license_key"] = licenseValue;
        }
        else
        {
          out.diagnostics.push_back("license_url_long");
          std::string splitKey = "|";
          if (!headerBlock.empty())
            splitKey += headerBlock + "|R{SSM}|R";
          if (urlAppend.size() > kOmegaNamedValueSafe ||
              splitKey.size() > kOmegaNamedValueSafe)
            return too_long_fallback();
          props["inputstream.adaptive.license_type"] = keySystem;
          props["inputstream.adaptive.license_key"] = splitKey;
          props["inputstream.adaptive.license_url"] = urlFirst;
          if (!urlAppend.empty())
            props["inputstream.adaptive.license_url_append"] = urlAppend;
        }
      }
    }
    else
    {
      int effectivePriority = drm.priority;
      if (effectivePriority < 0)
      {
        out.diagnostics.push_back("negative_priority_defaulted");
        effectivePriority = 0;
      }
      props["inputstream.adaptive.drm"] =
          piers_drm_json(drm, keySystem, effectivePriority);
    }
    apply_extra();
    return out;
  }
  catch (...)
  {
    TranslatedStream failed;
    failed.diagnostics.push_back("translate_exception");
    return failed;
  }
}

} // namespace coax::core
