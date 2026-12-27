// SPDX-License-Identifier: GPL-2.0-or-later

#include "Report.h"

#include <json.hpp>

#include <deque>
#include <regex>
#include <sstream>

namespace coax::core
{
namespace
{

using json = nlohmann::json;

// Components whose lines say something about a stream that stopped, froze or lost its sound.
const char* const kWanted[] = {"pvr.coax", "inputstream", "ActiveAE", "AESink", "CAEStream", "CoreAudio", "AudioTrack",
                               "CDVDAudio", "AudioPlayer", "VideoPlayer", "CDVDDemux", "ffmpeg", "CApplication::"};

bool wanted(const std::string& line)
{
  // A line of an entry starts with its date; the lines that continue one can hold anything.
  // The list of installed add-ons says nothing about a stream.
  if (line.size() < 20 || line[4] != '-' || line[7] != '-' || line.find("Addon Manager:") != std::string::npos)
    return false;
  for (const char* part : kWanted)
    if (line.find(part) != std::string::npos)
      return true;
  return false;
}

std::string cleaned(std::string line)
{
  static const std::regex address(R"([A-Za-z][A-Za-z0-9+.\-]*://[^\s'"]+)");
  static const std::regex host(R"(\b(host|address)=[^\s,]+)");
  static const std::regex home(R"((/Users/|/home/|\\Users\\)[^/\\'"]+)");
  // A sound device often has its owner's name ("Sam's AirPods").
  static const std::regex device(R"(((default|output) device|trying to open device|m_device\w*\s*:|m_displayName\w*\s*:) .*)");
  // A header, cookie or key and whatever follows it: coax's cleaner does not know these.
  static const std::regex secret(R"((authorization|bearer|cookie|api[-_]?key|license_key|token|passw(or)?d|session(id)?=).*)",
                                 std::regex::icase);
  // coax's cleaner takes a dotted name for a host's.
  static const std::regex dotted(R"(\b(pvr|inputstream)\.(coax|adaptive|ffmpegdirect)\b)");
  if (line.size() > 500)
    line.resize(500);
  line = std::regex_replace(line, address, "<address>");
  line = std::regex_replace(line, dotted, "$1 $2");
  line = std::regex_replace(line, host, "$1=<address>");
  line = std::regex_replace(line, home, "$1<user>");
  line = std::regex_replace(line, secret, "$1 <removed>");
  return std::regex_replace(line, device, "$1 <device>");
}

std::string body_of(const json& fields)
{
  // A log can hold bytes that are no UTF-8.
  return fields.dump(-1, ' ', false, json::error_handler_t::replace);
}

ReportAnswer answer_of(const HttpResponse& response, const char* key)
{
  const json body = json::parse(response.body, nullptr, false);
  // A 200 without the field asked for is no answer: an empty log must not go out as the log.
  const bool ok = response.status == 200 && body.is_object() && body.contains(key) && body[key].is_string();
  const char* const wantedKey = ok ? key : "error";
  std::string text;
  if (body.is_object() && body.contains(wantedKey) && body[wantedKey].is_string())
    text = body[wantedKey].get<std::string>();
  if (!ok && text.empty() && response.status != 0)
    text = (response.status == 200 ? "coax gave an unreadable answer, HTTP " : "HTTP ") + std::to_string(response.status);
  return {ok, text};
}

} // namespace

std::string report_log(const std::string& kodiLog, std::size_t maxLines)
{
  constexpr std::size_t kMostBytes = 1000000; // coax refuses a longer log
  std::deque<std::string> kept;
  std::size_t bytes = 0;
  std::istringstream in(kodiLog);
  for (std::string line; std::getline(in, line);)
  {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (!wanted(line))
      continue;
    kept.push_back(cleaned(std::move(line)));
    bytes += kept.back().size() + 1;
    while (kept.size() > maxLines || bytes > kMostBytes)
    {
      bytes -= kept.front().size() + 1;
      kept.pop_front();
    }
  }
  std::string out;
  for (const std::string& line : kept)
    out += line + '\n';
  return out;
}

ReportAnswer takes_reports(Session& session, const std::string& base)
{
  const HttpResponse response = session.get(base + "/client/v1/capabilities", {});
  const json body = json::parse(response.body, nullptr, false);
  if (response.status != 200 || !body.is_object())
    return answer_of(response, "report");
  const auto report = body.find("report");
  if (report == body.end() || *report != true)
    return {false, "", true};
  return {true, ""};
}

ReportAnswer report_preview(Session& session, const std::string& base, const std::string& log)
{
  return answer_of(session.post_api(base + "/client/v1/report/preview", body_of({{"log", log}})), "log");
}

ReportAnswer send_report(Session& session, const std::string& base, const std::string& what, const std::string& log,
                         const std::string& appVersion, const std::string& device)
{
  const json fields{{"what", what}, {"log", log},       {"app", "Kodi"}, {"app_version", appVersion},
                    {"device", device}, {"screenshot", ""}};
  return answer_of(session.post_api(base + "/client/v1/report", body_of(fields)), "id");
}

} // namespace coax::core
