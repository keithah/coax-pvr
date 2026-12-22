// SPDX-License-Identifier: GPL-2.0-or-later
// Pure helpers + tolerant parsing declarations (Plan B, Task B1).
// Never throw across the Kodi ABI boundary: missing optional
// keys, unknown kind/drm.type and wrong-typed fields resolve to the
// defaults in Types.h, with unknown values retained where pinned.

#pragma once

#include "Types.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace coax::core
{

// --- parse_number (Plan B B1(c), B0-verified setters exist) -------------
// "2.1" -> (2,1) via PVRChannel::SetChannelNumber + SetSubChannelNumber
// (both verified present on Omega+Piers).
//
// Pinned table:
//   "6001" -> (6001, 0)
//   ""     -> (0, 0)
//   "2.10" -> (2, 10)
//   "abc" / ".1" / "2." / "2.1.3" -> (0, 0) + diagnostics flag
struct NumberParts
{
  unsigned major = 0;
  unsigned minor = 0;
  bool diagnostic = false; // true when the input did not match the table
};

NumberParts parse_number(const std::string& wire);

// --- header-block encoder ------------------------------------------------
// "Name=UrlEncode(value)" pairs joined with "&" (names raw, sorted keys).
// Used for the headers of a license request on both Kodi versions.
std::string encode_header_block(const std::map<std::string, std::string>& headers);

// Percent-encode one value (UrlEncode).
std::string url_encode_value(const std::string& value);

// A JSON string literal, quotes included (bytes >= 0x20 pass through).
std::string json_escape(const std::string& s);

// --- tolerant wire parsing -----------------------------------------------
// An absent field is false, 0 or ""; an unknown key is ignored. An unknown
// "kind" is StreamKind::Unknown. Malformed JSON gives an empty result and a
// note, never an exception.
struct ParseDiagnostics
{
  std::vector<std::string> notes;
  // The whole answer is unusable (HTTP error, no answer, malformed or
  // wrong-shaped body). A note about one field leaves this false.
  bool failed = false;
};

ParseDiagnostics parse_stream_kind(const std::string& s, StreamKind& out);

// Full tolerant payload parsers (B1). Each takes a raw response body,
// appends human-readable notes to `diag` (never cleared here), and
// never throws out: malformed JSON or a wrong top-level shape yields
// an empty/default result plus a diagnostic note. Wrong-typed fields
// fall back to the Types.h defaults and add a note naming the field.
std::vector<LineupDesc> parse_lineups_json(const std::string& body, ParseDiagnostics& diag);
std::vector<ChannelDesc> parse_channels_json(const std::string& body, ParseDiagnostics& diag);
std::vector<EpgDesc> parse_epg_json(const std::string& body, ParseDiagnostics& diag);

// One text field of a JSON object, or "" when it is absent, not text, or the
// body is not a JSON object. For the answers of which one field is used.
std::string parse_string_field(const std::string& body, const char* key);

} // namespace coax::core
