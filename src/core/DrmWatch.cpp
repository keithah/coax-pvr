// SPDX-License-Identifier: GPL-2.0-or-later
#include "DrmWatch.h"

#include <cstdlib>

namespace coax::core
{

std::vector<std::string> split_json(std::string& buffer)
{
  std::vector<std::string> out;
  std::size_t start = 0, taken = 0;
  int depth = 0;
  bool quoted = false;
  for (std::size_t i = 0; i < buffer.size(); ++i)
  {
    const char c = buffer[i];
    if (quoted)
    {
      if (c == '\\')
        ++i;
      else if (c == '"')
        quoted = false;
    }
    else if (c == '"')
      quoted = true;
    else if (c == '{')
    {
      if (depth++ == 0)
        start = i;
    }
    else if (c == '}' && depth > 0 && --depth == 0)
    {
      out.push_back(buffer.substr(start, i + 1 - start));
      taken = i + 1;
    }
  }
  buffer.erase(0, taken);
  return out;
}

void DrmWatch::handed(std::uint32_t uid, const std::string& entry)
{
  ++m_handovers;
  m_pending = uid;
  m_entry = entry;
  m_started = false;
}

int DrmWatch::notification(const std::string& json)
{
  // Kodi writes its JSON without spaces unless advancedsettings.xml turns compactoutput off.
  const auto has = [&json](const char* text) { return json.find(text) != std::string::npos; };
  // Channels only: a film that ends is not our stream failing.
  if (!m_pending || !has("\"type\":\"channel\""))
    return 0;
  if (has("\"method\":\"Player.OnPlay\""))
    m_started = true;
  if (!m_started || !has("\"method\":\"Player.OnStop\""))
    return 0;
  const std::uint32_t uid = m_pending;
  m_pending = 0;
  m_started = false;
  const std::size_t item = json.find("\"item\":{");
  const std::size_t id = item == std::string::npos ? item : json.find("\"id\":", item);
  if (!has("\"end\":true") || id == std::string::npos)
    return 0;
  failed[uid].insert(m_entry);
  return std::atoi(json.c_str() + id + 5);
}

} // namespace coax::core
