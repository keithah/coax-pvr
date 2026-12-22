// SPDX-License-Identifier: GPL-2.0-or-later
#include "Translate.h"

#include "Parse.h"

#include <cstddef>

namespace coax::core
{
namespace
{

// Omega's PVR_NAMED_VALUE.strValue is char[1024].
constexpr std::size_t kOmegaValueMax = 1023;

std::string piers_widevine_json(const StreamDesc& s)
{
  return "{" + json_escape(s.drm.keySystem) +
         ":{\"force_single_session\":false,\"persistent_storage\":false,\"secure_decoder\":false"
         ",\"pre_init_data\":\"\",\"priority\":0,\"license\":{\"server_url\":" +
         json_escape(s.drm.licenseUrl) + ",\"use_http_get_request\":false,\"req_headers\":" +
         json_escape(encode_header_block(s.licenseHeaders)) +
         ",\"req_params\":\"\",\"req_data\":\"\",\"wrapper\":\"\",\"unwrapper\":\"\""
         ",\"unwrapper_params\":{},\"keyids\":{}}}}";
}

// Without req_data, wrapper and unwrapper AVPlayer posts the raw key request, which is what coax takes.
std::string piers_fairplay_json(const StreamDesc& s)
{
  std::string out = "{" + json_escape(s.drm.keySystem) + ":{\"license\":{\"server_url\":" +
                    json_escape(s.drm.licenseUrl) +
                    ",\"server_certificate\":" + json_escape(s.drm.serverCert) +
                    ",\"req_headers\":" + json_escape(encode_header_block(s.licenseHeaders));
  if (!s.drm.contentId.empty())
    out += ",\"content_id\":" + json_escape(s.drm.contentId);
  return out + "}}}";
}

} // namespace

TranslatedStream translate(const StreamDesc& stream, Target target)
{
  TranslatedStream out;
  std::map<std::string, std::string>& props = out.properties;
  props["streamurl"] = stream.url;
  if (stream.isRealtime)
    props["isrealtimestream"] = "true";
  if (stream.kind == StreamKind::Ts)
    props["mimetype"] = "video/mp2t";
  else
    props["mimetype"] =
        stream.kind == StreamKind::Dash ? "application/dash+xml" : "application/x-mpegURL";

  if (stream.encrypted && stream.drm.type == "fairplay")
    props["avplayer.drm"] = piers_fairplay_json(stream);
  else if (stream.kind != StreamKind::Ts)
  {
    props["inputstream"] = "inputstream.adaptive";
    if (stream.encrypted && target == Target::Omega)
    {
      props["inputstream.adaptive.license_type"] = stream.drm.keySystem;
      props["inputstream.adaptive.license_key"] =
          stream.drm.licenseUrl + "|" + encode_header_block(stream.licenseHeaders) + "|R{SSM}|R";
    }
    else if (stream.encrypted)
      props["inputstream.adaptive.drm"] = piers_widevine_json(stream);
  }

  if (target == Target::Omega)
    for (const auto& kv : props)
      if (kv.second.size() > kOmegaValueMax)
        out.diagnostics.push_back("value_too_long:" + kv.first);
  return out;
}

} // namespace coax::core
