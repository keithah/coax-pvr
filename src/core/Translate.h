// SPDX-License-Identifier: GPL-2.0-or-later
// Pure per-Kodi-major property translator (Plan B, Task B2).
//
// The adapter passes Target as a compile-time constant for the Kodi
// major it was built against; the core function itself is pure and
// both branches are unit-testable on one machine (tests/ table).
//
// REAL PVR/IA PROPERTY NAMES (corrected Dec 14 review; core emits
// FINAL names, never wire/short spellings):
//  * PVR: `streamurl` (PVR_STREAM_PROPERTY_STREAMURL), mimetype,
//    `isrealtimestream` (PVR_STREAM_PROPERTY_ISREALTIMESTREAM).
//  * IA: `inputstream.adaptive.manifest_headers`,
//    `inputstream.adaptive.stream_headers`,
//    `inputstream.adaptive.license_type`,
//    `inputstream.adaptive.license_key`,
//    `inputstream.adaptive.license_url`,
//    `inputstream.adaptive.license_url_append`,
//    `inputstream.adaptive.drm_legacy`,
//    `inputstream.adaptive.common_headers`,
//    `inputstream.adaptive.drm`. (Local evidence: IA checkout
//    src/CompKodiProps.cpp PROP_* constants; PVR constants as cited
//    in tests/translator-cases.md errata.)
//  * Header encoding: Name=UrlEncode(value), &-joined, sorted keys.
//  * There is NO license-headers property on either branch. Omega
//    widevine/playready: headers in the license_key pipe string
//    "<license_url>|<urlenc-headers>|R{SSM}|R". Omega clearkey:
//    IA rejects license_key for org.w3.clearkey, so emit ONLY
//    `inputstream.adaptive.drm_legacy` = "<ks>|<url>|<headers>".
//    Never mix pipe and drm_legacy forms (IA errors on the mix).
//    Piers: single `inputstream.adaptive.drm` JSON property (schema
//    in tests/translator-cases.md; unwrapper_params/keyids are {}).
//  * license_type must be the FULL-FORM keysystem
//    (com.widevine.alpha); raw "widevine" is rejected by IA. Map:
//    widevine -> com.widevine.alpha, playready ->
//    com.microsoft.playready, clearkey -> org.w3.clearkey.
//    A wire key_system that is already full-form is preferred; an
//    empty drm.type with a valid full-form key_system uses
//    key_system as the type signal.
//  * TS: always mimetype video/mp2t (plain and headers pipe forms).
//  * HLS clear: NEVER emit `manifest_type`. Piers headers ->
//    inputstream.adaptive.common_headers; Omega headers duplicated
//    to the prefixed manifest_headers + stream_headers above.
//  * 1024-char truncation is Omega-only (char[1024]). IA-style:
//    on Omega split the LICENSE URL ONLY into license_url (first
//    1023 chars — safe limit, off-by-one unverified) +
//    license_url_append (remainder), with license_key's first
//    field empty; diagnostic `license_url_long`. Append >1023 ->
//    `license_url_too_long` + plain fallback, never overflow.
//    Piers uses const char* (fixed): emit in full. Negative Piers
//    priority -> 0 + diagnostic `negative_priority_defaulted`.
//  * Unknown drm.type / unknown kind: log-diagnostic + plain fallback
//    {streamurl=url, isrealtimestream}, never adaptive-w/o-license.
//  * extra_properties applied LAST, verbatim, overriding collisions.
//  * Empty url -> empty property set + diagnostic; empty-url wins
//    over extra_properties (dropped, `extra_properties_dropped_empty_url`
//    naming the dropped keys).

#pragma once

#include "Types.h"

#include <map>
#include <string>
#include <vector>

namespace coax::core
{

enum class Target
{
  Omega, // PVR API 8.2.0
  Piers, // PVR API 9.2.0
};

struct TranslatedStream
{
  std::map<std::string, std::string> properties;
  std::vector<std::string> diagnostics;
};

// Pure function (B2 core API). On Omega a property value over 1023 chars
// adds the diagnostic `value_too_long:<property>` (Kodi would cut it).
TranslatedStream translate(const StreamDesc& stream, Target target);

} // namespace coax::core
