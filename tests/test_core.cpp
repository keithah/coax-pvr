// SPDX-License-Identifier: GPL-2.0-or-later
// B4 core tests: single binary, self-built assert main (chosen over a
// fetched framework — builder's call, recorded here; no Kodi SDK, no
// curl). Build & run (from repo root):
//   clang++ -std=c++17 -Isrc/core -Ithird_party tests/test_core.cpp \
//     src/core/Parse.cpp src/core/Translate.cpp src/core/CoaxClient.cpp \
//     src/core/Mdns.cpp -o build/test_core && ./build/test_core
//
// Decisions pinned by this file (see translator-cases.md; REAL
// property names corrected Dec 14 review — the original table had
// majority-wrong spellings, case 2 `streamurl` was correct):
//  * Emitted keys are FINAL names: streamurl, isrealtimestream,
//    inputstream.adaptive.{manifest_headers,stream_headers,
//    license_type,license_key,license_url,license_url_append,
//    drm_legacy,common_headers,drm}. Wire JSON keys (stream_url,
//    license_url in fixtures) are input shape, not emitted keys.
//  * TS always mimetype=video/mp2t (plain and headers forms).
//  * isrealtimestream=false: property omitted (case 1b).
//  * Omega widevine/playready: license_type+license_key pipe ONLY.
//    Omega clearkey: inputstream.adaptive.drm_legacy ONLY (IA
//    rejects license_key for org.w3.clearkey); never both forms.
//  * Omega split (case 8a, IA-style): LICENSE URL ONLY split into
//    .license_url (first 1023 chars, safe limit for char[1024]) +
//    .license_url_append (remainder), license_key first field
//    empty; append >1023 -> license_url_too_long + plain fallback.
//  * Piers JSON: absent wire optionals (init_data, server_certificate,
//    req_headers) omitted; unwrapper_params/keyids are {}; negative
//    priority -> 0 + negative_priority_defaulted.
//  * Empty url: empty property set; extras DROPPED with
//    extra_properties_dropped_empty_url:<keys> (empty-url wins).
//  * Known drm types are widevine/playready/clearkey (short or
//    full-form); empty type + valid key_system uses key_system as
//    the signal; anything else falls back plain, per case 5.
//  * B3 prep: CoaxClient::diagnostics() by value (snapshot);
//    parse skips empty-id lineups and uid-0 channels; a string
//    season/episode is a wrong type (coax sends ints): note + 0.

#include "CoaxClient.h"
#include "Mdns.h"
#include "Parse.h"
#include "Translate.h"

#include <cstdint>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using namespace coax::core;

namespace
{

int g_checks = 0;
int g_failures = 0;

void report_fail(const char* file, int line, const std::string& what)
{
  ++g_failures;
  std::cerr << "FAIL " << file << ":" << line << ": " << what << "\n";
}

#define CHECK(cond)                                                            \
  do                                                                           \
  {                                                                            \
    ++g_checks;                                                                \
    if (!(cond))                                                               \
      report_fail(__FILE__, __LINE__, #cond);                                  \
  } while (0)

#define CHECK_STR(actual, expected)                                            \
  do                                                                           \
  {                                                                            \
    ++g_checks;                                                                \
    const std::string a_ = (actual);                                           \
    const std::string e_ = (expected);                                         \
    if (a_ != e_)                                                              \
      report_fail(__FILE__, __LINE__,                                          \
                  std::string(#actual " == " #expected "\n  actual:   [") +   \
                      a_ + "]\n  expected: [" + e_ + "]");                    \
  } while (0)

bool has_note(const std::vector<std::string>& notes, const std::string& sub)
{
  for (const std::string& n : notes)
    if (n.find(sub) != std::string::npos)
      return true;
  return false;
}

const std::string* prop(const TranslatedStream& t, const std::string& key)
{
  const auto it = t.properties.find(key);
  if (it == t.properties.end())
    return nullptr;
  return &it->second;
}

std::string prop_or(const TranslatedStream& t, const std::string& key)
{
  const std::string* p = prop(t, key);
  return p == nullptr ? std::string("<absent>") : *p;
}

StreamDesc base_ts()
{
  StreamDesc s;
  s.kind = StreamKind::Ts;
  s.url = "http://coax:7780/stream/abc.ts";
  s.isRealtime = true;
  return s;
}

StreamDesc base_hls()
{
  StreamDesc s;
  s.kind = StreamKind::Hls;
  s.url = "http://coax:7780/stream/def.m3u8";
  s.isRealtime = true;
  return s;
}

DrmDesc full_drm()
{
  DrmDesc d;
  d.type = "widevine";
  d.keySystem = "com.widevine.alpha";
  d.licenseUrl = "https://license.example/acquire";
  d.licenseHeaders = {{"Authorization", "Bearer a&b"}, {"X-Key", "v=1"}};
  d.useHttpGet = true;
  d.serverCert = "CERTDATA";
  d.initData = "INITB64";
  d.priority = 7;
  d.forceSingleSession = true;
  return d;
}

// Pinned encoder example + unicode bytes (UTF-8 values are encoded
// bytewise): e-acute = C3 A9, snowman = E2 98 83.
void test_header_encoder()
{
  const std::map<std::string, std::string> h = {{"User-Agent", "Coax PVR/1.0"},
                                                {"X-Token", "a&b=c"}};
  CHECK_STR(encode_header_block(h), "User-Agent=Coax%20PVR%2F1.0&X-Token=a%26b%3Dc");
  CHECK_STR(encode_header_block({}), "");
  CHECK_STR(url_encode_value("caf\xC3\xA9 \xE2\x98\x83"), "caf%C3%A9%20%E2%98%83");
  CHECK_STR(url_encode_value("Az09-_.~"), "Az09-_.~"); // unreserved pass through
  // Sorted keys regardless of insertion order (std::map).
  const std::map<std::string, std::string> unsorted = {{"Zed", "1"}, {"Alpha", "2"}};
  CHECK_STR(encode_header_block(unsorted), "Alpha=2&Zed=1");
}

void test_parse_number()
{
  const struct
  {
    const char* in;
    unsigned major;
    unsigned minor;
    bool diag;
  } rows[] = {
      {"6001", 6001, 0, false}, {"", 0, 0, false},     {"2.1", 2, 1, false},
      {"2.10", 2, 10, false},   {"abc", 0, 0, true},   {".1", 0, 0, true},
      {"2.", 0, 0, true},       {"2.1.3", 0, 0, true},
  };
  for (const auto& r : rows)
  {
    const NumberParts p = parse_number(r.in);
    CHECK(p.major == r.major);
    CHECK(p.minor == r.minor);
    CHECK(p.diagnostic == r.diag);
  }
  CHECK(parse_number("99999999999999999999").diagnostic); // overflow (decision)
}

void test_translate_ts()
{
  // Case 1 / 1b.
  StreamDesc s = base_ts();
  for (const Target t : {Target::Omega, Target::Piers})
  {
    const TranslatedStream r = translate(s, t);
    CHECK_STR(prop_or(r, "streamurl"), s.url);
    CHECK_STR(prop_or(r, "isrealtimestream"), "true");
    CHECK_STR(prop_or(r, "mimetype"), "video/mp2t"); // TS always
    CHECK(prop(r, "stream_url") == nullptr);         // bare wrong name absent
    CHECK(prop(r, "isrealtime") == nullptr);         // bare wrong name absent
    CHECK(r.diagnostics.empty());
  }
  s.isRealtime = false;
  const TranslatedStream r1b = translate(s, Target::Omega);
  CHECK(prop(r1b, "isrealtimestream") == nullptr);
  CHECK_STR(prop_or(r1b, "streamurl"), s.url);
  CHECK_STR(prop_or(r1b, "mimetype"), "video/mp2t");

  // Case 2: pipe modality + mimetype.
  s = base_ts();
  s.headers = {{"User-Agent", "Coax PVR/1.0"}, {"X-Token", "a&b=c"}};
  for (const Target t : {Target::Omega, Target::Piers})
  {
    const TranslatedStream r = translate(s, t);
    CHECK_STR(prop_or(r, "streamurl"),
              s.url + "|User-Agent=Coax%20PVR%2F1.0&X-Token=a%26b%3Dc");
    CHECK_STR(prop_or(r, "mimetype"), "video/mp2t");
    CHECK_STR(prop_or(r, "isrealtimestream"), "true");
    CHECK(prop(r, "inputstream") == nullptr);
  }

  // Case 2a: empty header map -> bare url, no trailing pipe.
  s = base_ts();
  const TranslatedStream r2a = translate(s, Target::Piers);
  CHECK(prop_or(r2a, "streamurl").find('|') == std::string::npos);
  CHECK_STR(prop_or(r2a, "mimetype"), "video/mp2t");
}

void test_translate_hls_clear()
{
  StreamDesc s = base_hls();
  for (const Target t : {Target::Omega, Target::Piers})
  {
    const TranslatedStream r = translate(s, t);
    CHECK_STR(prop_or(r, "inputstream"), "inputstream.adaptive");
    CHECK_STR(prop_or(r, "mimetype"), "application/x-mpegURL");
    CHECK_STR(prop_or(r, "streamurl"), s.url);
    CHECK_STR(prop_or(r, "isrealtimestream"), "true");
    CHECK(prop(r, "manifest_type") == nullptr); // pinned: never
    CHECK(prop(r, "inputstream.adaptive.manifest_headers") == nullptr);
    CHECK(prop(r, "inputstream.adaptive.stream_headers") == nullptr);
    CHECK(prop(r, "inputstream.adaptive.common_headers") == nullptr);
    CHECK(prop(r, "manifest_headers") == nullptr); // bare wrong names absent
    CHECK(prop(r, "stream_headers") == nullptr);
  }

  // Case 3a: headers duplicated on Omega, single common on Piers.
  s.headers = {{"User-Agent", "Coax PVR/1.0"}, {"X-Token", "a&b=c"}};
  const std::string block = "User-Agent=Coax%20PVR%2F1.0&X-Token=a%26b%3Dc";
  const TranslatedStream ro = translate(s, Target::Omega);
  CHECK_STR(prop_or(ro, "inputstream.adaptive.manifest_headers"), block);
  CHECK_STR(prop_or(ro, "inputstream.adaptive.stream_headers"), block);
  CHECK(prop(ro, "inputstream.adaptive.common_headers") == nullptr);
  CHECK(prop(ro, "manifest_type") == nullptr);
  const TranslatedStream rp = translate(s, Target::Piers);
  CHECK_STR(prop_or(rp, "inputstream.adaptive.common_headers"), block);
  CHECK(prop(rp, "inputstream.adaptive.manifest_headers") == nullptr);
  CHECK(prop(rp, "inputstream.adaptive.stream_headers") == nullptr);
}

void test_translate_drm_full()
{
  StreamDesc s = base_hls();
  s.drm = full_drm();

  // Omega, case 4 + 4c.
  const TranslatedStream ro = translate(s, Target::Omega);
  CHECK_STR(prop_or(ro, "inputstream"), "inputstream.adaptive");
  CHECK_STR(prop_or(ro, "mimetype"), "application/x-mpegURL");
  CHECK_STR(prop_or(ro, "inputstream.adaptive.license_type"), "com.widevine.alpha");
  CHECK_STR(prop_or(ro, "inputstream.adaptive.license_key"),
            "https://license.example/acquire|Authorization=Bearer%20a%26b&X-Key=v%3D1|"
            "R{SSM}|R");
  CHECK(prop(ro, "inputstream.adaptive.license_headers") == nullptr); // no such property
  CHECK(prop(ro, "inputstream.adaptive.drm_legacy") == nullptr); // widevine: pipe only
  CHECK(prop(ro, "inputstream.adaptive.drm") == nullptr);
  CHECK(prop(ro, "inputstream.adaptive.license_url") == nullptr);
  CHECK(prop(ro, "license_type") == nullptr); // bare wrong names absent
  CHECK(prop(ro, "license_key") == nullptr);
  CHECK(prop(ro, "streamurl") != nullptr);
  const std::vector<std::string> want_diags = {
      "unexpressed_drm_field:use_http_get",
      "unexpressed_drm_field:server_certificate",
      "unexpressed_drm_field:init_data",
      "unexpressed_drm_field:priority",
      "unexpressed_drm_field:force_single_session",
  };
  CHECK(ro.diagnostics == want_diags);

  // Piers, case 4: exact JSON string for the full-field fixture.
  const TranslatedStream rp = translate(s, Target::Piers);
  const std::string want_json =
      "{\"com.widevine.alpha\":{\"force_single_session\":true,"
      "\"persistent_storage\":false,\"secure_decoder\":false,"
      "\"init_data\":\"INITB64\",\"pre_init_data\":\"\",\"priority\":7,"
      "\"license\":{\"server_certificate\":\"CERTDATA\","
      "\"server_url\":\"https://license.example/acquire\","
      "\"use_http_get_request\":true,"
      "\"req_headers\":\"Authorization=Bearer%20a%26b&X-Key=v%3D1\","
      "\"req_params\":\"\",\"req_data\":\"\",\"wrapper\":\"\",\"unwrapper\":\"\","
      "\"unwrapper_params\":{},\"keyids\":{}}}}";
  CHECK_STR(prop_or(rp, "inputstream.adaptive.drm"), want_json);
  CHECK(prop(rp, "inputstream.adaptive.license_type") == nullptr);
  CHECK(prop(rp, "inputstream.adaptive.license_key") == nullptr);
  CHECK(prop(rp, "inputstream.adaptive.drm_legacy") == nullptr);
  CHECK(rp.diagnostics.empty());
}

void test_translate_drm_variants()
{
  // Case 4a: short/absent wire key_system mapped; playready too.
  StreamDesc s = base_hls();
  DrmDesc d = full_drm();
  d.keySystem = "widevine";
  s.drm = d;
  CHECK_STR(prop_or(translate(s, Target::Omega), "inputstream.adaptive.license_type"),
            "com.widevine.alpha");
  d.keySystem = "";
  s.drm = d;
  CHECK(prop_or(translate(s, Target::Piers), "inputstream.adaptive.drm")
            .find("{\"com.widevine.alpha\"") == 0);
  d.type = "playready";
  d.keySystem = "com.microsoft.playready";
  s.drm = d;
  CHECK_STR(prop_or(translate(s, Target::Omega), "inputstream.adaptive.license_type"),
            "com.microsoft.playready");
  CHECK(prop(translate(s, Target::Omega), "inputstream.adaptive.drm_legacy") == nullptr);

  // Case 4 (clearkey, Omega): drm_legacy ONLY — IA rejects
  // license_key for org.w3.clearkey; never both forms.
  d.type = "clearkey";
  d.keySystem = "";
  d.licenseUrl = "https://license.example/acquire";
  d.licenseHeaders = {{"Authorization", "Bearer a&b"}, {"X-Key", "v=1"}};
  d.useHttpGet = false;
  d.serverCert.reset();
  d.initData.reset();
  d.priority = 0;
  d.forceSingleSession = false;
  s.drm = d;
  const TranslatedStream rck = translate(s, Target::Omega);
  CHECK_STR(prop_or(rck, "inputstream.adaptive.drm_legacy"),
            "org.w3.clearkey|https://license.example/acquire|"
            "Authorization=Bearer%20a%26b&X-Key=v%3D1");
  CHECK(prop(rck, "inputstream.adaptive.license_key") == nullptr);
  CHECK(prop(rck, "inputstream.adaptive.license_type") == nullptr);
  CHECK(prop(rck, "drm_legacy") == nullptr); // bare wrong name absent
  CHECK(prop_or(translate(s, Target::Piers), "inputstream.adaptive.drm")
            .find("{\"org.w3.clearkey\"") == 0);

  // Clearkey, no license headers: two-field legacy form.
  d.licenseHeaders.clear();
  s.drm = d;
  CHECK_STR(prop_or(translate(s, Target::Omega), "inputstream.adaptive.drm_legacy"),
            "org.w3.clearkey|https://license.example/acquire");

  // Empty drm.type + valid full-form key_system: key_system is the
  // type signal (reviewer gap). Short key_system works too.
  d.type = "";
  d.keySystem = "com.microsoft.playready";
  d.licenseUrl = "https://lic.example/pr";
  s.drm = d;
  CHECK_STR(prop_or(translate(s, Target::Omega), "inputstream.adaptive.license_type"),
            "com.microsoft.playready");
  d.keySystem = "org.w3.clearkey";
  s.drm = d;
  CHECK_STR(prop_or(translate(s, Target::Omega), "inputstream.adaptive.drm_legacy"),
            "org.w3.clearkey|https://lic.example/pr");
  d.keySystem = "com.example.unknown";
  s.drm = d;
  const TranslatedStream runk = translate(s, Target::Omega);
  CHECK(prop(runk, "inputstream") == nullptr); // plain fallback
  CHECK(has_note(runk.diagnostics, "unknown_drm_type:com.example.unknown"));

  // Case 4b: no license headers.
  s = base_hls();
  DrmDesc m;
  m.type = "widevine";
  m.licenseUrl = "https://lic.example/x";
  s.drm = m;
  const TranslatedStream ro = translate(s, Target::Omega);
  CHECK_STR(prop_or(ro, "inputstream.adaptive.license_key"), "https://lic.example/x"); // bare
  CHECK(ro.diagnostics.empty()); // all optionals at defaults: nothing unexpressed
  const TranslatedStream rp = translate(s, Target::Piers);
  const std::string want_min =
      "{\"com.widevine.alpha\":{\"force_single_session\":false,"
      "\"persistent_storage\":false,\"secure_decoder\":false,"
      "\"pre_init_data\":\"\",\"priority\":0,\"license\":{"
      "\"server_url\":\"https://lic.example/x\",\"use_http_get_request\":false,"
      "\"req_params\":\"\",\"req_data\":\"\",\"wrapper\":\"\",\"unwrapper\":\"\","
      "\"unwrapper_params\":{},\"keyids\":{}}}}";
  CHECK_STR(prop_or(rp, "inputstream.adaptive.drm"), want_min); // no req_headers/init_data/cert keys
  CHECK(prop_or(rp, "inputstream.adaptive.drm").find("req_headers") ==
        std::string::npos);

  // Piers negative priority: default 0 + diagnostic.
  m.priority = -3;
  s.drm = m;
  const TranslatedStream rneg = translate(s, Target::Piers);
  CHECK_STR(prop_or(rneg, "inputstream.adaptive.drm"), want_min);
  CHECK(has_note(rneg.diagnostics, "negative_priority_defaulted"));
  const TranslatedStream rnegO = translate(s, Target::Omega);
  CHECK(has_note(rnegO.diagnostics, "unexpressed_drm_field:priority"));
}

void test_translate_dash_and_fairplay()
{
  // DASH Widevine/PlayReady on both targets: same IA path, DASH mimetype.
  StreamDesc s = base_hls();
  s.kind = StreamKind::Dash;
  s.url = "http://coax:7780/stream/def.mpd";
  DrmDesc d;
  d.type = "widevine";
  d.keySystem = "com.widevine.alpha";
  d.licenseUrl = "https://license.example/acquire";
  d.licenseHeaders = {{"X-Key", "v"}};
  s.drm = d;
  for (const Target t : {Target::Omega, Target::Piers})
  {
    const TranslatedStream r = translate(s, t);
    CHECK_STR(prop_or(r, "inputstream"), "inputstream.adaptive");
    CHECK_STR(prop_or(r, "mimetype"), "application/dash+xml");
    CHECK_STR(prop_or(r, "streamurl"), s.url);
    CHECK_STR(prop_or(r, "isrealtimestream"), "true");
    CHECK(prop(r, "manifest_type") == nullptr);
  }
  CHECK_STR(prop_or(translate(s, Target::Omega), "inputstream.adaptive.license_type"),
            "com.widevine.alpha");
  CHECK_STR(prop_or(translate(s, Target::Omega), "inputstream.adaptive.license_key"),
            "https://license.example/acquire|X-Key=v|R{SSM}|R");
  CHECK(prop_or(translate(s, Target::Piers), "inputstream.adaptive.drm")
            .find("{\"com.widevine.alpha\"") == 0);

  // FairPlay on Piers: AVPlayer properties, no IA, JSON license contract.
  s = base_hls();
  s.headers = {{"X-Token", "a&b=c"}};
  DrmDesc fp;
  fp.type = "fairplay";
  fp.keySystem = "com.apple.fps";
  fp.licenseUrl = "https://lic.example/fps";
  fp.licenseHeaders = {{"Authorization", "Bearer a&b"}};
  fp.serverCert = "Q0VSVA==";
  fp.contentId = "ckc://asset";
  fp.reqData = "UkVRREFUQQ==";
  fp.wrapper = "cbcs";
  fp.unwrapper = "custom";
  fp.unwrapperParams = {{"path_data", "dGVzdA=="}};
  s.drm = fp;
  const TranslatedStream rp = translate(s, Target::Piers);
  CHECK(prop(rp, "inputstream") == nullptr);
  CHECK(prop(rp, "inputstream.adaptive.drm") == nullptr);
  CHECK_STR(prop_or(rp, "mimetype"), "application/x-mpegURL");
  CHECK_STR(prop_or(rp, "streamurl"), s.url);
  CHECK_STR(prop_or(rp, "isrealtimestream"), "true");
  CHECK_STR(prop_or(rp, "avplayer.manifest_headers"), "X-Token=a%26b%3Dc");
  CHECK_STR(prop_or(rp, "avplayer.stream_headers"), "X-Token=a%26b%3Dc");
  const std::string want_fp =
      "{\"com.apple.fps\":{\"license\":{"
      "\"server_url\":\"https://lic.example/fps\","
      "\"server_certificate\":\"Q0VSVA==\","
      "\"req_headers\":\"Authorization=Bearer%20a%26b\","
      "\"req_data\":\"UkVRREFUQQ==\",\"wrapper\":\"cbcs\","
      "\"unwrapper\":\"custom\","
      "\"unwrapper_params\":{\"path_data\":\"dGVzdA==\"},"
      "\"content_id\":\"ckc://asset\"}}}";
  CHECK_STR(prop_or(rp, "avplayer.drm"), want_fp);

  // FairPlay with only a certificate URL.
  DrmDesc fpUrl;
  fpUrl.type = "fairplay";
  fpUrl.keySystem = "fairplay";
  fpUrl.licenseUrl = "https://lic.example/fps";
  fpUrl.serverCertUrl = "https://lic.example/cert";
  s = base_hls();
  s.drm = fpUrl;
  const TranslatedStream rpUrl = translate(s, Target::Piers);
  CHECK_STR(prop_or(rpUrl, "avplayer.drm"),
            "{\"com.apple.fps\":{\"license\":{"
            "\"server_url\":\"https://lic.example/fps\","
            "\"server_certificate_url\":\"https://lic.example/cert\"}}}");

  // FairPlay needs a certificate; Omega has no FairPlay path.
  DrmDesc fpNoCert;
  fpNoCert.type = "fairplay";
  fpNoCert.licenseUrl = "https://lic.example/fps";
  s = base_hls();
  s.drm = fpNoCert;
  for (const Target t : {Target::Omega, Target::Piers})
  {
    const TranslatedStream r = translate(s, t);
    CHECK_STR(prop_or(r, "streamurl"), s.url);
    CHECK(prop(r, "avplayer.drm") == nullptr);
    CHECK(prop(r, "inputstream") == nullptr);
    CHECK(has_note(r.diagnostics,
                   t == Target::Omega ? "fairplay_unsupported"
                                      : "drm_server_certificate_missing"));
  }
  DrmDesc fpCert;
  fpCert.type = "fairplay";
  fpCert.licenseUrl = "https://lic.example/fps";
  fpCert.serverCert = "Q0VSVA==";
  s = base_hls();
  s.drm = fpCert;
  const TranslatedStream rOmega = translate(s, Target::Omega);
  CHECK(prop(rOmega, "streamurl") != nullptr && prop(rOmega, "avplayer.drm") == nullptr);
  CHECK(has_note(rOmega.diagnostics, "fairplay_unsupported"));

  // FairPlay is HLS only.
  s = base_hls();
  s.kind = StreamKind::Dash;
  s.drm = fpCert;
  const TranslatedStream rDash = translate(s, Target::Piers);
  CHECK(prop(rDash, "avplayer.drm") == nullptr);
  CHECK(has_note(rDash.diagnostics, "fairplay_requires_hls"));

  // Parse the new wire fields and kind.
  ParseDiagnostics diag;
  const std::vector<ChannelDesc> parsed = parse_channels_json(R"JSON([
    {"uid":9001,"number":"1","name":"DASH","stream":{"kind":"dash",
      "url":"https://cdn/x.mpd","is_realtime":true,"drm":{
        "type":"widevine","key_system":"com.widevine.alpha",
        "license_url":"https://lic/x"}}},
    {"uid":9002,"number":"2","name":"FP","stream":{"kind":"hls",
      "url":"https://cdn/y.m3u8","is_realtime":true,"drm":{
        "type":"fairplay","key_system":"com.apple.fps",
        "license_url":"https://lic/fps","license_headers":{"X-Key":"v"},
        "server_certificate_url":"https://lic/cert","content_id":"asset-1",
        "req_data":"UkVR","wrapper":"cbcs","unwrapper":"u",
        "unwrapper_params":{"path_data":"cGF0aA=="}}}}])JSON", diag);
  CHECK(parsed.size() == 2);
  if (parsed.size() == 2)
  {
    CHECK(parsed[0].stream.kind == StreamKind::Dash);
    const TranslatedStream d0 = translate(parsed[0].stream, Target::Omega);
    CHECK_STR(prop_or(d0, "mimetype"), "application/dash+xml");
    CHECK(parsed[1].stream.drm.has_value());
    if (parsed[1].stream.drm)
    {
      const DrmDesc& p = *parsed[1].stream.drm;
      CHECK_STR(p.type, "fairplay");
      CHECK(p.serverCertUrl.has_value() && *p.serverCertUrl == "https://lic/cert");
      CHECK(p.contentId.has_value() && *p.contentId == "asset-1");
      CHECK(p.reqData.has_value() && *p.reqData == "UkVR");
      CHECK(p.wrapper.has_value() && *p.wrapper == "cbcs");
      CHECK(p.unwrapper.has_value() && *p.unwrapper == "u");
      CHECK(p.unwrapperParams.at("path_data") == "cGF0aA==");
    }
  }
}

void test_translate_fallbacks_and_overrides()
{
  // Case 5: unknown drm.type -> plain fallback + diagnostic.
  StreamDesc s = base_hls();
  DrmDesc d;
  d.type = "marlin";
  d.licenseUrl = "https://lic.example/m";
  s.drm = d;
  for (const Target t : {Target::Omega, Target::Piers})
  {
    const TranslatedStream r = translate(s, t);
    CHECK_STR(prop_or(r, "streamurl"), s.url);
    CHECK(prop(r, "inputstream") == nullptr);
    CHECK(has_note(r.diagnostics, "unknown_drm_type:marlin"));
  }

  // Case 6: unknown kind -> plain fallback + diagnostic.
  s = base_ts();
  s.kind = StreamKind::Unknown;
  for (const Target t : {Target::Omega, Target::Piers})
  {
    const TranslatedStream r = translate(s, t);
    CHECK_STR(prop_or(r, "streamurl"), s.url);
    CHECK(prop(r, "mimetype") == nullptr);
    CHECK(has_note(r.diagnostics, "unknown_kind"));
  }

  // Case 7 (+3b): extra_properties last, verbatim, wins collisions.
  s = base_hls();
  s.extraProperties = {{"inputstream", "inputstream.ffmpegdirect"},
                       {"streamurl", "override://x"},
                       {"custom_prop", "v"}};
  for (const Target t : {Target::Omega, Target::Piers})
  {
    const TranslatedStream r = translate(s, t);
    CHECK_STR(prop_or(r, "inputstream"), "inputstream.ffmpegdirect");
    CHECK_STR(prop_or(r, "streamurl"), "override://x");
    CHECK_STR(prop_or(r, "custom_prop"), "v");
  }

  // Case 9: empty url -> empty set + diagnostic; empty-url WINS
  // over extras, dropped loudly naming the keys.
  s = base_hls();
  s.url = "";
  s.extraProperties = {{"custom_prop", "v"}, {"zzz_extra", "w"}};
  for (const Target t : {Target::Omega, Target::Piers})
  {
    const TranslatedStream r = translate(s, t);
    CHECK(r.properties.empty());
    CHECK(has_note(r.diagnostics, "empty_url"));
    CHECK(has_note(r.diagnostics, "extra_properties_dropped_empty_url:custom_prop,zzz_extra"));
  }
  s.extraProperties.clear();
  const TranslatedStream r9bare = translate(s, Target::Omega);
  CHECK(r9bare.properties.empty());
  CHECK(has_note(r9bare.diagnostics, "empty_url"));
  CHECK(!has_note(r9bare.diagnostics, "extra_properties_dropped_empty_url"));
}

void test_translate_long_license()
{
  // IA-style Omega split (case 8a/8b), safe limit 1023 for
  // char[1024]: URL ONLY split, license_key first field empty,
  // IA concatenates license_url+append over that empty field.
  StreamDesc s = base_hls();
  DrmDesc d;
  d.type = "widevine";
  s.drm = d;
  const std::string kLicUrl = "inputstream.adaptive.license_url";
  const std::string kLicAppend = "inputstream.adaptive.license_url_append";
  const std::string kLicKey = "inputstream.adaptive.license_key";

  // Boundary 1023: single pipe prop, no split, no diagnostic.
  d.licenseUrl = std::string(1023, 'u');
  s.drm = d;
  const TranslatedStream r1023 = translate(s, Target::Omega);
  CHECK(prop(r1023, kLicKey) != nullptr);
  CHECK(prop_or(r1023, kLicKey).size() == 1023);
  CHECK(prop(r1023, kLicUrl) == nullptr);
  CHECK(prop(r1023, kLicAppend) == nullptr);
  CHECK(!has_note(r1023.diagnostics, "license_url_long"));

  // Boundary 1024: split 1023 + 1, license_key = "|" (empty url field).
  d.licenseUrl = std::string(1024, 'u');
  s.drm = d;
  const TranslatedStream r1024 = translate(s, Target::Omega);
  CHECK_STR(prop_or(r1024, kLicKey), "|");
  CHECK(prop_or(r1024, kLicUrl).size() == 1023);
  CHECK_STR(prop_or(r1024, kLicAppend), "u");
  CHECK_STR(prop_or(r1024, kLicUrl) + prop_or(r1024, kLicAppend), d.licenseUrl);
  CHECK(has_note(r1024.diagnostics, "license_url_long"));
  CHECK(!has_note(r1024.diagnostics, "license_url_too_long"));

  // Boundary 1025: split 1023 + 2.
  d.licenseUrl = std::string(1025, 'u');
  s.drm = d;
  const TranslatedStream r1025 = translate(s, Target::Omega);
  CHECK(prop_or(r1025, kLicUrl).size() == 1023);
  CHECK(prop_or(r1025, kLicAppend).size() == 2);
  CHECK_STR(prop_or(r1025, kLicUrl) + prop_or(r1025, kLicAppend), d.licenseUrl);

  // Headers-bearing long URL: URL split only; headers stay in
  // license_key after the empty first field.
  d.licenseUrl = std::string(1100, 'u');
  d.licenseHeaders = {{"Authorization", "Bearer a&b"}};
  s.drm = d;
  const TranslatedStream rh = translate(s, Target::Omega);
  CHECK_STR(prop_or(rh, kLicKey), "|Authorization=Bearer%20a%26b|R{SSM}|R");
  CHECK(prop_or(rh, kLicUrl).size() == 1023);
  CHECK(prop_or(rh, kLicAppend).size() == 77);
  CHECK_STR(prop_or(rh, kLicUrl) + prop_or(rh, kLicAppend), d.licenseUrl);
  CHECK_STR(prop_or(rh, "inputstream.adaptive.license_type"), "com.widevine.alpha");
  CHECK(prop(rh, "inputstream.adaptive.drm_legacy") == nullptr); // single-form
  CHECK(has_note(rh.diagnostics, "license_url_long"));

  // Largest fittable split: 2046 = 1023 + 1023.
  d.licenseHeaders.clear();
  d.licenseUrl = std::string(2046, 'u');
  s.drm = d;
  const TranslatedStream r2046 = translate(s, Target::Omega);
  CHECK(prop_or(r2046, kLicAppend).size() == 1023);
  CHECK(!has_note(r2046.diagnostics, "license_url_too_long"));

  // Append would exceed 1023 (2047, and >2048): too_long + plain
  // fallback — no adaptive/license props, never silent overflow.
  for (const std::size_t n : {std::size_t(2047), std::size_t(2100)})
  {
    d.licenseUrl = std::string(n, 'u');
    s.drm = d;
    const TranslatedStream rt = translate(s, Target::Omega);
    CHECK(has_note(rt.diagnostics, "license_url_long"));
    CHECK(has_note(rt.diagnostics, "license_url_too_long"));
    CHECK(prop(rt, "inputstream") == nullptr);
    CHECK(prop(rt, kLicKey) == nullptr);
    CHECK(prop(rt, kLicUrl) == nullptr);
    CHECK_STR(prop_or(rt, "streamurl"), s.url); // plain fallback
  }

  // Clearkey long URL: drm_legacy split form (empty url field),
  // license_url props carry the URL; still no license_key.
  DrmDesc ck;
  ck.type = "clearkey";
  ck.licenseUrl = std::string(1100, 'c');
  ck.licenseHeaders = {{"X-Key", "v=1"}};
  s.drm = ck;
  const TranslatedStream rck = translate(s, Target::Omega);
  CHECK_STR(prop_or(rck, "inputstream.adaptive.drm_legacy"),
            "org.w3.clearkey||X-Key=v%3D1");
  CHECK(prop(rck, kLicKey) == nullptr);
  CHECK(prop_or(rck, kLicUrl).size() == 1023);
  CHECK(prop_or(rck, kLicAppend).size() == 77);
  CHECK_STR(prop_or(rck, kLicUrl) + prop_or(rck, kLicAppend), ck.licenseUrl);
  CHECK(has_note(rck.diagnostics, "license_url_long"));

  // ...emit in full on Piers (no split, no diagnostics).
  d.licenseHeaders.clear();
  d.licenseUrl = std::string(1100, 'u');
  s.drm = d;
  const TranslatedStream rp = translate(s, Target::Piers);
  const std::string json = prop_or(rp, "inputstream.adaptive.drm");
  CHECK(json.find(d.licenseUrl) != std::string::npos);
  CHECK(prop(rp, kLicUrl) == nullptr);
  CHECK(!has_note(rp.diagnostics, "license_url_long"));
}

const char* kChannelsJson = R"JSON([
 {"uid":1001,"number":"6001","name":"TS One","logo":"http://img/ts.png",
  "group":"News","groups":["News","Live"],
  "stream_url":"http://mirror.invalid/wrong.ts",
  "stream":{"kind":"ts","url":"http://coax:7780/stream/ts.uuid.ts","is_realtime":true}},
 {"uid":1002,"number":"2.1","name":"HLS One","logo":"",
  "group":"Sports","groups":["Sports"],
  "stream_url":"http://coax:7780/stream/hls.m3u8",
  "stream":{"kind":"hls","url":"http://coax:7780/stream/hls.m3u8","is_realtime":false,
    "headers":{"User-Agent":"Coax PVR/1.0","X-Token":"a&b=c"}}},
 {"uid":1000000005,"number":"","name":"DRM One","logo":"",
  "group":"Movies",
  "stream_url":"http://coax:7780/stream/drm.m3u8",
  "stream":{"kind":"hls","url":"http://coax:7780/stream/drm.m3u8","is_realtime":true,
    "drm":{"type":"widevine","key_system":"com.widevine.alpha",
     "license_url":"https://license.example/acquire",
     "license_headers":{"Authorization":"Bearer a&b","X-Key":"v=1"},
     "use_http_get":true,"server_certificate":"CERTDATA","init_data":"INITB64",
     "priority":7,"force_single_session":true}}},
 {"uid":1004,"number":"2.10","name":"Mystery","logo":"","group":"Misc",
  "stream_url":"http://coax:7780/stream/mystery",
  "stream":{"kind":"dash-weird","url":"http://coax:7780/stream/mystery"}},
 {"uid":1005,"number":"7","name":"Mirror Only","logo":"","group":"Misc",
  "stream_url":"http://coax:7780/stream/mirror.ts"}
])JSON";

void test_parse_channels()
{
  ParseDiagnostics diag;
  const std::vector<ChannelDesc> ch = parse_channels_json(kChannelsJson, diag);
  CHECK(ch.size() == 5);
  if (ch.size() != 5)
    return;

  CHECK(ch[0].uid == 1001);
  CHECK_STR(ch[0].number, "6001");
  CHECK(ch[0].groups.size() == 2);
  CHECK(ch[0].stream.kind == StreamKind::Ts);
  // stream.url authoritative over the (deliberately wrong) mirror.
  CHECK_STR(ch[0].stream.url, "http://coax:7780/stream/ts.uuid.ts");
  CHECK(ch[0].stream.isRealtime);
  CHECK(ch[0].stream.headers.empty());

  CHECK(ch[1].stream.kind == StreamKind::Hls);
  CHECK(!ch[1].stream.isRealtime);
  CHECK(ch[1].stream.headers.size() == 2);
  CHECK_STR(ch[1].stream.headers.at("X-Token"), "a&b=c");

  CHECK(ch[2].uid == 1000000005u); // game-pool uid >= 1e9 fits uint32
  CHECK_STR(ch[2].number, "");
  CHECK(ch[2].groups.size() == 1 && ch[2].groups[0] == "Movies"); // from "group"
  CHECK(ch[2].stream.drm.has_value());
  if (ch[2].stream.drm)
  {
    const DrmDesc& d = *ch[2].stream.drm;
    CHECK_STR(d.type, "widevine");
    CHECK_STR(d.keySystem, "com.widevine.alpha");
    CHECK_STR(d.licenseUrl, "https://license.example/acquire");
    CHECK(d.licenseHeaders.size() == 2);
    CHECK(d.useHttpGet);
    CHECK(d.serverCert.has_value() && *d.serverCert == "CERTDATA");
    CHECK(d.initData.has_value() && *d.initData == "INITB64");
    CHECK(d.priority == 7);
    CHECK(d.forceSingleSession);
  }

  CHECK(ch[3].stream.kind == StreamKind::Unknown); // unknown kind retained as Unknown
  CHECK_STR(ch[3].stream.url, "http://coax:7780/stream/mystery"); // url retained
  CHECK(!ch[3].stream.isRealtime); // absent -> false default
  CHECK(has_note(diag.notes, "unknown_kind:dash-weird"));

  // Mirror used only because "stream" is absent.
  CHECK(ch[4].stream.kind == StreamKind::Unknown);
  CHECK_STR(ch[4].stream.url, "http://coax:7780/stream/mirror.ts");
  CHECK(has_note(diag.notes, "stream_absent_using_mirror"));

  // End-to-end: parsed DRM stream translates like the direct fixture.
  const TranslatedStream rp = translate(ch[2].stream, Target::Piers);
  CHECK(prop_or(rp, "inputstream.adaptive.drm").find("INITB64") != std::string::npos);

  // Malformed / wrong shapes -> empty + diagnostic, never an exception.
  ParseDiagnostics bad;
  CHECK(parse_channels_json("{not json", bad).empty());
  CHECK(has_note(bad.notes, "malformed_json"));
  ParseDiagnostics bad2;
  CHECK(parse_channels_json("{\"a\":1}", bad2).empty());
  CHECK(has_note(bad2.notes, "channels_not_array"));

  // Wrong-typed fields -> defaults + notes; good header entries kept.
  // (Valid uid here so the entry is not uid-0-skipped; see below.)
  const char* wrong = R"JSON([{"uid":4242,"number":5,"name":true,"logo":123,
    "group":"G","groups":"notarray","stream_url":42,
    "stream":{"kind":9,"url":false,"is_realtime":"yes",
      "headers":{"Good":"ok","Bad":42},"extra_properties":{"x":"y"},"drm":"nope"}}])JSON";
  ParseDiagnostics wdiag;
  const std::vector<ChannelDesc> w = parse_channels_json(wrong, wdiag);
  CHECK(w.size() == 1);
  if (w.size() == 1)
  {
    CHECK(w[0].uid == 4242);
    CHECK_STR(w[0].number, "");
    CHECK(w[0].stream.kind == StreamKind::Unknown);
    CHECK_STR(w[0].stream.url, "");
    CHECK(!w[0].stream.drm.has_value());
    CHECK(w[0].stream.headers.size() == 1);
    CHECK_STR(w[0].stream.headers.at("Good"), "ok");
    CHECK_STR(w[0].stream.extraProperties.at("x"), "y");
    CHECK(w[0].groups.size() == 1 && w[0].groups[0] == "G");
  }
  CHECK(has_note(wdiag.notes, "stream.kind_wrong_type"));
  CHECK(has_note(wdiag.notes, "stream.drm_wrong_type"));

  // Channels with uid 0 (wrong-typed, missing, or explicit 0) are
  // SKIPPED with a note; valid neighbours are kept (B3 prep).
  ParseDiagnostics sdiag;
  const std::vector<ChannelDesc> skipped = parse_channels_json(
      R"JSON([{"uid":"oops","name":"BadUid"},{"name":"NoUid"},
              {"uid":0,"name":"Zero"},{"uid":77,"name":"Good"}])JSON",
      sdiag);
  CHECK(skipped.size() == 1);
  if (skipped.size() == 1)
    CHECK(skipped[0].uid == 77);
  CHECK(has_note(sdiag.notes, "channel_uid_zero_skipped"));
  CHECK(has_note(sdiag.notes, "channel.uid_wrong_type"));
}

void test_parse_epg_caps_lineups()
{
  const char* epg = R"JSON([
   {"epg_uid":11,"channel_uid":1001,"start":1765632000,"end":1765635600,
    "title":"Show A","subtitle":"Sub A","plot":"Plot A","season":0,"episode":0,"year":0},
   {"epg_uid":12,"channel_uid":1001,"start":1765635600,"end":1765639200,
    "title":"Show B","subtitle":"","plot":"","season":3,"episode":5,"year":2026}
  ])JSON";
  ParseDiagnostics diag;
  const std::vector<EpgDesc> e = parse_epg_json(epg, diag);
  CHECK(e.size() == 2);
  if (e.size() == 2)
  {
    CHECK(e[0].epgUid == 11 && e[0].channelUid == 1001);
    CHECK(e[0].start == 1765632000 && e[0].end == 1765635600);
    CHECK(e[0].season == 0 && e[0].episode == 0 && e[0].year == 0);
    CHECK(e[1].season == 3 && e[1].episode == 5 && e[1].year == 2026);
    CHECK_STR(e[0].subtitle, "Sub A");
  }
  ParseDiagnostics bad;
  CHECK(parse_epg_json("[{\"epg_uid\":1}", bad).empty());
  CHECK(has_note(bad.notes, "malformed_json"));

  // coax sends season/episode as ints: a string is a wrong type (note + 0),
  // and a note about one field does not fail the whole answer.
  ParseDiagnostics sdiag;
  const std::vector<EpgDesc> se = parse_epg_json(
      R"JSON([{"epg_uid":21,"channel_uid":1,"start":1,"end":2,"title":"A","season":"2","episode":"S04E09"}])JSON",
      sdiag);
  CHECK(se.size() == 1);
  if (se.size() == 1)
    CHECK(se[0].season == 0 && se[0].episode == 0);
  CHECK(has_note(sdiag.notes, "epg.season_wrong_type"));
  CHECK(has_note(sdiag.notes, "epg.episode_wrong_type"));
  CHECK(!sdiag.failed);
  CHECK(bad.failed); // malformed JSON above
  ParseDiagnostics shape;
  CHECK(parse_epg_json("{}", shape).empty());
  CHECK(shape.failed);

  // Lineups with empty id are SKIPPED with a note (B3 prep).
  ParseDiagnostics skdiag;
  const std::vector<LineupDesc> sklu = parse_lineups_json(
      R"JSON([{"id":"","name":"Empty"},{"name":"Missing"},{"id":"main","name":"Main","enabled":true}])JSON",
      skdiag);
  CHECK(sklu.size() == 1);
  if (sklu.size() == 1)
    CHECK_STR(sklu[0].id, "main");
  CHECK(has_note(skdiag.notes, "lineup_empty_id_skipped"));

  ParseDiagnostics ldiag;
  const std::vector<LineupDesc> lu = parse_lineups_json(
      R"JSON([{"id":"main","name":"Main","enabled":true},{"id":"news","name":"News","enabled":false}])JSON",
      ldiag);
  CHECK(lu.size() == 2);
  if (lu.size() == 2)
  {
    CHECK_STR(lu[0].id, "main");
    CHECK(lu[0].enabled);
    CHECK(!lu[1].enabled);
  }
  // Unknown drm.type is retained verbatim by the parser (translator decides).
  ParseDiagnostics ddiag;
  const std::vector<ChannelDesc> u = parse_channels_json(
      R"JSON([{"uid":9,"number":"9","name":"U","stream":{"kind":"hls","url":"http://x/y.m3u8","drm":{"type":"fairplay","license_url":"https://lic/x"}}}])JSON",
      ddiag);
  CHECK(u.size() == 1 && u[0].stream.drm.has_value());
  if (u.size() == 1 && u[0].stream.drm)
    CHECK_STR(u[0].stream.drm->type, "fairplay");
}

void test_mdns()
{
  const std::string q = mdns_query("_coax._tcp.local");
  CHECK(q.size() == 12 + 6 + 5 + 6 + 1 + 4); // header + labels + terminator + qtype/qclass
  CHECK(q[5] == 1 && q[7] == 0);
  CHECK(q.find(std::string("\x05_coax\x04_tcp\x05local\0", 18)) != std::string::npos);

  // Build a response with one TXT record: url=http://192.168.1.5:7780 and path=/pvr/v1.
  auto u16 = [](std::string& out, unsigned v) {
    out.push_back(static_cast<char>((v >> 8) & 0xFF));
    out.push_back(static_cast<char>(v & 0xFF));
  };
  auto name = [](std::string& out, const char* n) {
    std::string text(n);
    std::size_t pos = 0;
    while (pos < text.size())
    {
      const std::size_t dot = text.find('.', pos);
      const std::size_t end = dot == std::string::npos ? text.size() : dot;
      out.push_back(static_cast<char>(end - pos));
      out.append(text, pos, end - pos);
      pos = end + 1;
    }
    out.push_back('\0');
  };
  auto txt = [](std::string& out, const std::string& item) {
    out.push_back(static_cast<char>(item.size()));
    out.append(item);
  };

  std::string ans;
  u16(ans, 0); u16(ans, 0x8400); u16(ans, 0); u16(ans, 1); u16(ans, 0); u16(ans, 0);
  name(ans, "Coax test._coax._tcp.local");
  u16(ans, 16); u16(ans, 0x8001);
  u16(ans, 0); u16(ans, 120);
  std::string rdata;
  txt(rdata, "url=http://192.168.1.5:7780");
  txt(rdata, "path=/pvr/v1");
  u16(ans, static_cast<unsigned>(rdata.size()));
  ans += rdata;

  const std::vector<std::string> urls = mdns_urls(ans);
  CHECK(urls.size() == 1);
  if (urls.size() == 1)
    CHECK_STR(urls.front(), "http://192.168.1.5:7780");
  CHECK(mdns_urls("short").empty());
  CHECK(mdns_urls(q).empty()); // a query, not a response

  // Another service's TXT url= is ignored, and a non-http value is rejected.
  std::string other;
  u16(other, 0); u16(other, 0x8400); u16(other, 0); u16(other, 2); u16(other, 0); u16(other, 0);
  for (const auto& [owner, value] : std::vector<std::pair<const char*, const char*>>{
           {"evil.local", "url=http://192.168.1.99:7780"},
           {"Coax test._coax._tcp.local", "url=ftp://192.168.1.5:7780"}})
  {
    name(other, owner);
    u16(other, 16); u16(other, 0x8001);
    u16(other, 0); u16(other, 120);
    std::string item;
    txt(item, value);
    u16(other, static_cast<unsigned>(item.size()));
    other += item;
  }
  CHECK(mdns_urls(other).empty());

  // A compression pointer that loops is malformed and must not hang.
  std::string loop;
  u16(loop, 0); u16(loop, 0x8400); u16(loop, 0); u16(loop, 1); u16(loop, 0); u16(loop, 0);
  loop.push_back(static_cast<char>(0xC0));
  loop.push_back(static_cast<char>(0x0C));
  u16(loop, 16); u16(loop, 0x8001);
  u16(loop, 0); u16(loop, 120);
  u16(loop, 0);
  CHECK(mdns_urls(loop).empty());
}

struct FakeTransport : ITransport
{
  std::map<std::string, HttpResponse> by_suffix;
  HttpResponse fallback{200, "[]"};
  bool throw_it = false;
  std::string last_url;
  std::map<std::string, std::string> last_headers;

  HttpResponse get(const std::string& url,
                   const std::map<std::string, std::string>& headers) override
  {
    last_url = url;
    last_headers = headers;
    if (throw_it)
      throw std::runtime_error("boom");
    for (const auto& kv : by_suffix)
    {
      const std::string& suf = kv.first;
      if (url.size() >= suf.size() && url.compare(url.size() - suf.size(), suf.size(), suf) == 0)
        return kv.second;
    }
    return fallback;
  }
};

void test_client()
{
  // Exact-URL keys (suffix "/pvr/v1/lineups" would also match the
  // channels/epg URLs, so the fake is keyed by full URL here).
  FakeTransport exact;
  exact.by_suffix["http://coax:7780/pvr/v1/lineups/main/channels"] =
      HttpResponse{200, kChannelsJson};
  exact.by_suffix["http://coax:7780/pvr/v1/lineups"] =
      HttpResponse{200, R"JSON([{"id":"main","name":"Main","enabled":true}])JSON"};
  exact.by_suffix["http://coax:7780/pvr/v1/lineups/main/epg?channel=1001&start=10&end=20"] =
      HttpResponse{200, "[]"};

  CoaxClient client("http://coax:7780/", exact); // trailing slash normalized
  const std::vector<ChannelDesc> ch = client.channels("main");
  CHECK(ch.size() == 5);
  CHECK_STR(exact.last_url, "http://coax:7780/pvr/v1/lineups/main/channels");

  const std::vector<LineupDesc> lu = client.lineups();
  CHECK(lu.size() == 1);
  CHECK_STR(exact.last_url, "http://coax:7780/pvr/v1/lineups");

  CHECK(client.diagnostics().notes.empty());
  CHECK(!client.diagnostics().failed);

  const std::vector<EpgDesc> e = client.epg("main", 1001, 10, 20);
  CHECK(e.empty());
  CHECK_STR(exact.last_url,
            "http://coax:7780/pvr/v1/lineups/main/epg?channel=1001&start=10&end=20");

  // HTTP error -> empty + diagnostic; next clean call resets diagnostics.
  exact.by_suffix["http://coax:7780/pvr/v1/lineups/gone/channels"] =
      HttpResponse{404, "not json at all"};
  CHECK(client.channels("gone").empty());
  CHECK(has_note(client.diagnostics().notes, "http_status:404"));
  CHECK(client.diagnostics().failed);
  CHECK(client.channels("main").size() == 5);
  CHECK(!has_note(client.diagnostics().notes, "http_status"));

  // Transport exception -> empty + diagnostic, nothing escapes.
  exact.throw_it = true;
  CHECK(client.channels("main").empty());
  CHECK(has_note(client.diagnostics().notes, "transport_exception"));
  CHECK(client.diagnostics().failed);

  // Malformed body with HTTP 200 -> empty + parse diagnostic.
  exact.throw_it = false;
  exact.by_suffix["http://coax:7780/pvr/v1/lineups/main/channels"] =
      HttpResponse{200, "{broken"};
  CHECK(client.channels("main").empty());
  CHECK(has_note(client.diagnostics().notes, "malformed_json"));
  CHECK(client.diagnostics().failed);

  // diagnostics() is BY VALUE: a held snapshot is unaffected by the
  // next call (per-call reset still applies to the/client's copy).
  const ParseDiagnostics snap = client.diagnostics();
  CHECK(has_note(snap.notes, "malformed_json"));
  exact.by_suffix["http://coax:7780/pvr/v1/lineups/main/channels"] =
      HttpResponse{200, kChannelsJson};
  CHECK(client.channels("main").size() == 5);
  CHECK(has_note(snap.notes, "malformed_json")); // snapshot unchanged
  CHECK(!has_note(client.diagnostics().notes, "malformed_json"));

  // A note about one field (a null logo) is not a failed fetch: the
  // adapter keeps the server and the channel cache.
  exact.by_suffix["http://coax:7780/pvr/v1/lineups/soft/channels"] = HttpResponse{
      200, R"JSON([{"uid":1,"number":"1","name":"A","logo":null,"stream":{"kind":"ts","url":"http://c/stream/a.ts"}}])JSON"};
  CHECK(client.channels("soft").size() == 1);
  CHECK(has_note(client.diagnostics().notes, "channel.logo_wrong_type"));
  CHECK(!client.diagnostics().failed);
}

void test_session_and_stream_urls()
{
  CHECK_STR(strip_trailing_slashes("http://coax:7780//"), "http://coax:7780");
  CHECK_STR(json_escape("a\"b\\c\n"), "\"a\\\"b\\\\c\\n\"");

  CHECK_STR(session_cookie_from_headers(
                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                "SET-COOKIE:  coax_session=abc123; Path=/; HttpOnly\r\n\r\n"),
            "coax_session=abc123");
  CHECK_STR(session_cookie_from_headers("Set-Cookie: other=1\r\nSet-Cookie: coax_session=z\n"),
            "coax_session=z");
  CHECK_STR(session_cookie_from_headers("Set-Cookie: other=1; coax_session=no\r\n"), "");
  CHECK_STR(session_cookie_from_headers(""), "");

  const std::string base = "https://tunnel.example";
  // coax's own stream: pointed at the address this client uses, and it may carry the cookie.
  StreamDesc own = base_ts();
  CHECK(rewrite_stream_url(own, base));
  CHECK_STR(own.url, "https://tunnel.example/stream/abc.ts");
  CHECK(is_own_stream(own, base));

  // A provider URL with /stream/ in the middle: no rewrite, no cookie.
  StreamDesc provider = base_hls();
  provider.url = "https://cdn.example/live/stream/x.m3u8";
  CHECK(!rewrite_stream_url(provider, base));
  CHECK_STR(provider.url, "https://cdn.example/live/stream/x.m3u8");
  CHECK(!is_own_stream(provider, base));

  // A DRM manifest whose path starts with /stream/ is the provider's: untouched.
  StreamDesc drm = base_hls();
  drm.url = "https://cdn.example/stream/x.mpd";
  drm.drm = full_drm();
  CHECK(!rewrite_stream_url(drm, base));
  CHECK_STR(drm.url, "https://cdn.example/stream/x.mpd");
  drm.url = base + "/stream/x.mpd";
  CHECK(!is_own_stream(drm, base));

  // Another host that only starts like the base, and an empty base.
  StreamDesc lookalike = base_ts();
  lookalike.url = "https://tunnel.example.evil/stream/a.ts";
  CHECK(!is_own_stream(lookalike, base));
  CHECK(!is_own_stream(own, ""));
  CHECK(!rewrite_stream_url(own, ""));
}

void test_translate_value_too_long()
{
  // Omega cuts any property value at 1024 bytes: say which, never silently.
  StreamDesc s = base_hls();
  s.url = "https://cdn.example/" + std::string(1100, 'u') + ".m3u8";
  const TranslatedStream omega = translate(s, Target::Omega);
  CHECK(has_note(omega.diagnostics, "value_too_long:streamurl"));
  CHECK(!has_note(translate(s, Target::Piers).diagnostics, "value_too_long"));
  CHECK(!has_note(translate(base_hls(), Target::Omega).diagnostics, "value_too_long"));
}

} // namespace

int main()
{
  test_header_encoder();
  test_parse_number();
  test_translate_ts();
  test_translate_hls_clear();
  test_translate_drm_full();
  test_translate_drm_variants();
  test_translate_dash_and_fairplay();
  test_translate_fallbacks_and_overrides();
  test_translate_long_license();
  test_parse_channels();
  test_parse_epg_caps_lineups();
  test_client();
  test_mdns();
  test_session_and_stream_urls();
  test_translate_value_too_long();

  std::cout << "test_core: " << g_checks << " checks, " << g_failures
            << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
