// SPDX-License-Identifier: GPL-2.0-or-later
#include "Playing.h"

#include <json.hpp>

#include <random>

namespace coax::core
{
namespace
{

using json = nlohmann::json;

constexpr std::int64_t kStartLimit = 120000; // a stream with no picture by then is given up
constexpr std::int64_t kSeekGrace = 5000;    // buffering this soon after a seek is the seek
constexpr int kGone = 5;                     // Kodi's stop went missing
// A channel changed while the one before was still starting shows that one's start and stop after the new tune.
constexpr std::int64_t kEarlyStop = 10000;
constexpr std::int64_t kNextStart = 2000;

// The object at key, or an empty one.
json object(const json& from, const char* key)
{
  const auto found = from.find(key);
  return found != from.end() && found->is_object() ? *found : json::object();
}

} // namespace

std::string new_play_id()
{
  std::random_device random;
  std::string id = "xxxxxxxx-xxxx-4xxx-8xxx-xxxxxxxxxxxx";
  for (char& c : id)
    if (c == 'x')
      c = "0123456789abcdef"[random() & 15];
  return id;
}

const std::vector<std::string>& playing_questions()
{
  static const std::vector<std::string> questions{
      R"({"jsonrpc":"2.0","id":"state","method":"XBMC.GetInfoBooleans","params":{"booleans":["Player.Caching","Player.HasMedia",)"
      R"("Player.HasVideo","Player.HasAudio","Player.Paused","PVR.IsPlayingTV","PVR.IsPlayingRadio"]}})",
      R"({"jsonrpc":"2.0","id":"video","method":"Player.GetProperties","params":{"playerid":1,"properties":["currentvideostream"]}})",
      R"x({"jsonrpc":"2.0","id":"fps","method":"XBMC.GetInfoLabels","params":{"labels":["Player.Process(videofps)"]}})x"};
  return questions;
}

void Playing::tune(std::uint32_t uid, const std::string& stream, const PlayingServer& server, std::int64_t tappedMs,
                   std::int64_t nowMs)
{
  const bool again = active() && m_held && uid == m_uid && !stream.empty();
  // Nothing to play: Kodi may stay on the channel before, whose own stop ends it.
  if (stream.empty())
  {
    if (m_held || !m_ending.empty())
      stop(nowMs);
    return;
  }
  if (!again)
  {
    stop(nowMs);
    Playing fresh;
    fresh.send = std::move(send);
    fresh.newId = std::move(newId);
    fresh.m_listening = m_listening;
    *this = std::move(fresh);
    m_play = newId();
    m_uid = uid;
    m_tapped = tappedMs;
  }
  m_server = server;
  m_stream = stream;
  m_waitingSince = nowMs;
  clearStream();
  m_held = false;
  m_unsure = !m_listening;
  if (!m_unsure)
    report("s", nowMs);
}

void Playing::listening(bool on, std::int64_t nowMs)
{
  m_listening = on;
  if (!active())
    return;
  if (!m_ending.empty())
    return stop(nowMs);
  m_waitingSince = nowMs;
  m_gone = 0;
  if (on)
    return;
  endStall(nowMs);
  m_state = "s";
  m_picture = false;
  m_unsure = true;
}

void Playing::clearStream()
{
  m_opened = m_picture = false;
  m_gone = m_width = m_height = 0;
  m_fps = 0;
  m_ending.clear();
}

void Playing::kodi(const std::string& message, bool reopening, std::int64_t nowMs)
{
  const json got = json::parse(message, nullptr, false);
  if (!active() || !got.is_object())
    return;
  const auto method = got.find("method");
  if (method == got.end())
  {
    const auto id = got.find("id");
    const json result = object(got, "result");
    if (id == got.end() || result.empty())
      return;
    if (*id == "video")
    {
      const json video = object(result, "currentvideostream");
      const auto size = [&video](const char* key) {
        const auto found = video.find(key);
        return found != video.end() && found->is_number_integer() ? found->get<int>() : 0;
      };
      m_width = size("width");
      m_height = size("height");
    }
    else if (*id == "fps")
    {
      const auto label = result.find("Player.Process(videofps)");
      const json fps = label != result.end() && label->is_string()
                           ? json::parse(label->get<std::string>(), nullptr, false)
                           : json();
      m_fps = fps.is_number() ? fps.get<double>() : 0;
    }
    else if (*id == "state" && (m_opened || m_unsure))
    {
      const auto is = [&result](const char* key) {
        const auto found = result.find(key);
        return found != result.end() && *found == true;
      };
      const bool live = is("PVR.IsPlayingTV") || is("PVR.IsPlayingRadio");
      const auto media = result.find("Player.HasMedia");
      const bool replaced = m_unsure && !live; // it was on, and something else is now
      // One Kodi has not opened yet has until kStartLimit.
      m_gone = m_opened && (replaced || (media != result.end() && *media == false)) ? m_gone + 1 : 0;
      if (m_gone >= kGone)
        return end("q", nowMs);
      if (m_unsure)
      {
        // shortcut: any live channel counts as ours; tell it from another PVR add-on's if that is ever seen.
        if (!live || (!is("Player.HasVideo") && !is("Player.HasAudio")))
          return;
        m_opened = m_picture = true;
        m_settled = false;
        return report(is("Player.Paused") ? "a" : "p", nowMs);
      }
      const auto caching = result.find("Player.Caching");
      if (!m_picture || caching == result.end() || !caching->is_boolean())
        return;
      if (m_stalls < 0)
        m_stalls = 0;
      if (*caching == false)
      {
        if (nowMs >= m_noStallBefore)
          m_settled = true;
      }
      if (*caching == true && m_state == "p" && m_settled)
      {
        ++m_stalls;
        m_stallStart = nowMs;
        report("r", nowMs);
      }
      else if (*caching == false && m_state == "r")
      {
        endStall(nowMs);
        report("p", nowMs);
      }
    }
    return;
  }

  const json data = object(object(got, "params"), "data");
  const json item = object(data, "item");
  const auto type = item.find("type");
  const bool channel = type != item.end() && *type == "channel";
  if (*method == "Player.OnPlay")
  {
    if (!m_ending.empty() && channel)
    {
      // The start and stop just seen were the channel before: this is ours.
      clearStream();
      m_opened = true;
      m_msd = -1;
      m_stalls = -1;
      m_stalled = 0;
      if (m_state != "s")
        report("s", nowMs);
    }
    else if (!m_ending.empty())
      end(m_ending, nowMs);
    // A second one, or one for something else, is not ours: the play before it is over.
    else if (m_opened || !channel)
      end("q", nowMs);
    else
    {
      m_opened = true;
      if (m_unsure)
        report("s", nowMs);
    }
  }
  else if (!m_opened || !m_ending.empty())
    return; // the stop of what played before comes ahead of our OnPlay
  else if (*method == "Player.OnStop")
  {
    const auto ended = data.find("end");
    if (reopening)
    {
      endStall(nowMs);
      m_opened = m_picture = false;
      m_held = true;
      m_waitingSince = nowMs;
      m_state = "s";
    }
    else
    {
      const char* const state = ended != data.end() && *ended == true ? "e" : "q";
      if (nowMs - m_waitingSince >= kEarlyStop)
        return end(state, nowMs);
      m_ending = state;
      m_endAt = nowMs + kNextStart;
    }
  }
  else if (*method == "Player.OnAVStart" && !m_picture)
  {
    if (m_unsure && !channel)
      return end("q", nowMs); // it was replaced while Kodi was not heard
    m_picture = true;
    m_settled = false;
    if (m_msd < 0)
      m_msd = nowMs - m_tapped;
    report("p", nowMs);
  }
  else if (*method == "Player.OnPause" && m_picture && m_state != "a")
  {
    endStall(nowMs);
    report("a", nowMs);
  }
  else if (*method == "Player.OnResume" && m_state == "a")
    report("p", nowMs);
  else if (*method == "Player.OnSeek")
  {
    m_noStallBefore = nowMs + kSeekGrace;
    m_settled = false;
  }
}

void Playing::tick(std::int64_t nowMs)
{
  if (!active())
    return;
  if (!m_ending.empty())
  {
    if (nowMs >= m_endAt)
      end(m_ending, nowMs);
  }
  else if (!m_picture && nowMs - m_waitingSince >= kStartLimit)
    end("q", nowMs);
  else if (m_every > 0 && !m_held && !m_unsure && nowMs - m_sent >= m_every * 1000LL)
    report(m_state, nowMs);
}

void Playing::stop(std::int64_t nowMs)
{
  if (active())
    end(m_ending.empty() ? "q" : m_ending, nowMs);
}

void Playing::interval(const std::string& play, int seconds)
{
  if (play == m_play && seconds >= 0)
    m_every = seconds;
}

void Playing::endStall(std::int64_t nowMs)
{
  if (m_state == "r")
    m_stalled += nowMs - m_stallStart;
}

void Playing::end(const std::string& state, std::int64_t nowMs)
{
  endStall(nowMs);
  const std::string last = state; // may be m_ending itself
  if (m_reported)
    report(last, nowMs);
  m_ending.clear();
  m_play.clear();
}

void Playing::report(const std::string& state, std::int64_t nowMs)
{
  // The stall is over once another state is reported; endStall() has counted it.
  const std::int64_t stalled = m_stalled + (state == "r" ? nowMs - m_stallStart : 0);
  m_state = state;
  m_sent = nowMs;
  m_reported = true;
  m_unsure = false;
  json cmcd{{"sta", state}};
  if (m_msd >= 0)
    cmcd["msd"] = m_msd;
  if (m_stalls >= 0)
  {
    cmcd["bsa"] = m_stalls;
    cmcd["bsda"] = stalled;
  }
  json body{{"play", m_play},
            {"kind", "channel"},
            {"id", std::to_string(m_uid)},
            {"stream", m_stream},
            {"cmcd", cmcd}};
  if (m_width > 0 && m_height > 0)
  {
    body["width"] = m_width;
    body["height"] = m_height;
  }
  if (m_fps > 0)
    body["fps"] = m_fps;
  send({m_server, m_play, m_tapped, body.dump()});
}

int PlayingDelivery::deliver(const PlayingReport& report)
{
  Headers headers;
  if (!report.server.authorization.empty())
    headers["Authorization"] = report.server.authorization;
  if (report.play != m_play) // asked once a play
  {
    const HttpResponse answer = m_transport.get(report.server.base + "/client/v1/capabilities", headers);
    const json body = json::parse(answer.body, nullptr, false);
    if (answer.status != 200 || !body.is_object())
      return -1;
    const auto playing = body.find("playing");
    m_every = playing != body.end() && playing->is_number() && *playing >= 1 && *playing <= 3600 ? playing->get<int>() : 0;
    m_play = report.play;
  }
  if (m_every > 0)
  {
    headers["Content-Type"] = "application/json";
    // Now, not when it was queued: coax takes the play's start from it.
    json body = json::parse(report.body);
    body["elapsed"] = (m_now() - report.tapped) / 1000.0;
    m_transport.post(report.server.base + "/client/v1/playing", body.dump(), headers);
  }
  return m_every;
}

} // namespace coax::core
