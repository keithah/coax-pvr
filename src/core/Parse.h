// SPDX-License-Identifier: GPL-2.0-or-later
// Pure helpers + tolerant parsing declarations (Plan B, Task B1).
// Declarations only in this scaffold; implementations land in Parse.cpp
// at B1/B4. Never throw across the Kodi ABI boundary: missing optional
// keys, unknown kind/drm.type and wrong-typed fields resolve to the
// defaults in Types.h, with unknown values retained where pinned.

#pragma once

#include "Types.h"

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

// --- header-block encoder (Plan B B2, B0-verified) -----------------------
// Encoder pinned: "Name=UrlEncode(value)" pairs joined with "&"
// (names raw, values percent-encoded; sorted keys for deterministic
// tests). Used for: TS streamurl pipe suffix, Omega
// inputstream.adaptive.manifest_headers/stream_headers, Piers
// inputstream.adaptive.common_headers, and license header strings.
std::string encode_header_block(const std::map<std::string, std::string>& headers);

// Percent-encode one header value (UrlEncode). Declared here so the
// translator and the TS pipe-string path share exactly one encoder.
std::string url_encode_value(const std::string& value);

// --- tolerant wire parsing (Plan B B1(c)) --------------------------------
// Defaults: is_realtime=false if absent, priority=0, bools false,
// strings "". Unknown kind string -> StreamKind::Unknown (url retained).
// Unknown drm.type retained verbatim (translator decides fallback).
// Malformed JSON -> empty result + diagnostic, never an exception out.
struct ParseDiagnostics
{
  std::vector<std::string> notes;
};

ParseDiagnostics parse_stream_kind(const std::string& s, StreamKind& out);

// Full tolerant payload parsers (B1). Each takes a raw response body,
// appends human-readable notes to `diag` (never cleared here), and
// never throws out: malformed JSON or a wrong top-level shape yields
// an empty/default result plus a diagnostic note. Wrong-typed fields
// fall back to the Types.h defaults and add a note naming the field.
std::vector<LineupDesc> parse_lineups_json(const std::string& body, ParseDiagnostics& diag);
std::vector<ChannelDesc> parse_channels_json(const std::string& body, ParseDiagnostics& diag);
// One stream object, the body of .../channels/{uid}/stream. False (plus a
// note) when the body is not a stream object with a url.
bool parse_stream_json(const std::string& body, StreamDesc& out, ParseDiagnostics& diag);
std::vector<EpgDesc> parse_epg_json(const std::string& body, ParseDiagnostics& diag);
Capabilities parse_capabilities_json(const std::string& body, ParseDiagnostics& diag);

} // namespace coax::core
