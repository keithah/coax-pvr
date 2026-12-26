# CI: one add-on zip per Kodi version and platform

`.github/workflows/build.yml` builds the add-on on every pull request and every push to `main`, for Kodi Omega and
Piers, and uploads one zip per combination (`pvr.coax-<Kodi>-<platform>`, on the run's page under *Artifacts*).

| Platform | Runner | libcurl | Oldest system |
| --- | --- | --- | --- |
| linux-x86_64 | Lizard, in an Ubuntu 22.04 container | the system's | glibc 2.35 |
| linux-aarch64 | GitHub's Ubuntu 22.04 ARM64 | the system's | glibc 2.35 |
| osx-arm64 | GitHub's macOS 15 | the system's | macOS 11.0 |
| osx-x86_64 | GitHub's macOS 15 (Intel) | the system's | macOS 10.15 |
| windows-x86_64 | Avrea Windows Server 2025, its newest Visual Studio | static, Windows' own TLS | |
| android-aarch64, android-armv7 | Lizard Ubuntu 24.04, NDK r28c | static, OpenSSL | API 21 (Omega), 24 (Piers) |

The Lizard and Avrea runners are the ones coax clients uses.

Not built: 32-bit Windows, 32-bit ARM Linux, iOS and tvOS.

## How it works

- Kodi's own add-on build (`xbmc/cmake/addons`, from the `Omega` or `Piers` branch) configures the add-on as an
  external project and packages the zip. It passes on a fixed list of options, so ours reach the add-on another way:
  - `COAX_KODI_TARGET` and `MACOSX_DEPLOYMENT_TARGET` as environment, on every step;
  - the Android and vcpkg options in `BUILD_ARGS_ext`, a list the outer build appends to its own.
- `CPU` is given to the outer build for Android: it makes the platform tag in `addon.xml` from it.
- **libcurl on Windows and Android** comes from vcpkg and is linked into the add-on. `ci/triplets/` holds Android
  triplets for API 21, since vcpkg's own are for API 28. On Android the add-on uses Kodi's certificate file
  (`special://xbmc/system/certs/cacert.pem`), and hides the static libraries' symbols from Kodi's own copies.
- **Why not Kodi's HTTP client** (`kodi::vfs::CFile`), which would need no libcurl: it repeats a failed request, the
  sign-in included, and gives up after 20 s of silence, which is as long as coax may take for a DRM manifest.
- The core tests run on every runner first; `tests/test_repository.py` once, on Piers linux-x86_64.
- The Linux container and the Lizard runners start bare: apt installs the tools, `setup-android` the SDK, and vcpkg is
  cloned at a fixed tag where the runner has none.

## The zip check

`ci/check-zip.py` runs on every zip: the platform tag, the library `addon.xml` names, the CPU and the minimum macOS.
On Linux, macOS and Windows it loads the library, which fails when anything it needs is missing. For Android it reads
the libraries it needs and the symbols it exports.

It does not start Kodi. A green run says the add-on builds and loads, not that it works.
