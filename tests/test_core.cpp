// SPDX-License-Identifier: GPL-2.0-or-later
// Core tests: one binary with its own small assert main, no Kodi SDK and no
// curl. Build and run (from the repo root):
//   mkdir -p build && clang++ -std=c++17 -Wall -Wextra -Isrc/core -Ithird_party \
//     tests/test_core.cpp src/core/*.cpp -o build/test_core && ./build/test_core
//
// tests/fixtures/ holds copies of the answers coax's own tests record
// (tests/fixtures/clientapi/ in the coax repository).
// tests/translator-cases.md is the table of the properties.

#include "CoaxClient.h"
#include "DrmWatch.h"
#include "Mdns.h"
#include "Parse.h"
#include "Play.h"
#include "Playing.h"
#include "Report.h"
#include "Session.h"
#include "Translate.h"

#include <json.hpp>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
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

std::string fixture(const std::string& name)
{
  const std::string here = __FILE__; // CI runs from outside the repo root
  std::ifstream in(here.substr(0, here.find_last_of("/\\") + 1) + "fixtures/" + name);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (text.empty())
    report_fail(__FILE__, __LINE__, "cannot read fixture " + name);
  return text;
}

const std::string kBase = "http://coax:7780";
const std::string kToken = "made-up-token-shown-to-this-device-once";
const std::string kMedia = "ZGV2aWNlLWlkfHUxfDE3MDAwMjE2MDB8c2lnbmF0dXJl";
const std::string kSource = "https://cdn.example/live/x.m3u8";

struct Request
{
  std::string method;
  std::string url;
  std::string body;
  Headers headers;
  bool has_token() const { return headers.count("Authorization") != 0; }
};

// Answers by "METHOD url"; anything else is 404. guard: only a request with
// "Bearer <guard>" is answered, others get a 401 (away from home). An address with
// coax's media token (?t=) and the source's own need no Bearer.
struct FakeTransport : ITransport
{
  std::map<std::string, HttpResponse> answers;
  std::string guard;
  bool throw_it = false;
  std::vector<Request> requests;

  HttpResponse answer(const Request& r)
  {
    requests.push_back(r);
    if (throw_it)
      throw std::runtime_error("boom");
    const auto it = answers.find(r.method + " " + r.url);
    const bool login = r.url.find("/client/v1/login") != std::string::npos;
    const bool open = r.url.find("?t=" + kMedia) != std::string::npos || r.url.rfind("https://cdn.example/", 0) == 0;
    if (!guard.empty() && !login && !open)
    {
      const auto auth = r.headers.find("Authorization");
      if (auth == r.headers.end() || auth->second != "Bearer " + guard)
        return {401, "{\"error\": \"Sign in first.\"}"};
    }
    return it == answers.end() ? HttpResponse{404, "{}"} : it->second;
  }
  HttpResponse get(const std::string& url, const Headers& headers) override
  {
    return answer({"GET", url, "", headers});
  }
  HttpResponse post(const std::string& url, const std::string& body, const Headers& headers) override
  {
    return answer({"POST", url, body, headers});
  }
  int count(const std::string& part) const
  {
    int n = 0;
    for (const Request& r : requests)
      n += r.url.find(part) != std::string::npos;
    return n;
  }
};

// The channel of one fixture, as the client hands it over.
ChannelDesc fixture_channel(const std::string& name, const std::string& base = kBase)
{
  FakeTransport t;
  t.answers["GET " + base + "/client/v1/lineups/main/channels"] = {200, "[" + fixture(name) + "]"};
  CoaxClient client(base, t);
  const std::vector<ChannelDesc> channels = client.channels("main");
  CHECK(client.diagnostics().notes.empty());
  CHECK(channels.size() == 1);
  return channels.empty() ? ChannelDesc{} : channels.front();
}

// Encoder example + unicode bytes (UTF-8 values are encoded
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

void test_parse_channels()
{
  const ChannelDesc ts = fixture_channel("channel-ts.json");
  CHECK(ts.uid == 1);
  CHECK_STR(ts.number, "2.1");
  CHECK_STR(ts.name, "Raccoon Network HD");
  CHECK_STR(ts.logo, "http://logo/1.png");
  CHECK(ts.groups == std::vector<std::string>{"News"});
  CHECK(ts.streams.size() == 1);
  if (ts.streams.size() == 1)
  {
    CHECK(ts.streams[0].kind == StreamKind::Ts);
    CHECK_STR(ts.streams[0].url, "http://coax:7780/stream/u1.ts");
    CHECK(ts.streams[0].isRealtime);
    CHECK(!ts.streams[0].encrypted);
  }
  CHECK(fixture_channel("channel-hls.json").streams.at(0).kind == StreamKind::Hls);
  CHECK(fixture_channel("channel-unplayable.json").streams.empty()); // listed all the same

  const StreamDesc wv = fixture_channel("channel-widevine.json").streams.at(0);
  CHECK(wv.encrypted);
  CHECK_STR(wv.url, "");
  CHECK_STR(wv.drm.type, "widevine");
  CHECK_STR(wv.drm.keySystem, "com.widevine.alpha");
  CHECK_STR(wv.drm.manifestUrl, "http://coax:7780/client/v1/drm/3/widevine/manifest");
  CHECK_STR(wv.drm.licenseUrl, "http://coax:7780/client/v1/drm/3/widevine/license");
  const StreamDesc fp = fixture_channel("channel-fairplay.json").streams.at(0);
  CHECK_STR(fp.drm.certificateUrl, "http://coax:7780/client/v1/drm/3/fairplay/certificate");
  CHECK_STR(fp.drm.serverCert, "Q0VSVA==");
  CHECK_STR(fp.drm.contentId, "asset-1");

  // coax's own addresses are pointed at the address this client uses.
  const std::string away = "https://tunnel.example";
  CHECK_STR(fixture_channel("channel-ts.json", away).streams.at(0).url,
            "https://tunnel.example/stream/u1.ts");
  const StreamDesc far = fixture_channel("channel-fairplay.json", away).streams.at(0);
  CHECK_STR(far.drm.manifestUrl, "https://tunnel.example/client/v1/drm/3/fairplay/manifest");
  CHECK_STR(far.drm.licenseUrl, "https://tunnel.example/client/v1/drm/3/fairplay/license");
  CHECK_STR(far.drm.certificateUrl, "https://tunnel.example/client/v1/drm/3/fairplay/certificate");
  std::string other = "https://cdn.example/live/stream/x.m3u8"; // /stream/ not at the start
  rewrite_to_base(other, "/stream/", away);
  CHECK_STR(other, "https://cdn.example/live/stream/x.m3u8");

  // Malformed / wrong shapes: empty and failed, never an exception.
  ParseDiagnostics bad;
  CHECK(parse_channels_json("{not json", bad).empty());
  CHECK(has_note(bad.notes, "malformed_json") && bad.failed);
  ParseDiagnostics bad2;
  CHECK(parse_channels_json("{\"a\":1}", bad2).empty());
  CHECK(has_note(bad2.notes, "channels_not_array") && bad2.failed);

  // Wrong-typed fields: defaults and notes, the answer still counts.
  ParseDiagnostics w;
  const std::vector<ChannelDesc> odd = parse_channels_json(
      R"JSON([{"uid":4242,"number":5,"name":true,"logo":null,"group":"G","groups":"x","new_key":1,
        "streams":[7,{"kind":9,"url":false,"is_realtime":"yes"},{"kind":"hls","drm":"nope"},
                   {"kind":"smoke","url":"http://x/y"}]},
        {"uid":8,"streams":{}},{"uid":"oops"},{"name":"NoUid"},{"uid":0}])JSON", w);
  CHECK(!w.failed);
  CHECK(odd.size() == 2); // the three without a uid are skipped
  CHECK(has_note(w.notes, "channel_uid_zero_skipped"));
  CHECK(has_note(w.notes, "channel.logo_wrong_type"));
  CHECK(has_note(w.notes, "channel.streams_nonobject_entry"));
  CHECK(has_note(w.notes, "channel.streams_wrong_type"));
  CHECK(has_note(w.notes, "unknown_kind:smoke"));
  if (odd.size() == 2 && odd[0].streams.size() == 3)
  {
    CHECK(odd[0].groups == std::vector<std::string>{"G"});
    CHECK(odd[0].streams[0].kind == StreamKind::Unknown);
    CHECK(odd[0].streams[1].encrypted); // never taken for a clear stream
    CHECK(odd[1].streams.empty());
  }
  else
    CHECK(false);
}

void test_parse_epg_and_lineups()
{
  ParseDiagnostics diag;
  const std::vector<EpgDesc> e = parse_epg_json(fixture("epg.json"), diag);
  CHECK(e.size() == 1 && diag.notes.empty());
  if (e.size() == 1)
  {
    CHECK(e[0].epgUid == 1134289772u && e[0].channelUid == 1);
    CHECK(e[0].start == 1700000000 && e[0].end == 1700003600);
    CHECK_STR(e[0].title, "News");
    CHECK_STR(e[0].subtitle, "Morning");
    CHECK_STR(e[0].plot, "The news");
    CHECK(e[0].season == 1 && e[0].episode == 4 && e[0].year == 0);
  }
  ParseDiagnostics bad;
  CHECK(parse_epg_json("[{\"epg_uid\":1}", bad).empty());
  CHECK(has_note(bad.notes, "malformed_json") && bad.failed);
  ParseDiagnostics soft;
  CHECK(parse_epg_json(R"JSON([{"epg_uid":21,"season":"2"}])JSON", soft).size() == 1);
  CHECK(has_note(soft.notes, "epg.season_wrong_type") && !soft.failed);
  ParseDiagnostics shape;
  CHECK(parse_epg_json("{}", shape).empty() && shape.failed);

  ParseDiagnostics ldiag;
  const std::vector<LineupDesc> lu = parse_lineups_json(fixture("lineups.json"), ldiag);
  CHECK(lu.size() == 1 && ldiag.notes.empty());
  if (lu.size() == 1)
  {
    CHECK_STR(lu[0].id, "main");
    CHECK_STR(lu[0].name, "Main");
    CHECK(lu[0].enabled);
  }
  ParseDiagnostics skip;
  CHECK(parse_lineups_json(R"JSON([{"id":""},{"id":"a","enabled":false}])JSON", skip).size() == 1);
  CHECK(has_note(skip.notes, "lineup_empty_id_skipped"));
}

void test_client()
{
  FakeTransport t;
  const std::string api = "GET " + kBase + "/client/v1";
  t.answers[api + "/server"] = {200, fixture("server.json")};
  t.answers[api + "/lineups"] = {200, fixture("lineups.json")};
  t.answers[api + "/lineups/my%20tv/channels"] = {200, "[" + fixture("channel-ts.json") + "]"};
  t.answers[api + "/lineups/my%20tv/epg?channel=1&start=10&end=20"] = {200, fixture("epg.json")};

  CoaxClient client(kBase + "/", t); // trailing slash
  CHECK_STR(client.server_version(), "1.3.0");
  CHECK(client.lineups().size() == 1);
  CHECK(client.channels("my tv").size() == 1);
  CHECK(client.epg("my tv", 1, 10, 20).size() == 1);
  CHECK(client.diagnostics().notes.empty() && !client.diagnostics().failed);

  CHECK(client.channels("gone").empty());
  CHECK(has_note(client.diagnostics().notes, "http_status:404") && client.diagnostics().failed);
  const ParseDiagnostics snapshot = client.diagnostics();
  CHECK(client.lineups().size() == 1); // a clean call starts clean
  CHECK(client.diagnostics().notes.empty());
  CHECK(has_note(snapshot.notes, "http_status:404")); // by value

  t.throw_it = true;
  CHECK(client.lineups().empty());
  CHECK(has_note(client.diagnostics().notes, "transport_exception") && client.diagnostics().failed);
  t.throw_it = false;
  t.answers[api + "/lineups"] = {200, "{broken"};
  CHECK(client.lineups().empty());
  CHECK(client.diagnostics().failed);
  t.answers[api + "/server"] = {200, "[]"};
  CHECK_STR(client.server_version(), "");
}

void test_typed_server_url()
{
  CHECK_STR(typed_server_url(""), "");
  CHECK_STR(typed_server_url("192.168.1.10:7780/"), "http://192.168.1.10:7780");
  CHECK_STR(typed_server_url("https://coax.example.com"), "https://coax.example.com");
}

// A session on `t` with a fixed clock; what it saved and told the user is kept.
struct Desk
{
  explicit Desk(FakeTransport& t) : session(t)
  {
    session.save = [this](const SavedToken& s) { stored = s; };
    session.log = [this](bool attention, const std::string& text) {
      if (attention)
        ++asked;
      all += text + "\n";
    };
    session.now = [this] { return clock; };
    session.deviceName = device_name("den");
  }
  std::time_t clock = 1000;
  SavedToken stored;
  int asked = 0;
  std::string all;
  Session session;
};

void allow_login(FakeTransport& t, const std::string& base = kBase)
{
  t.answers["POST " + base + "/client/v1/login"] = {200, fixture("login.json")};
}

void test_session_at_home()
{
  // No account: no header, no sign-in.
  FakeTransport t;
  t.answers["GET " + kBase + "/client/v1/lineups"] = {200, fixture("lineups.json")};
  Desk d(t);
  d.session.configure(kBase, "", "");
  CHECK(CoaxClient(kBase, d.session).lineups().size() == 1);
  CHECK(t.requests.size() == 1 && !t.requests[0].has_token());
  // An account that coax does not ask for is not used either: a sign-in makes a device.
  d.session.configure(kBase, "Sam", "secret");
  CHECK(CoaxClient(kBase, d.session).lineups().size() == 1);
  CHECK(t.requests.size() == 2 && !t.requests[1].has_token());

  // Require sign-in at home: the user is told once what to fill in.
  t.guard = kToken;
  d.session.configure(kBase, "", "");
  CoaxClient client(kBase, d.session);
  client.lineups();
  client.lineups();
  CHECK(has_note(client.diagnostics().notes, "http_status:401"));
  CHECK(t.count("/login") == 0);
  CHECK(d.asked == 1);
}

void test_session_sign_in()
{
  FakeTransport t;
  t.guard = kToken;
  t.answers["GET " + kBase + "/client/v1/lineups"] = {200, fixture("lineups.json")};
  allow_login(t);
  Desk d(t);
  d.session.configure(kBase + "/", "Sam", "se\"cret");
  CoaxClient client(kBase, d.session);
  CHECK(client.lineups().size() == 1); // 401, sign in, again
  CHECK(t.requests.size() == 3);
  CHECK(!t.requests[1].has_token());
  CHECK_STR(t.requests[1].body, "{\"name\":\"Sam\",\"password\":\"se\\\"cret\","
                                "\"device_name\":\"Kodi (den)\",\"kind\":\"tv\"}");
  CHECK_STR(t.requests[1].headers.at("Content-Type"), "application/json");
  CHECK_STR(t.requests[2].headers.at("Authorization"), "Bearer " + kToken);
  client.lineups();
  CHECK(t.count("/login") == 1); // the token lasts
  CHECK_STR(d.stored.token, kToken);
  CHECK_STR(d.stored.base, kBase);
  CHECK(d.all.find(kToken) == std::string::npos && d.all.find("cret") == std::string::npos);

  // The stored token is used after a restart, without a sign-in.
  const SavedToken back = parse_saved_token(saved_token_json(d.stored));
  CHECK(back.base == kBase && back.user == "Sam" && back.token == kToken);
  CHECK(parse_saved_token("garbage").token.empty());
  Desk again(t);
  again.session.restore(back);
  again.session.configure(kBase, "Sam", "se\"cret");
  CHECK(CoaxClient(kBase, again.session).lineups().size() == 1);
  CHECK(t.count("/login") == 1);

  // Revoked: one new sign-in, and the request again.
  t.guard = "newer";
  t.answers["POST " + kBase + "/client/v1/login"] = {200, "{\"token\":\"newer\"}"};
  CHECK(client.lineups().size() == 1);
  CHECK(t.count("/login") == 2);
  CHECK_STR(d.stored.token, "newer");

  // coax answers 401 to a token it just gave: not a new device per request.
  t.guard = "never";
  client.lineups();
  client.lineups();
  CHECK(t.count("/login") == 3);
}

void test_session_refused()
{
  // A bad token and an account that no longer works: at home the request goes through without.
  FakeTransport t;
  Desk d(t);
  d.session.restore({kBase, "Sam", "old"});
  d.session.configure(kBase, "Sam", "wrong");
  t.guard = "x";
  t.answers["POST " + kBase + "/client/v1/login"] = {401, fixture("error.json")};
  CoaxClient client(kBase, d.session);
  client.lineups();
  CHECK(t.requests.size() == 3); // with the token, sign-in, without
  CHECK(!t.requests[2].has_token());
  CHECK(d.stored.token.empty() && d.session.authorization(kBase).empty());
  d.clock += 100000;
  client.lineups();
  CHECK(t.count("/login") == 1); // refused: not again until a setting changes
  CHECK(d.asked == 1);
  d.session.configure(kBase, "Sam", "wrong"); // saved, nothing changed
  client.lineups();
  CHECK(t.count("/login") == 1);

  t.answers["POST " + kBase + "/client/v1/login"] = {403, "{}"};
  d.session.configure(kBase, "Sam", "right");
  client.lineups();
  client.lineups();
  CHECK(t.count("/login") == 2 && d.asked == 2);

  // 429: 15 minutes. No answer: 30 seconds.
  t.answers["POST " + kBase + "/client/v1/login"] = {429, "{}"};
  d.session.configure(kBase, "Sam", "other");
  client.lineups();
  d.clock += 899;
  client.lineups();
  CHECK(t.count("/login") == 3);
  t.answers["POST " + kBase + "/client/v1/login"] = {0, ""};
  d.clock += 1;
  client.lineups();
  CHECK(t.count("/login") == 4);
  d.clock += 29;
  client.lineups();
  CHECK(t.count("/login") == 4);
  d.clock += 1;
  client.lineups();
  CHECK(t.count("/login") == 5);
}

void test_session_servers()
{
  const std::string other = "http://other:7780";
  FakeTransport t;
  t.guard = kToken;
  allow_login(t);
  Desk d(t);
  // Found by mDNS (no typed server): no password, no stored token, whatever it answers.
  d.session.restore({kBase, "Sam", kToken});
  d.session.configure("", "Sam", "secret");
  CoaxClient(other, d.session).lineups();
  CHECK(t.count(other) == 1 && t.count(other + "/client/v1/login") == 0);
  for (const Request& r : t.requests)
    CHECK(!starts_with(r.url, other) || !r.has_token());
  CHECK(d.asked == 1);
  CHECK(!d.session.has_account(other));
  CHECK(d.stored.token.empty());
  // A host that only starts like the typed one is another host.
  d.session.configure(kBase, "Sam", "secret");
  CoaxClient(kBase + "1", d.session).lineups();
  CHECK(!t.requests.back().has_token() && t.count("/login") == 0);

  // From A to B: A's token is signed out at A, once, and B never sees it.
  t.requests.clear();
  CoaxClient(kBase, d.session).lineups();
  CHECK_STR(d.session.authorization(kBase), "Bearer " + kToken);
  d.session.configure(other, "Sam", "secret");
  CHECK(d.session.authorization(kBase).empty() && d.session.authorization(other).empty());
  // Kept in the file until the sign-out went out, so a restart in between still sends it.
  CHECK_STR(d.stored.token, kToken);
  {
    FakeTransport afterRestart;
    Desk next(afterRestart);
    next.session.restore(d.stored);
    next.session.configure(other, "Sam", "secret");
    CoaxClient(other, next.session).lineups();
    CHECK(afterRestart.count(kBase + "/client/v1/logout") == 1);
  }
  t.requests.clear();
  CoaxClient(other, d.session).lineups();
  CoaxClient(other, d.session).lineups();
  CHECK_STR(t.requests[0].url, kBase + "/client/v1/logout");
  CHECK(d.stored.token.empty() || d.stored.base == other);
  CHECK_STR(t.requests[0].headers.at("Authorization"), "Bearer " + kToken);
  CHECK(t.count("/logout") == 1);
  for (const Request& r : t.requests)
    CHECK(!starts_with(r.url, other) || !r.has_token());

  // Signed in to B, a stream kept from A gets nothing of B's.
  t.guard = "of-b";
  t.answers["POST " + other + "/client/v1/login"] = {200, "{\"token\":\"of-b\"}"};
  d.session.configure(other, "Sam", "changed");
  CoaxClient(other, d.session).lineups();
  CHECK_STR(d.session.authorization(other), "Bearer of-b");
  t.requests.clear();
  const TranslatedStream kept =
      play(fixture_channel("channel-ts.json"), kBase, d.session, {Target::Omega, false, true});
  CHECK_STR(prop_or(kept, "streamurl"), "http://coax:7780/stream/u1.ts");
  play(fixture_channel("channel-widevine.json"), kBase, d.session, {Target::Omega, false, true});
  CHECK(t.requests.size() == 1 && !t.requests[0].has_token());

  CHECK_STR(device_name(""), "Kodi");
  CHECK_STR(device_name(std::string(57, 'a')), "Kodi (" + std::string(57, 'a') + ")");
  CHECK_STR(device_name(std::string(56, 'a') + "\xC3\xA9"), "Kodi (" + std::string(56, 'a') + ")");
}

const Player kOmega{Target::Omega, false, true};
const Player kPiers{Target::Piers, false, true};
const Player kPiersApple{Target::Piers, true, true};

void test_play_clear()
{
  FakeTransport t;
  Desk d(t);
  d.session.configure(kBase, "", "");
  // At home without an account: the address as it is, and no request.
  for (const Player& p : {kOmega, kPiers})
  {
    const TranslatedStream ts = play(fixture_channel("channel-ts.json"), kBase, d.session, p);
    CHECK(ts.properties == (std::map<std::string, std::string>{
                               {"streamurl", "http://coax:7780/stream/u1.ts"},
                               {"mimetype", "video/mp2t"},
                               {"isrealtimestream", "true"}}));
    const TranslatedStream hls = play(fixture_channel("channel-hls.json"), kBase, d.session, p);
    CHECK(hls.properties == (std::map<std::string, std::string>{
                                {"streamurl", "http://coax:7780/stream/u4.m3u8"},
                                {"mimetype", "application/x-mpegURL"},
                                {"inputstream", "inputstream.adaptive"},
                                {"isrealtimestream", "true"}}));
  }
  CHECK(t.requests.empty());
  CHECK(play(fixture_channel("channel-unplayable.json"), kBase, d.session, kOmega).properties.empty());

  // An account at home that coax did not ask for: 400, and the address as it is.
  const std::string media = "GET " + kBase + "/client/v1/channels/4/media-token";
  t.answers[media] = {400, "{}"};
  d.session.configure(kBase, "Sam", "secret");
  CHECK_STR(prop_or(play(fixture_channel("channel-hls.json"), kBase, d.session, kOmega), "streamurl"),
            "http://coax:7780/stream/u4.m3u8");

  // Away: signs in, asks for the media token, and the lasting token is in no property.
  t.guard = kToken;
  allow_login(t);
  t.answers[media] = {200, fixture("media-token.json")};
  const TranslatedStream away = play(fixture_channel("channel-hls.json"), kBase, d.session, kPiers);
  CHECK_STR(prop_or(away, "streamurl"), "http://coax:7780/stream/u4.m3u8?t=" + kMedia);
  for (const auto& kv : away.properties)
    CHECK(kv.second.find(kToken) == std::string::npos);
  t.answers[media] = {503, "{}"};
  const TranslatedStream none = play(fixture_channel("channel-hls.json"), kBase, d.session, kPiers);
  CHECK(none.properties.empty() && has_note(none.diagnostics, "media_token_http_status:503"));

  ChannelDesc odd = fixture_channel("channel-hls.json");
  odd.streams[0].kind = StreamKind::Unknown;
  CHECK(has_note(play(odd, kBase, d.session, kOmega).diagnostics, "unknown_kind"));
}

void test_play_widevine()
{
  const ChannelDesc channel = fixture_channel("channel-widevine.json");
  const std::string manifest = "GET " + kBase + "/client/v1/drm/3/widevine/manifest";
  const std::string license = kBase + "/client/v1/drm/3/widevine/license";
  FakeTransport t;
  t.answers[manifest] = {302, "", kSource};
  Desk d(t);
  d.session.configure(kBase, "", "");
  // At home: no Authorization, and always four license fields.
  const TranslatedStream home = play(channel, kBase, d.session, kOmega);
  CHECK(home.properties == (std::map<std::string, std::string>{
                               {"streamurl", kSource},
                               {"mimetype", "application/x-mpegURL"},
                               {"inputstream", "inputstream.adaptive"},
                               {"isrealtimestream", "true"},
                               {"inputstream.adaptive.license_type", "com.widevine.alpha"},
                               {"inputstream.adaptive.license_key",
                                license + "|Content-Type=application%2Foctet-stream|R{SSM}|R"}}));

  t.guard = kToken;
  allow_login(t);
  d.session.configure(kBase, "Sam", "secret");
  const TranslatedStream omega = play(channel, kBase, d.session, kOmega);
  CHECK_STR(prop_or(omega, "inputstream.adaptive.license_key"),
            license + "|Authorization=Bearer%20" + kToken +
                "&Content-Type=application%2Foctet-stream|R{SSM}|R");
  CHECK_STR(prop_or(omega, "streamurl"), kSource); // the source gets no token
  CHECK(prop(omega, "inputstream.adaptive.stream_headers") == nullptr);
  const TranslatedStream piers = play(channel, kBase, d.session, kPiers);
  CHECK_STR(prop_or(piers, "inputstream.adaptive.drm"),
            "{\"com.widevine.alpha\":{\"force_single_session\":false,"
            "\"persistent_storage\":false,\"secure_decoder\":false,"
            "\"pre_init_data\":\"\",\"priority\":0,\"license\":{"
            "\"server_url\":\"" + license + "\",\"use_http_get_request\":false,"
            "\"req_headers\":\"Authorization=Bearer%20" + kToken +
            "&Content-Type=application%2Foctet-stream\","
            "\"req_params\":\"\",\"req_data\":\"\",\"wrapper\":\"\",\"unwrapper\":\"\","
            "\"unwrapper_params\":{},\"keyids\":{}}}}");
  CHECK(prop(piers, "inputstream.adaptive.license_key") == nullptr);
  ChannelDesc dash = channel;
  dash.streams[0].kind = StreamKind::Dash;
  CHECK_STR(prop_or(play(dash, kBase, d.session, kPiers), "mimetype"), "application/dash+xml");

  // What fails before the play moves on to the next stream.
  ChannelDesc both = channel;
  both.streams.push_back(fixture_channel("channel-ts.json").streams.at(0));
  both.uid = 1;
  t.answers["GET " + kBase + "/client/v1/channels/1/media-token"] = {200, fixture("media-token.json")};
  CHECK_STR(prop_or(play(both, kBase, d.session, kOmega), "streamurl"), kSource);
  for (const HttpResponse& bad :
       {HttpResponse{404, "{}"}, HttpResponse{502, "{}"}, HttpResponse{0, ""},
        HttpResponse{200, "#EXTM3U"}, HttpResponse{302, "", "file:///etc/x"},
        HttpResponse{302, "", "https://cdn.example/" + std::string(1100, 'u')}})
  {
    t.answers[manifest] = bad;
    const TranslatedStream next = play(both, kBase, d.session, kOmega);
    CHECK_STR(prop_or(next, "mimetype"), "video/mp2t");
    CHECK(next.diagnostics.size() == 1);
    CHECK(!has_note(next.diagnostics, "cdn.example"));
  }
  // The last of those is only too long for Omega.
  CHECK(has_note(play(channel, kBase, d.session, kOmega).diagnostics, "value_too_long:streamurl"));
  CHECK(!play(channel, kBase, d.session, kPiers).properties.empty());

  // coax lists the clear main stream first: the Widevine one is still tried first, and a manifest that is refused or
  // never answers leaves the clear one.
  ChannelDesc usual = both;
  std::swap(usual.streams[0], usual.streams[1]);
  t.answers[manifest] = {302, "", kSource};
  CHECK_STR(prop_or(play(usual, kBase, d.session, kOmega), "streamurl"), kSource);
  for (const HttpResponse& bad : {HttpResponse{424, "{}"}, HttpResponse{0, ""}})
  {
    t.answers[manifest] = bad;
    const TranslatedStream left = play(usual, kBase, d.session, kOmega);
    CHECK_STR(prop_or(left, "mimetype"), "video/mp2t");
    CHECK(has_note(left.diagnostics, "manifest_http_status:" + std::to_string(bad.status))); // tried, and first
  }
  // Keys that change inside the stream crash inputstream.adaptive: a DASH manifest that protects
  // but names no key leaves the clear stream, and nothing at all when there is none.
  ChannelDesc rotating = usual;
  const std::string guard = t.guard;
  t.guard.clear(); // the source is not coax: it asks for no sign-in
  rotating.streams[1].kind = StreamKind::Dash;
  t.answers[manifest] = {302, "", kSource};
  const std::string mpd = "GET " + std::string(kSource);
  t.answers[mpd] = {200, "<MPD><ContentProtection schemeIdUri=\"urn:mpeg:dash:mp4protection:2011\"/></MPD>"};
  const TranslatedStream unkeyed = play(rotating, kBase, d.session, kOmega);
  CHECK_STR(prop_or(unkeyed, "mimetype"), "video/mp2t");
  CHECK(has_note(unkeyed.diagnostics, "rotating_keys_unsupported"));
  // inputstream.adaptive stalls on the clear copy of these channels: Kodi's own player gets it.
  ChannelDesc copy = rotating;
  copy.streams[0] = fixture_channel("channel-hls.json").streams.at(0);
  const TranslatedStream own = play(copy, kBase, d.session, kOmega);
  CHECK_STR(prop_or(own, "mimetype"), "application/x-mpegURL");
  CHECK(own.properties.count("inputstream") == 0);
  CHECK(own.properties.count("isrealtimestream") == 0);
  t.answers[manifest] = {424, "{}"}; // any other reason for the clear stream leaves it as it was
  CHECK_STR(prop_or(play(copy, kBase, d.session, kOmega), "inputstream"), "inputstream.adaptive");
  CHECK_STR(prop_or(play(copy, kBase, d.session, kOmega), "isrealtimestream"), "true");
  t.answers[manifest] = {302, "", kSource};
  // Clear first, because it crashed or failed before or there is no CDM: the manifest is still read.
  const DrmFailed before{{copy.uid, {""}}};
  Player again = kOmega;
  again.drmFailed = &before;
  Player bare = kOmega;
  bare.widevine = false;
  for (const Player& p : {again, bare})
  {
    CHECK(play(copy, kBase, d.session, p).properties.count("inputstream") == 0);
    CHECK(play(copy, kBase, d.session, p).properties.count("isrealtimestream") == 0);
    t.answers[mpd] = {200, "<MPD/>"};
    CHECK_STR(prop_or(play(copy, kBase, d.session, p), "inputstream"), "inputstream.adaptive");
    t.answers[mpd] = {200, "<MPD><ContentProtection/></MPD>"};
  }
  // Another protected stream ahead of the clear one does not count as having asked.
  ChannelDesc apple2 = copy;
  apple2.streams.insert(apple2.streams.begin(), fixture_channel("channel-fairplay.json").streams.at(0));
  CHECK(play(apple2, kBase, d.session, bare).properties.count("inputstream") == 0);
  CHECK(play(apple2, kBase, d.session, bare).properties.count("isrealtimestream") == 0);
  ChannelDesc only = rotating;
  only.streams.erase(only.streams.begin());
  CHECK(play(only, kBase, d.session, kOmega).properties.empty());
  // A named key, a PSSH in the manifest, an unprotected or an unread manifest keep the protected one.
  for (const HttpResponse& fine :
       {HttpResponse{200, "<ContentProtection cenc:default_KID=\"0\"/>"},
        HttpResponse{200, "<ContentProtection><cenc:pssh>AA</cenc:pssh></ContentProtection>"},
        HttpResponse{200, "<MPD/>"}, HttpResponse{404, "<ContentProtection/>"}})
  {
    t.answers[mpd] = fine;
    CHECK_STR(prop_or(play(rotating, kBase, d.session, kOmega), "streamurl"), kSource);
  }
  // The source may send the request on: all the protected ones seen so far do.
  t.answers[mpd] = {302, "", "https://edge.example/x.mpd"};
  t.answers["GET https://edge.example/x.mpd"] = {200, "<MPD><ContentProtection/></MPD>"};
  CHECK_STR(prop_or(play(rotating, kBase, d.session, kOmega), "mimetype"), "video/mp2t");
  const int asked = d.asked;
  t.answers[mpd] = {401, ""};
  CHECK_STR(prop_or(play(rotating, kBase, d.session, kOmega), "streamurl"), kSource);
  CHECK(d.asked == asked); // the source's 401 is not a reason to ask for coax's sign-in
  t.answers.erase(mpd);
  t.guard = guard;
  // A FairPlay stream coax ranked above the Widevine one stays above it, wherever the clear one is listed.
  t.answers[manifest] = {302, "", kSource};
  t.answers["GET " + kBase + "/client/v1/drm/3/fairplay/manifest"] = {302, "", "https://cdn.example/fair.m3u8"};
  const StreamDesc fairplay = fixture_channel("channel-fairplay.json").streams.at(0);
  for (const std::size_t at : {0u, 1u}) // before the clear stream, and behind it
  {
    ChannelDesc apple = usual;
    apple.streams.insert(apple.streams.begin() + at, fairplay);
    CHECK_STR(prop_or(play(apple, kBase, d.session, kPiersApple), "streamurl"), "https://cdn.example/fair.m3u8");
    // Kodi 22 as it is, on a Mac too: FairPlay is passed over for Widevine, or for the clear stream without the library.
    CHECK(play(apple, kBase, d.session, kPiers).properties.count("inputstream.adaptive.drm") == 1);
    CHECK_STR(play(apple, kBase, d.session, Player{Target::Piers, false, false}).stream, "ts");
  }

  // No CDM found: Widevine last, not never.
  t.answers[manifest] = {302, "", kSource};
  Player noCdm = kOmega;
  noCdm.widevine = false;
  CHECK_STR(prop_or(play(both, kBase, d.session, noCdm), "mimetype"), "video/mp2t");
  CHECK_STR(prop_or(play(channel, kBase, d.session, noCdm), "streamurl"), kSource);

  // A license address that is not coax's would get the token: not played.
  ChannelDesc foreign = channel;
  foreign.streams[0].drm.licenseUrl = "https://evil.example/client/v1/drm/3/widevine/license";
  CHECK(has_note(play(foreign, kBase, d.session, kOmega).diagnostics, "drm_incomplete"));
  foreign.streams[0].drm.type = "playready";
  CHECK(has_note(play(foreign, kBase, d.session, kOmega).diagnostics, "unknown_drm_type"));
}

void test_play_widevine_warp()
{
  // coax lists a Widevine stream twice when it has a WARP endpoint: the twin's manifest address ends
  // warp/manifest and answers coax's own address with a t=, the license is the direct one's.
  const std::string direct = "GET " + kBase + "/client/v1/drm/3/widevine/manifest";
  const std::string warp = "GET " + kBase + "/client/v1/drm/3/widevine/warp/manifest";
  const std::string license = kBase + "/client/v1/drm/3/widevine/license";
  const std::string own = kBase + "/client/v1/drm/3/widevine/warp/index.m3u8?t=" + kMedia;
  ChannelDesc abroad = fixture_channel("channel-widevine.json");
  abroad.streams.push_back(abroad.streams[0]);
  abroad.streams[0].drm.manifestUrl = kBase + "/client/v1/drm/3/widevine/warp/manifest";
  ChannelDesc home = abroad;
  std::swap(home.streams[0], home.streams[1]);
  FakeTransport t;
  t.guard = kToken;
  allow_login(t);
  t.answers[direct] = {302, "", kSource};
  t.answers[warp] = {302, "", own};
  Desk d(t);
  d.session.configure(kBase, "Sam", "secret");

  // coax's order is kept: the WARP one first for a viewer abroad, the direct one first otherwise.
  CHECK_STR(prop_or(play(home, kBase, d.session, kOmega), "streamurl"), kSource);
  CHECK(t.count("/warp/") == 0);
  const int asked = t.count("widevine/manifest");
  const TranslatedStream omega = play(abroad, kBase, d.session, kOmega);
  CHECK_STR(prop_or(omega, "streamurl"), own);
  CHECK(t.count("widevine/manifest") == asked); // the direct one is not asked for
  // The same license address and headers as the direct entry, and the lasting token nowhere else.
  CHECK_STR(prop_or(omega, "inputstream.adaptive.license_key"),
            prop_or(play(home, kBase, d.session, kOmega), "inputstream.adaptive.license_key"));
  CHECK_STR(prop_or(omega, "inputstream.adaptive.license_key"),
            license + "|Authorization=Bearer%20" + kToken +
                "&Content-Type=application%2Foctet-stream|R{SSM}|R");
  for (const Player& p : {kOmega, kPiers})
  {
    const TranslatedStream out = play(abroad, kBase, d.session, p);
    CHECK(out.properties.size() == 6 - (p.target == Target::Piers)); // no header property for the manifest
    for (const auto& kv : out.properties)
      CHECK(kv.first.find("license") != std::string::npos || kv.first.find("drm") != std::string::npos ||
            kv.second.find(kToken) == std::string::npos);
  }
  // A WARP manifest coax refuses leaves the direct one, and the other way round.
  t.answers[warp] = {424, "{}"};
  const TranslatedStream fell = play(abroad, kBase, d.session, kOmega);
  CHECK_STR(prop_or(fell, "streamurl"), kSource);
  CHECK(has_note(fell.diagnostics, "manifest_http_status:424"));
  t.answers[warp] = {302, "", own};
  t.answers[direct] = {424, "{}"};
  CHECK_STR(prop_or(play(home, kBase, d.session, kOmega), "streamurl"), own);

  // A stream that Kodi got and that did not play: the twin next, watched, and the clear one after both.
  t.answers[direct] = {302, "", kSource};
  ChannelDesc clear = home;
  clear.streams.insert(clear.streams.begin(), fixture_channel("channel-hls.json").streams[0]);
  t.answers["GET " + kBase + "/client/v1/channels/3/media-token"] = {200, fixture("media-token.json")};
  for (const ChannelDesc& ch : {home, clear})
  {
    const bool has_clear = ch.streams.size() == 3;
    DrmFailed failed;
    Player after = kOmega;
    after.drmFailed = &failed;
    const TranslatedStream first = play(ch, kBase, d.session, after);
    CHECK_STR(prop_or(first, "streamurl"), kSource);
    CHECK(first.fallback && first.entry == ch.streams[has_clear].drm.manifestUrl);
    failed[ch.uid].insert(first.entry);
    const TranslatedStream twin = play(ch, kBase, d.session, after);
    CHECK_STR(prop_or(twin, "streamurl"), own);
    CHECK(twin.fallback == has_clear && twin.entry == kBase + "/client/v1/drm/3/widevine/warp/manifest");
    failed[ch.uid].insert(twin.entry);
    const TranslatedStream last = play(ch, kBase, d.session, after);
    CHECK(!last.fallback); // nothing is left to move on to
    CHECK_STR(last.stream, has_clear ? "hls" : "widevine");
    if (!has_clear)
      CHECK_STR(prop_or(last, "streamurl"), kSource); // coax's first again
    // Another channel's failures, and a crash (every protected stream at once).
    failed = {{ch.uid + 1, {""}}};
    CHECK_STR(prop_or(play(ch, kBase, d.session, after), "streamurl"), kSource);
    failed = {{ch.uid, {""}}};
    CHECK_STR(play(ch, kBase, d.session, after).stream, has_clear ? "hls" : "widevine");
  }

  // DASH: the MPD read for changing keys is coax's own, asked with its t= and no Authorization.
  const std::string mpd = kBase + "/client/v1/drm/3/widevine/warp/manifest.mpd?t=" + kMedia;
  abroad.streams[0].kind = abroad.streams[1].kind = StreamKind::Dash;
  t.answers[warp] = {302, "", mpd};
  t.requests.clear();
  const TranslatedStream dash = play(abroad, kBase, d.session, kPiers);
  CHECK_STR(prop_or(dash, "streamurl"), mpd);
  CHECK_STR(prop_or(dash, "mimetype"), "application/dash+xml");
  CHECK(t.requests.size() == 2 && t.requests.back().url == mpd && !t.requests.back().has_token());

  // A clear play asks protected manifests about changing keys until one is read, not its twin's too: each request
  // starts a play on coax.
  t.answers["GET " + mpd] = {200, "<MPD/>"};
  ChannelDesc both = abroad;
  both.streams.push_back(fixture_channel("channel-hls.json").streams[0]);
  const DrmFailed crashed{{both.uid, {""}}};
  Player after = kPiers;
  after.drmFailed = &crashed;
  t.requests.clear();
  CHECK_STR(play(both, kBase, d.session, after).stream, "hls");
  CHECK(t.count("/warp/manifest") == 2 && t.count("widevine/manifest") == 0); // the entry and its MPD
  // The first cannot be read (a source that refuses the viewer's place): the twin is asked, and its answer decides.
  for (const HttpResponse& refused : {HttpResponse{403, ""}, HttpResponse{0, ""}})
  {
    t.answers["GET " + mpd] = refused;
    for (const char* body : {"<MPD/>", "<MPD><ContentProtection/></MPD>"})
    {
      t.answers["GET " + kSource] = {200, body};
      t.requests.clear();
      const TranslatedStream judged = play(both, kBase, d.session, after);
      CHECK(t.count("/warp/manifest") == 2 && t.count("widevine/manifest") == 1 && t.count(kSource) == 1);
      CHECK(judged.properties.count("inputstream") == (std::string(body) == "<MPD/>"));
    }
  }
  t.answers.erase("GET " + kSource);
  t.answers[warp] = {424, "{}"}; // coax cannot give the first one's manifest at all
  t.requests.clear();
  play(both, kBase, d.session, after);
  CHECK(t.count("widevine/manifest") == 1);
  t.answers[warp] = {302, "", mpd};

  // coax's own MPD is the source's with its ContentProtection: keys that change skip the WARP entry like a direct
  // one, and both twins down to the clear stream, which then goes to Kodi's own player.
  const std::string unkeyed = "<MPD><ContentProtection schemeIdUri=\"urn:mpeg:dash:mp4protection:2011\"/></MPD>";
  t.answers["GET " + mpd] = {200, unkeyed};
  const TranslatedStream other = play(abroad, kBase, d.session, kPiers);
  CHECK_STR(prop_or(other, "streamurl"), kSource);
  CHECK(other.diagnostics == std::vector<std::string>{"rotating_keys_unsupported"});
  t.answers["GET " + kSource] = {200, unkeyed};
  CHECK(play(abroad, kBase, d.session, kPiers).properties.empty());
  for (const Player& p : {kPiers, after})
  {
    const TranslatedStream down = play(both, kBase, d.session, p);
    CHECK_STR(down.stream, "hls");
    CHECK(down.properties.count("inputstream") == 0 && down.properties.count("isrealtimestream") == 0);
    CHECK(p.drmFailed || down.diagnostics == std::vector<std::string>(2, "rotating_keys_unsupported"));
  }
}

void test_play_fairplay()
{
  ChannelDesc channel = fixture_channel("channel-fairplay.json");
  const std::string relay = kBase + "/client/v1/drm/3/fairplay/";
  FakeTransport t;
  t.answers["GET " + relay + "manifest"] = {302, "", kSource};
  t.answers["GET " + relay + "certificate"] = {200, std::string("\x00\xFF\x10\x80", 4)};
  Desk d(t);
  d.session.configure(kBase, "", "");
  const std::string head = "{\"com.apple.fps\":{\"license\":{\"server_url\":\"" + relay +
                           "license\",\"server_certificate\":\"";
  const std::string tail = "\",\"req_headers\":\"Content-Type=application%2Foctet-stream\","
                           "\"content_id\":\"asset-1\"}}}";
  const TranslatedStream r = play(channel, kBase, d.session, kPiersApple);
  CHECK(r.properties == (std::map<std::string, std::string>{
                            {"streamurl", kSource},
                            {"mimetype", "application/x-mpegURL"},
                            {"isrealtimestream", "true"},
                            {"avplayer.drm", head + "Q0VSVA==" + tail}}));
  CHECK(t.requests.size() == 1); // the certificate was inline
  channel.streams[0].drm.serverCert.clear();
  CHECK_STR(prop_or(play(channel, kBase, d.session, kPiersApple), "avplayer.drm"),
            head + "AP8QgA==" + tail);
  t.answers.erase("GET " + relay + "certificate");
  CHECK(has_note(play(channel, kBase, d.session, kPiersApple).diagnostics,
                 "certificate_http_status:404"));
  CHECK(has_note(play(channel, kBase, d.session, kPiers).diagnostics, "fairplay_unsupported"));
  CHECK(has_note(play(channel, kBase, d.session, kOmega).diagnostics, "fairplay_unsupported"));

  CHECK_STR(base64_encode(""), "");
  CHECK_STR(base64_encode("f"), "Zg==");
  CHECK_STR(base64_encode("fo"), "Zm8=");
  CHECK_STR(base64_encode("foo"), "Zm9v");
}

void test_mdns()
{
  const std::string q = mdns_query("_coax._tcp.local");
  CHECK(q.size() == 12 + 6 + 5 + 6 + 1 + 4); // header + labels + terminator + qtype/qclass
  CHECK(q[5] == 1 && q[7] == 0);
  CHECK(q.find(std::string("\x05_coax\x04_tcp\x05local\0", 18)) != std::string::npos);

  // Build a response with one TXT record: url, client and id.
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
  txt(rdata, "client=/client/v1");
  txt(rdata, "id=0b7c1f5e-3f0a-4c56-9a55-2f1c8d7e6a10");
  txt(rdata, "name=Coax raccoon-den");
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

void test_drm_watch()
{
  const std::string opened = "{\"method\":\"Player.OnPlay\",\"params\":{\"data\":{\"item\":{\"id\":7,\"type\":\"channel\"}}}}";
  const auto stop = [](const char* end) {
    return std::string("{\"method\":\"Player.OnStop\",\"params\":{\"data\":{\"end\":") + end +
           ",\"item\":{\"id\":7,\"type\":\"channel\"}}}}";
  };
  std::string buffer = opened + stop("true") + "{\"a\":\"}\\\"{\"";
  CHECK(split_json(buffer).size() == 2);
  CHECK_STR(buffer, "{\"a\":\"}\\\"{\"");

  DrmWatch watch;
  watch.handed(3);
  CHECK(watch.notification(stop("true")) == 0); // the stream before this one
  CHECK(!watch.idle());
  watch.notification(opened);
  CHECK(watch.notification(stop("false")) == 0 && watch.failed.empty()); // the viewer stopped it
  CHECK(watch.idle());
  watch.handed(3);
  watch.notification(opened);
  CHECK(watch.notification(stop("true")) == 7 && watch.failed.count(3) == 1);
  watch.handed(3, "twin"); // each failure is kept by its stream
  watch.notification(opened);
  CHECK(watch.notification(stop("true")) == 7 && watch.failed[3] == (std::set<std::string>{"", "twin"}));
  watch.handed(0);
  watch.notification(opened);
  CHECK(watch.notification(stop("true")) == 0);
  watch.handed(4); // never opened, then a film plays to its end
  std::string film = opened, ended = stop("true");
  film.replace(film.find("channel"), 7, "movie");
  ended.replace(ended.find("channel"), 7, "movie");
  watch.notification(film);
  CHECK(watch.notification(ended) == 0 && !watch.failed.count(4));

  // A channel with both: the protected one first; after it failed, the clear one, and no more watching.
  FakeTransport t;
  Desk d(t);
  d.session.configure(kBase, "", "");
  ChannelDesc both = fixture_channel("channel-widevine.json");
  both.streams.insert(both.streams.begin(), fixture_channel("channel-hls.json").streams[0]);
  t.answers["GET " + kBase + "/client/v1/drm/3/widevine/manifest"] = {302, "", kSource};
  Player player = kOmega;
  const TranslatedStream drm = play(both, kBase, d.session, player);
  CHECK(drm.fallback && drm.properties.count("inputstream.adaptive.license_type") == 1);
  const DrmFailed failed{{both.uid, {drm.entry}}};
  player.drmFailed = &failed;
  CHECK(!play(both, kBase, d.session, player).fallback);
  CHECK_STR(drm.stream, "widevine");
  CHECK_STR(play(both, kBase, d.session, player).stream, "hls");
  // The clear stream cannot be set up after all: the protected one again, but not watched, or it would loop.
  both.streams[0].kind = StreamKind::Unknown;
  const TranslatedStream again = play(both, kBase, d.session, player);
  CHECK(!again.fallback && again.properties.count("inputstream.adaptive.license_type") == 1);
}

void test_report_log()
{
  const std::string log =
      "2026-12-26 07:50:00.042 T:1    info <general>: pvr.coax: play uid=1 http://10.0.0.2:7780/stream/x?t=secret\n"
      "2026-12-26 07:50:01.000 T:1    info <general>: Addon Manager: Found addon: 'plugin.video.x'\n"
      "2026-12-26 07:50:02.000 T:1    info <general>: virtual bool CAESink::Initialize(): Opening default device Sam's AirPods\n"
      "        m_displayName     : ActiveAE Sam\n"
      "2026-12-26 07:50:03.000 T:1 warning <general>: VideoPlayer: /Users/sam/x host=tv.example failed\r\n";
  const std::string out = report_log(log);
  CHECK(out.find("secret") == std::string::npos && out.find("10.0.0.2") == std::string::npos);
  CHECK(out.find("Sam") == std::string::npos && out.find("/sam/") == std::string::npos);
  CHECK(out.find("tv.example") == std::string::npos && out.find("Addon Manager") == std::string::npos);
  CHECK(out.find("pvr coax: play uid=1 <address>") != std::string::npos);
  CHECK(std::count(out.begin(), out.end(), '\n') == 3);
  CHECK_STR(report_log(log, 1).substr(0, 23), "2026-12-26 07:50:03.000");
}

void test_report_calls()
{
  FakeTransport t;
  Desk d(t);
  d.session.configure(kBase, "keith", "pw");
  t.guard = "tok";
  t.answers["POST " + kBase + "/client/v1/login"] = {200, "{\"token\":\"tok\"}"};
  t.answers["GET " + kBase + "/client/v1/capabilities"] = {200, "{\"report\":true}"};
  t.answers["POST " + kBase + "/client/v1/report/preview"] = {200, "{\"what\":\"\",\"log\":\"clean\"}"};
  t.answers["POST " + kBase + "/client/v1/report"] = {429, "{\"error\":\"Five reports wait.\"}"};
  CHECK(takes_reports(d.session, kBase).ok);
  CHECK_STR(report_preview(d.session, kBase, "raw \xff").text, "clean");
  const ReportAnswer sent = send_report(d.session, kBase, "no sound", "", "1", "Linux");
  CHECK(!sent.ok);
  CHECK_STR(sent.text, "Five reports wait.");
  CHECK(t.requests.back().body.find("\"what\":\"no sound\"") != std::string::npos);
  // A new token is fetched by the POST itself: capabilities needs none.
  CHECK(!d.session.authorization(kBase).empty());
  t.guard = "tok2";
  t.answers["POST " + kBase + "/client/v1/login"] = {200, "{\"token\":\"tok2\"}"};
  CHECK_STR(report_preview(d.session, kBase, "x").text, "clean");

  t.answers["POST " + kBase + "/client/v1/report/preview"] = {200, "{}"};
  const ReportAnswer empty = report_preview(d.session, kBase, "x");
  CHECK(!empty.ok);
  CHECK_STR(empty.text, "coax gave an unreadable answer, HTTP 200");
  t.answers["GET " + kBase + "/client/v1/capabilities"] = {200, "{}"};
  CHECK(takes_reports(d.session, kBase).tooOld);
  t.answers["GET " + kBase + "/client/v1/capabilities"] = {0, ""};
  CHECK_STR(takes_reports(d.session, kBase).text, "");

  for (const char* line : {"Authorization: Bearer SECRET", "cookie: a=SECRET", "x-api-key=SECRET",
                           "license_key = <x>|Authorization=Bearer%20SECRET", "access_token=SECRET", "session=SECRET"})
    CHECK(report_log(std::string("2026-01-01 debug ffmpeg: ") + line + "\n").find("SECRET") == std::string::npos);
  CHECK(report_log("2026-01-01 info VideoPlayer: C:\\Users\\sam\\x\r\n").find("sam") == std::string::npos);
  CHECK(report_log("2026-01-01 info VideoPlayer: " + std::string(900, 'a') + "\n").size() == 501);
  std::string full;
  for (int i = 0; i < 2000; ++i)
    full += "2026-01-01 info VideoPlayer: " + std::string(900, 'a') + "\n";
  CHECK(report_log(full).size() <= 1000000);
}

} // namespace

// --- what plays, as reported to coax ---------------------------------------

struct Reporter
{
  Playing playing;
  std::vector<PlayingReport> sent;
  int ids = 0;
  Reporter()
  {
    playing.send = [this](const PlayingReport& r) { sent.push_back(r); };
    playing.newId = [this] { return "play-000" + std::to_string(++ids); };
    playing.listening(true, 0);
  }
  void tune(std::uint32_t uid, const std::string& stream, std::int64_t at)
  {
    playing.tune(uid, stream, {kBase, "Bearer t"}, at, at);
  }
  void event(const std::string& method, std::int64_t at, const std::string& type = "channel", bool end = false,
             bool reopening = false)
  {
    playing.kodi("{\"jsonrpc\":\"2.0\",\"method\":\"Player." + method + "\",\"params\":{\"data\":{\"end\":" +
                     (end ? "true" : "false") + ",\"item\":{\"id\":5,\"type\":\"" + type + "\"}}}}",
                 reopening, at);
  }
  void buffering(bool caching, std::int64_t at, bool media = true)
  {
    playing.kodi(std::string("{\"id\":\"state\",\"result\":{\"Player.Caching\":") + (caching ? "true" : "false") +
                     ",\"Player.HasMedia\":" + (media ? "true" : "false") + "}}",
                 false, at);
  }
  // state and play number of every report since the last call
  std::string states()
  {
    std::string out;
    for (const PlayingReport& r : sent)
    {
      const auto body = nlohmann::json::parse(r.body);
      out += body["cmcd"]["sta"].get<std::string>() + body["play"].get<std::string>().substr(8) + " ";
    }
    sent.clear();
    return out;
  }
};

void test_playing_sequence()
{
  Reporter r;
  r.tune(7, "hls", 0);
  r.event("OnStop", 100); // of what played before: not ours
  r.event("OnPlay", 200);
  r.buffering(true, 300); // starting is no stall
  r.event("OnAVStart", 1000);
  CHECK_STR(r.states(), "s1 p1 ");
  r.playing.tick(30999);
  CHECK(r.sent.empty());
  r.playing.tick(31000);
  CHECK_STR(r.states(), "p1 ");
  r.event("OnPause", 32000);
  r.playing.tick(62000); // paused too
  r.event("OnResume", 63000);
  CHECK_STR(r.states(), "a1 a1 p1 ");
  r.event("OnSeek", 64000);
  r.buffering(true, 65000); // the seek's own
  CHECK(r.sent.empty());
  r.buffering(false, 66000);
  r.buffering(false, 69000); // past it
  r.buffering(true, 70000);
  r.buffering(false, 72000);
  CHECK_STR(r.states(), "r1 p1 ");
  r.event("OnStop", 73000);
  const auto last = nlohmann::json::parse(r.sent.back().body);
  CHECK(last["cmcd"]["bsa"] == 1 && last["cmcd"]["bsda"] == 2000);
  CHECK_STR(r.states(), "q1 ");
  r.playing.tick(200000);
  CHECK(r.sent.empty() && !r.playing.active());
}

void test_playing_ends()
{
  Reporter r;
  r.tune(7, "ts", 0);
  r.event("OnPlay", 1);
  r.event("OnAVStart", 2);
  r.tune(8, "hls", 10); // channel change: the old play ends first
  CHECK_STR(r.states(), "s1 p1 q1 s2 ");
  r.event("OnStop", 11); // channel 7's
  r.event("OnPlay", 12);
  r.event("OnAVStart", 13);
  r.event("OnPlay", 20, "movie");
  CHECK_STR(r.states(), "p2 q2 ");
  r.tune(7, "hls", 30);
  r.event("OnPlay", 31);
  r.event("OnStop", 32, "channel", true); // held: it could be the channel before
  r.playing.tick(2032);
  CHECK_STR(r.states(), "s3 e3 ");
  r.tune(7, "hls", 40); // never starts
  r.playing.tick(30040);
  r.playing.tick(120040);
  CHECK_STR(r.states(), "s4 s4 q4 ");
  r.tune(7, "hls", 200000); // Kodi's stop goes missing
  r.event("OnPlay", 200001);
  for (int i = 0; i < 5; ++i)
    r.buffering(false, 200002 + i, false);
  CHECK_STR(r.states(), "s5 q5 ");
  r.tune(9, "", 300000); // nothing to play
  CHECK(r.sent.empty() && !r.playing.active());
  r.tune(7, "hls", 400000);
  r.event("OnPlay", 400001);
  r.event("OnAVStart", 400002);
  r.tune(9, "", 400003); // Kodi may stay on 7
  CHECK_STR(r.states(), "s6 p6 ");
  r.playing.tick(430002);
  CHECK_STR(r.states(), "p6 ");
}

// The channel changed while the one before was starting: its start and stop arrive after the new tune.
void test_playing_zap()
{
  for (const bool picture : {false, true})
  {
    Reporter r;
    r.tune(7, "hls", 0);
    r.tune(8, "hls", 100);
    r.event("OnPlay", 200); // 7's
    if (picture)
      r.event("OnAVStart", 300);
    r.event("OnStop", 400);
    r.event("OnPlay", 500); // 8's
    r.event("OnAVStart", 1500);
    r.playing.tick(5000);
    CHECK_STR(r.states(), picture ? "s1 q1 s2 p2 s2 p2 " : "s1 q1 s2 p2 ");
    CHECK(r.playing.active());
  }
  Reporter r;
  r.tune(7, "hls", 0);
  r.event("OnPlay", 100);
  r.event("OnStop", 200); // stopped by the viewer at once
  r.tune(8, "hls", 300);
  CHECK_STR(r.states(), "s1 q1 s2 ");
}

void test_playing_no_false_stall()
{
  Reporter r;
  r.tune(7, "hls", 0);
  r.event("OnPlay", 100);
  r.event("OnAVStart", 1000);
  r.buffering(true, 1100); // still filling at the start
  r.buffering(false, 2000);
  r.event("OnSeek", 20000);
  for (std::int64_t at = 21000; at <= 30000; at += 1000)
    r.buffering(true, at); // a long seek
  r.buffering(false, 31000);
  CHECK_STR(r.states(), "s1 p1 ");
  r.buffering(true, 32000);
  CHECK_STR(r.states(), "r1 ");
}

void test_playing_other_stream_and_body()
{
  Reporter r;
  r.tune(7, "widevine", 1000);
  r.event("OnPlay", 1100);
  r.event("OnAVStart", 2500);
  r.buffering(false, 3000);
  r.buffering(true, 4000);
  r.buffering(false, 4500);
  r.event("OnStop", 5000, "channel", true, true); // it failed; the channel is opened again
  r.tune(7, "hls", 6000);
  r.event("OnPlay", 6100);
  r.event("OnAVStart", 7000);
  CHECK_STR(r.states(), "s1 p1 r1 p1 s1 p1 ");
  r.playing.kodi(R"({"id":"video","result":{"currentvideostream":{"width":1920,"height":1080}}})", false, 8000);
  r.playing.kodi(R"x({"id":"fps","result":{"Player.Process(videofps)":"59.940"}})x", false, 8000);
  r.playing.tick(37000);
  CHECK(r.sent.size() == 1);
  if (r.sent.size() != 1)
    return;
  const auto body = nlohmann::json::parse(r.sent.at(0).body);
  CHECK(body == nlohmann::json::parse(
                    R"({"play":"play-0001","kind":"channel","id":"7","stream":"hls","width":1920,)"
                    R"("height":1080,"fps":59.94,"cmcd":{"sta":"p","msd":1500,"bsa":1,"bsda":500}})"));
}

// Kodi's events start late or stop for a while: what plays is found out by asking.
void test_playing_unheard()
{
  const auto live = [](Reporter& r, std::int64_t at, bool picture, bool paused = false) {
    r.playing.kodi(std::string(R"({"id":"state","result":{"Player.Caching":false,"Player.HasMedia":true,)") +
                       R"("Player.HasVideo":)" + (picture ? "true" : "false") + R"(,"Player.Paused":)" +
                       (paused ? "true" : "false") + R"(,"PVR.IsPlayingTV":true}})",
                   false, at);
  };
  {
    Reporter r; // tuned before the first connection, and playing by then
    r.playing.listening(false, 0);
    r.tune(7, "hls", 0);
    CHECK_STR(r.states(), "");
    r.playing.listening(true, 300000);
    r.playing.tick(300000); // the wait starts at the connection
    r.buffering(false, 300100); // something plays, not a channel
    CHECK_STR(r.states(), "");
    live(r, 300500, false); // opened, no picture yet
    CHECK_STR(r.states(), "");
    live(r, 301000, true);
    CHECK(r.sent.size() == 1 && r.sent.at(0).tapped == 0);
    CHECK(!nlohmann::json::parse(r.sent.at(0).body)["cmcd"].contains("msd")); // its start was not seen
    r.playing.tick(331000);
    r.event("OnStop", 340000);
    CHECK_STR(r.states(), "p1 p1 q1 ");
  }
  {
    Reporter r; // connected while Kodi was still opening it: from there on as usual
    r.playing.listening(false, 0);
    r.tune(7, "hls", 0);
    r.playing.listening(true, 500);
    r.event("OnPlay", 600);
    r.event("OnAVStart", 1500);
    CHECK_STR(r.states(), "s1 p1 ");
  }
  {
    Reporter r; // over before the connection: coax never hears of it
    r.playing.listening(false, 0);
    r.tune(7, "hls", 0);
    r.playing.listening(true, 20000);
    for (int i = 0; i < 9; ++i)
      r.buffering(false, 21000 + i, false);
    r.playing.tick(140000);
    CHECK(r.sent.empty() && !r.playing.active());
    r.playing.listening(false, 30000);
    r.tune(7, "hls", 30000);
    r.playing.listening(true, 31000);
    r.event("OnPlay", 32000, "movie");
    CHECK(r.sent.empty() && !r.playing.active());
  }
  {
    Reporter r; // Kodi takes long to open it
    r.playing.listening(false, 0);
    r.tune(7, "hls", 0);
    r.playing.listening(true, 500);
    for (int i = 1; i < 10; ++i)
      r.buffering(false, 500 + i * 1000, false);
    r.event("OnPlay", 10000);
    r.event("OnAVStart", 11000);
    CHECK_STR(r.states(), "s1 p1 ");
  }
  for (const bool still : {true, false})
  {
    Reporter r; // lost while it played: the same play goes on, or ends
    r.tune(7, "hls", 0);
    r.event("OnPlay", 100);
    r.event("OnAVStart", 1000);
    r.playing.listening(false, 20000);
    r.playing.listening(true, 24000);
    r.playing.tick(60000);
    CHECK_STR(r.states(), "s1 p1 ");
    if (still)
    {
      live(r, 61000, true, true);
      r.event("OnResume", 62000);
      CHECK_STR(r.states(), "a1 p1 ");
      continue;
    }
    for (int i = 0; i < 5; ++i)
      r.buffering(false, 61000 + i, false);
    CHECK_STR(r.states(), "q1 ");
  }
  {
    Reporter r; // lost while it buffered; a movie plays when Kodi is heard again
    r.tune(7, "hls", 0);
    r.event("OnPlay", 100);
    r.event("OnAVStart", 1000);
    r.buffering(false, 2000);
    r.buffering(true, 3000);
    r.playing.listening(false, 5000);
    r.playing.listening(true, 9000);
    CHECK_STR(r.states(), "s1 p1 r1 ");
    for (int i = 0; i < 5; ++i)
      r.buffering(false, 10000 + i);
    CHECK(r.sent.size() == 1 && nlohmann::json::parse(r.sent.at(0).body)["cmcd"]["bsda"] == 2000);
    CHECK_STR(r.states(), "q1 ");
  }
  for (const std::string type : {"channel", "movie"})
  {
    Reporter r; // lost before a picture: the channel's own goes on, a movie's ends it
    r.tune(7, "hls", 0);
    r.event("OnPlay", 100);
    r.playing.listening(false, 500);
    r.playing.listening(true, 900);
    r.event("OnAVStart", 1500, type);
    CHECK_STR(r.states(), type == "movie" ? "s1 q1 " : "s1 p1 ");
    CHECK(r.playing.active() == (type == "channel"));
  }
  {
    Reporter r; // lost right after its stop
    r.tune(7, "hls", 0);
    r.event("OnPlay", 100);
    r.event("OnStop", 200, "channel", true);
    r.playing.listening(false, 300);
    CHECK_STR(r.states(), "s1 e1 ");
  }
  {
    Reporter r; // a radio channel
    r.playing.listening(false, 0);
    r.tune(7, "hls", 0);
    r.playing.listening(true, 1000);
    r.playing.kodi(R"({"id":"state","result":{"Player.HasMedia":true,"Player.HasAudio":true,"PVR.IsPlayingRadio":true}})",
                   false, 2000);
    CHECK_STR(r.states(), "p1 ");
  }
}

void test_playing_delivery()
{
  const PlayingReport report{{kBase, "Bearer t"}, "play-0001", 1000, "{\"play\":\"play-0001\"}"};
  std::int64_t now = 1000;
  const auto clock = [&now] { return now; };
  const std::string capabilities = "GET " + kBase + "/client/v1/capabilities";
  FakeTransport t;
  PlayingDelivery delivery(t, clock);
  t.answers[capabilities] = {200, "{\"report\":true}"}; // an older coax
  CHECK(delivery.deliver(report) == 0);
  CHECK(delivery.deliver(report) == 0);
  CHECK(t.requests.size() == 1);

  FakeTransport u;
  PlayingDelivery other(u, clock);
  CHECK(other.deliver(report) == -1); // down: asked again with the next report
  u.answers[capabilities] = {200, "{\"playing\":30}"};
  u.answers["POST " + kBase + "/client/v1/playing"] = {500, ""};
  now = 10500; // the answer took a while: the play is that much older by now
  CHECK(other.deliver(report) == 30);
  CHECK(u.requests.size() == 3 && u.requests.back().body == "{\"elapsed\":9.5,\"play\":\"play-0001\"}");
  CHECK_STR(u.requests.back().headers.at("Authorization"), "Bearer t");
  CHECK(other.deliver(report) == 30);
  CHECK(u.requests.size() == 4); // no retry, no sign-in

  Reporter r;
  r.tune(7, "hls", 0);
  r.playing.interval("play-0001", -1); // unknown: keeps trying
  r.playing.tick(30000);
  CHECK(r.sent.size() == 2);
  r.playing.interval("play-0001", 0);
  r.playing.tick(60000);
  CHECK(r.sent.size() == 2);
}

int main()
{
  test_drm_watch();
  test_header_encoder();
  test_parse_number();
  test_typed_server_url();
  test_parse_channels();
  test_parse_epg_and_lineups();
  test_client();
  test_session_at_home();
  test_session_sign_in();
  test_session_refused();
  test_session_servers();
  test_play_clear();
  test_play_widevine();
  test_play_widevine_warp();
  test_play_fairplay();
  test_mdns();
  test_report_log();
  test_report_calls();
  test_playing_sequence();
  test_playing_ends();
  test_playing_zap();
  test_playing_no_false_stall();
  test_playing_other_stream_and_body();
  test_playing_unheard();
  test_playing_delivery();

  std::cout << "test_core: " << g_checks << " checks, " << g_failures
            << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
