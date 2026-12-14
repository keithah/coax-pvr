# third_party — nlohmann/json (pinned v3.11.3, vendored)

Fetched 2026-12-14 (B1 implementation) per the pin below:
`third_party/json.hpp`, 919975 bytes,
SHA-256 `9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6`.
Version macros in the header verified: `NLOHMANN_JSON_VERSION_MAJOR` 3,
`MINOR` 11, `PATCH` 3. The header's own license/per-version comment
stays intact.

Decision recorded 2026-12-14 (scaffold prep): the single header was
**not** downloaded into the scaffold at prep time (fetched at B1,
above).

- Pinned version: **nlohmann/json v3.11.3**, single-include header
  `single_include/nlohmann/json.hpp`
  (https://github.com/nlohmann/json/releases/tag/v3.11.3).
- Fetch instruction (run at B1, from repo root):

  ```sh
  curl -fL https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp \
    -o third_party/json.hpp
  ```

- After fetching: record the SHA-256 of the downloaded file in this
  README and confirm the version macros in its header
  (`NLOHMANN_JSON_VERSION_MAJOR/MINOR/PATCH` = 3/11/3). The header's
  own license/per-version header comment stays intact — do not strip
  it (Plan B B0: "pinned version file header noted").
- Only `src/core/` includes it, via `#include <json.hpp>` with
  `third_party/` on the include path (see CMakeLists.txt). Core tests
  link it the same way; no Kodi SDK, no curl.
- If the pin is bumped later, bump it here, in the file header note,
  and in the commit message together.
