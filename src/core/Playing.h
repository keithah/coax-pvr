// SPDX-License-Identifier: GPL-2.0-or-later
// What this Kodi plays, as POST /client/v1/playing takes it. Kodi's player events and its answers about the player
// go in, the reports to send come out, in order. Time is given in ms from a clock that never goes back.

#pragma once

#include "CoaxClient.h"

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace coax::core
{

// Where a play's reports go: the server the stream came from, with its sign-in at the tune.
struct PlayingServer
{
  std::string base;
  std::string authorization;
};

struct PlayingReport
{
  PlayingServer server;
  std::string play;
  std::int64_t tapped = 0; // when Kodi asked for the channel; PlayingDelivery makes "elapsed" of it as it sends
  std::string body;
};

std::string new_play_id(); // a random UUID

// The questions to ask Kodi about its player while a play is on; Playing::kodi takes the answers.
const std::vector<std::string>& playing_questions();

class Playing
{
public:
  std::function<void(const PlayingReport&)> send = [](const PlayingReport&) {};
  std::function<std::string()> newId = new_play_id;

  // A channel was handed to Kodi. stream is "" when none could be.
  void tune(std::uint32_t uid, const std::string& stream, const PlayingServer& server, std::int64_t tappedMs,
            std::int64_t nowMs);
  // One JSON-RPC message from Kodi. reopening: the add-on is about to open this channel again on another stream.
  void kodi(const std::string& message, bool reopening, std::int64_t nowMs);
  // Kodi's events can be heard, or no longer. What it did meanwhile is asked, and
  // until it is known only the end of a play coax knows of is reported.
  void listening(bool on, std::int64_t nowMs);
  void tick(std::int64_t nowMs);
  void stop(std::int64_t nowMs); // the play is over, if there is one
  // The server's capabilities.playing: 0 it takes no reports, below 0 it could not be read.
  void interval(const std::string& play, int seconds);
  bool active() const { return !m_play.empty(); }

private:
  void report(const std::string& state, std::int64_t nowMs);
  void end(const std::string& state, std::int64_t nowMs);
  void endStall(std::int64_t nowMs);
  void clearStream(); // what was learned about the stream that plays

  std::string m_play; // "": nothing plays
  PlayingServer m_server;
  std::uint32_t m_uid = 0;
  std::string m_stream;
  std::string m_state;
  std::int64_t m_tapped = 0;
  std::int64_t m_waitingSince = 0;
  std::int64_t m_sent = 0;
  std::int64_t m_stallStart = 0;
  std::int64_t m_stalled = 0; // ms
  std::int64_t m_noStallBefore = 0;
  std::int64_t m_endAt = 0;
  std::string m_ending; // a stop right after the tune, held: it may be the channel before
  bool m_settled = false; // Kodi was seen not buffering since the start or the last seek
  std::int64_t m_msd = -1;
  int m_stalls = -1; // -1: Kodi has not said yet whether it is buffering
  int m_every = 30;
  int m_gone = 0; // answers in a row with no player
  bool m_listening = false;
  bool m_unsure = false;   // events were missed: not known yet whether this play is on
  bool m_reported = false; // coax knows of this play
  bool m_opened = false;  // Kodi's OnPlay for this stream came
  bool m_picture = false; // its OnAVStart too
  bool m_held = false;    // waiting for the add-on to open the channel again
  int m_width = 0;
  int m_height = 0;
  double m_fps = 0;
};

// Sends the reports, when the server takes them. One report at a time.
class PlayingDelivery
{
public:
  PlayingDelivery(ITransport& transport, std::function<std::int64_t()> now)
    : m_transport(transport), m_now(std::move(now)) {}
  // The server's interval in seconds, 0 when it takes none, -1 when it could not be asked.
  int deliver(const PlayingReport& report);

private:
  ITransport& m_transport;
  std::function<std::int64_t()> m_now;
  std::string m_play;
  int m_every = 0;
};

} // namespace coax::core
