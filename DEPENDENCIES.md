# Dependencies

There is no third-party code in this repository, and a Linux build by hand fetches
nothing. A Windows build fetches the four files below, and the container that the
Linux archive is built in fetches what is under it. The plugin may use only these, all provided by the OBS it runs in:

| Dependency | Used for | Where |
|---|---|---|
| OBS (`libobs`, `obs-frontend-api`), 31.1 or newer | Everything the plugin does in OBS | `plugin/` only |
| Qt 6 Widgets, as shipped with OBS | The plugin's window, and opening the link page | `plugin/` only |
| libcurl, as shipped with OBS | The connection to the server | `plugin/` only |

On Windows it also uses the system's own bcrypt, crypt32, and mincore.
`core/` and its tests use the C++ standard library and POSIX or Windows calls only.
`tests/wsserver` uses Go's standard library only, and is not part of the plugin. Building
needs CMake, the headers of those three (and SIMDe, which libobs's headers include), and a C++20 compiler whose library has floating-point
`std::from_chars` (libstdc++ 11 or newer; a libc++ from LLVM 20 or newer).

## Fetched for a Windows build

`tools/winsdk` (Go's standard library only) fetches these from the OBS project's
GitHub releases, and stops at a SHA-256 that is not the one in its code. None of
them is in the zip that is given out: the plugin runs on the copies in the
user's own OBS.

| File | SHA-256 | Used for |
|---|---|---|
| obs-studio 31.1.0, `OBS-Studio-31.1.0-Sources.tar.gz` | `b0161b0071667b1d37f045e215be853a87dd631ad490875af090de893dcf73a8` | libobs's and the frontend API's headers |
| obs-studio 31.1.0, `OBS-Studio-31.1.0-Windows-x64.zip` | `551cb5c48b3103a4fc5a691eaa1e315e4fb40ffa1bc4e06b8eb4a01850af7f65` | the DLLs that the import libraries are made from, and that the tests run on |
| obs-deps 2025-05-23, `windows-deps-2025-05-23-x64.zip` | `88dc7bab50542b4b58194cdd5d7e6f4b73cde7c0d1ee7a040a6d9c9df05187b1` | libcurl's and SIMDe's headers, libcurl's import library |
| obs-deps 2025-05-23, `windows-deps-qt6-2025-05-23-x64.zip` | `bd80383dc799c0bba2f7fae793613b3fbd2cc3a3712b3d3b63b490721d187d9e` | Qt 6's headers and import libraries. CMake's Qt package asks for its tools (`moc` and others), but the build runs none |

- Reviewed: 2026-12-24.
- What was checked: the first two hashes are the ones in OBS's release notes, the
  others the ones in that release's `buildspec.json`. They are OBS's own builds, the
  same ones every OBS 31.1.0 for Windows runs on. Their code was not read.
- Why: OBS has no SDK for Windows, and the plugin has to match the Qt and libobs of
  the OBS that loads it.
- Bump only to raise the oldest OBS the plugin supports.

## Fetched for the Linux archive

`packaging/linux/Containerfile` builds in a container. None of this is in the
archive that is given out: the plugin runs on the libraries of the user's own system.

| What | Pinned by | Used for |
|---|---|---|
| Container image `debian:13-slim` | digest `sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979` | the system it builds in |
| Debian 13's packages: the compiler, CMake, Go, and the headers of Qt 6, libcurl, and SIMDe | Debian's own signatures, not by version | the build and its tests |
| obs-studio 31.1.0, `OBS-Studio-31.1.0-Ubuntu-24.04-x86_64.deb` | SHA-256 `c95d76c492dc1f3527155c24fcc7ca9f14fd8a4c2770a355687f57493320a408` | the headers and libraries of libobs and the frontend API |

- Reviewed: 2026-12-31.
- What was checked: the image is Docker's official Debian one, and the package's hash is
  the one GitHub gives for OBS's own release. The package is unpacked, and none of
  its scripts run. Their code was not read.
- Why: a build on one's own system runs only on systems as new as that one.
