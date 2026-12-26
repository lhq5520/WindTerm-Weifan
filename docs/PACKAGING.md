# Packaging and release

The scripts in `tools/package/` build a release, run the tests and produce distributable
packages in `dist/`. CI (`.github/workflows/ci.yml`) runs them on every push and attaches the
results to a draft GitHub release for `v*` tags.

## Linux

```sh
tools/package/package-linux.sh             # dist/*.tar.gz and *.deb (CPack)
tools/package/package-linux.sh --appimage  # additionally an AppImage via linuxdeploy + Qt plugin
```

* The tarball and the .deb install `bin/WindTerm-Weifan`, a desktop entry and hicolor icons. The
  .deb depends on the distribution's Qt 6 (≥ 6.5), libssh2 and libsodium/libssl; adjust
  `CPACK_DEBIAN_PACKAGE_DEPENDS` in `cmake/WtPackaging.cmake` for other targets.
* The AppImage bundles Qt, libssh2 and the crypto library. Like every AppImage it relies on the
  host for the graphics stack (`libEGL`, `libGL`, X11/Wayland client libraries), which desktop
  systems provide. It runs without FUSE when `APPIMAGE_EXTRACT_AND_RUN=1` is set.
* Verified on Ubuntu 24.04 x86_64: tarball, .deb and AppImage were produced; the AppImage starts,
  runs a shell and exits cleanly (headless, with the host's EGL library available).
* The install also contains AppStream metadata (`share/metainfo/dev.weifan.windterm.metainfo.xml`,
  validated with `appstreamcli validate`) for software centres.

### Fedora, Arch and Flatpak

Recipes for distribution packages live in `packaging/`:

| File | Build with |
|---|---|
| `packaging/rpm/windterm-weifan.spec` | `spectool -g -R windterm-weifan.spec && rpmbuild -ba windterm-weifan.spec` (Fedora 40+: Qt 6, OpenSSL 3.2) |
| `packaging/arch/PKGBUILD` | `makepkg -si` in that directory (`updpkgsums` after a version bump) |
| `packaging/flatpak/dev.weifan.windterm.yml` | `flatpak-builder --user --install --force-clean build-flatpak packaging/flatpak/dev.weifan.windterm.yml` |

The RPM and Arch recipes build a release tag (`v<version>`), run the test suite (GUI tests
offscreen; the SSH tests start a private `sshd`) and install the same files as `cmake --install`.
The Flatpak uses the KDE 6.8 runtime, builds libssh2 1.11.1 as a module and grants network, home
directory, SSH agent, serial devices, the Secret Service and `org.freedesktop.Flatpak` (local
shells run on the host through `flatpak-spawn --host`; `WT_FLATPAK_SANDBOX_SHELL=1` keeps them in
the sandbox). The application id `dev.weifan.windterm` matches the macOS bundle identifier; a
Flathub submission needs an id under a domain or code-hosting account you control.

**Not yet verified:** none of the three has been built yet — `rpmbuild`, `makepkg` and
`flatpak-builder` are not available on the build machine. The file lists match what
`cmake --install` produces (checked with a staged install).

## macOS (Apple Silicon)

```sh
brew install cmake ninja qt libssh2 openssl@3
tools/package/package-macos.sh              # arm64
tools/package/package-macos.sh --universal  # universal2 (needs universal dependencies)
```

Steps performed: build + tests (`macos-arm64` preset), `macdeployqt` (bundles Qt frameworks and
plugins, plus libssh2/libcrypto), architecture check with `lipo`, signing of every nested dylib,
plugin and framework and then the bundle (`app/resources/macos/entitlements.plist`; the hardened
runtime is on only with a real identity, because its library validation rejects ad-hoc signed
libraries), `codesign --verify --deep --strict`, a start of the bundled app, a compressed DMG
with an `/Applications` link, and — when configured — notarization and stapling.

Signing and notarization are controlled by environment variables:

| Variable | Meaning |
|---|---|
| `WT_CODESIGN_IDENTITY` | e.g. `Developer ID Application: Jane Doe (TEAMID)`. Unset: ad-hoc signature (works on the build machine only). |
| `WT_NOTARY_PROFILE` | keychain profile for `xcrun notarytool`, created once with `xcrun notarytool store-credentials <name> --apple-id ... --team-id ... --password <app-specific password>`. Unset: no notarization. |
| `QT_DIR`, `CMAKE_PREFIX_PATH` | Qt (and other dependencies) location; defaults to Homebrew. |

After notarization the script runs `stapler validate` and `spctl --assess`. In CI, provide the
certificate through the runner keychain and set the `MACOS_CODESIGN_IDENTITY` /
`MACOS_NOTARY_PROFILE` secrets.

The script has been run on Apple Silicon with an ad-hoc signature (2026-12-26) and the bundled app
starts. **Not yet verified:** Developer ID signing, notarization, and the DMG on a second Mac.

**Minimum macOS version:** Homebrew's libraries are built for the macOS version of the build machine,
so a DMG made with them only runs on that version or later, although the app itself targets macOS
12. For releases, use Qt, OpenSSL and libssh2 built for the older target.

## Windows

From a "x64 Native Tools Command Prompt for VS 2022" (or after `ilammy/msvc-dev-cmd` in CI):

```powershell
$env:VCPKG_ROOT = 'C:\vcpkg'
$env:CMAKE_PREFIX_PATH = 'C:\Qt\6.8.2\msvc2022_64'
pwsh tools/package/package-windows.ps1
```

The script configures the `windows-msvc` preset (vcpkg installs libssh2 and OpenSSL), builds,
runs the tests (including ConPTY), installs to `dist/WindTerm-Weifan`, runs `windeployqt`, copies
the vcpkg DLLs, optionally signs every `.exe`/`.dll` with `signtool`
(`WT_SIGN_CERT_THUMBPRINT`, `WT_SIGN_TIMESTAMP_URL`) and creates a ZIP (plus an NSIS installer if
`makensis` is installed).

**Not yet verified:** no Windows machine was available while writing it; the Windows sources are
compile-checked with mingw-w64 (`windows-mingw-cross` preset) and the full build/test/package path
runs in the `windows` CI job.

## Version numbers

The version comes from `project(... VERSION x.y.z)` in the top-level `CMakeLists.txt`; it is
used for the bundle/executable metadata, CPack file names and `--version`.
