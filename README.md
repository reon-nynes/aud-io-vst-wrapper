# AudIO Wrapper

A Windows x64 and macOS arm64 VST3 effect that shares a DAW track with [AudIO](https://github.com/audcore/aud-io) receivers on the same computer. It sends the audio arriving at the insert, including any effects earlier in the chain. It supports matching mono or stereo input and output at the host's sample rate.

[Download the Windows x64 ZIP from the latest release](https://github.com/reon-nynes/aud-io-vst-wrapper/releases/latest).

## Install and use

1. Copy the **entire `AudIO Wrapper.vst3` folder** into `C:\Program Files\Common Files\VST3\` or a VST3 directory scanned by your host. The bundle includes the AudIO sender. No separate AudIO DLL is needed.
   On macOS, install the bundle under `/Library/Audio/Plug-Ins/VST3/` or `~/Library/Audio/Plug-Ins/VST3/`. The signed `.pkg` produced by the macOS packaging workflow uses the system-wide location.
2. Rescan plug-ins, insert **AudIO Wrapper** on a track, and run audio through it.
3. Enter a source name and click **Apply**. Use the exact name shown after applying in the receiving app. The initial name is `AudIO`. A busy name gets a suffix, for example `AudIO_1`.
4. Leave **Pass audio through to DAW** checked to keep hearing the track downstream. Uncheck it to send only to AudIO. This silences the DAW output even if sending fails. Host bypass passes audio through and stops sending.

Only **Apply** commits a rename. Press Escape or close the editor to discard a draft. A rename changes the connection name, so choose the new source again in the receiver. The DAW project saves the assigned name and passthrough setting. Use distinct names for tracks that need stable routes across sessions.

Share names are case-sensitive and contain 1–64 ASCII characters. Start with a letter or digit. Subsequent characters may also include `-` and `_`. Invalid edits leave the current source running.

The receiving program must support AudIO. This plug-in does not register a Windows recording device. Other AudIO programs can discover and receive a live source without a connection prompt. Audio flows while the host processes the track, even with the editor closed. A suspended track or a host that skips processing will stop the feed. Use real-time playback for live monitoring.

## Build on Windows

Use Git, CMake 3.24 or later and Visual Studio 2022 with Desktop development with C++ and a Windows SDK. Run these commands from the project root in PowerShell.

```powershell
git submodule update --init --recursive
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target AudIoWrapper_VST3 --parallel
```

Find the bundle in `build/AudIoWrapper_artefacts/Release/VST3/AudIO Wrapper.vst3`. The first configure downloads [JUCE 9.0.7](https://github.com/juce-framework/JUCE/releases/tag/9.0.7). The build statically links the pinned [AudIO submodule](external/aud-io) and includes its [MIT notice](external/aud-io/LICENSE) in the bundle.

The **Source.tar.gz** release asset includes both dependencies. To build from that archive, skip the Git step and add `"-DFETCHCONTENT_SOURCE_DIR_JUCE=$PWD/juce-src"` to the configure command. To reproduce a specific release, pass its numeric version with `-DAUDIO_WRAPPER_VERSION=0.1.0`, replacing `0.1.0` as needed.

## Build on macOS

The macOS build uses the same JUCE VST3 target and a POSIX AudIO transport based on `shm_open` and `mmap`. Configure and build with Xcode command-line tools and CMake.

```sh
git submodule update --init --recursive
cmake -S . -B build-macos -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-macos --config Release --target AudIoWrapper_VST3 --parallel
```

The bundle is written to `build-macos/AudIoWrapper_artefacts/Release/VST3/AudIO Wrapper.vst3`. macOS and Windows use separate native IPC namespaces, so an AudIO sender on one operating system is not visible to a receiver on the other.

For Developer ID distribution, sign the VST3 with a `Developer ID Application` identity, then create the installer with a `Developer ID Installer` identity. `scripts/package-macos.sh` performs those steps, embeds a welcome page, project description and the GPL-3.0-only and AudIO MIT license texts, and can optionally submit the package to Apple notarization when a `notarytool` keychain profile is supplied.

```sh
APPLICATION_IDENTITY="Developer ID Application: Your Name (TEAMID)" \
INSTALLER_IDENTITY="Developer ID Installer: Your Name (TEAMID)" \
scripts/package-macos.sh build-macos dist/AudIO-Wrapper.pkg
```

Pass a third argument containing the saved notarytool keychain profile to submit and staple the package in the same run.

```sh
scripts/package-macos.sh build-macos dist/AudIO-Wrapper.pkg aud-io-notary
```

Notarization requires Apple credentials configured locally with `xcrun notarytool store-credentials`. A Developer ID signature without a notarization ticket is rejected by Gatekeeper on a clean Mac.

## Test

```powershell
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build --config Release --target PluginTests --parallel
ctest --test-dir build -C Release --output-on-failure
```

On macOS, use the same targets with a macOS build directory and the Ninja generator.

```sh
cmake -S . -B build-macos -G Ninja -DBUILD_TESTING=ON
cmake --build build-macos --config Release --target PluginTests --parallel
ctest --test-dir build-macos -C Release --output-on-failure
```

Tests use real AudIO senders and receivers under temporary names. They check sample order, the two passthrough modes, host bypass, block sizes, format changes, source naming, saved state and editor interaction. For a manual cross-process check, run the SDK's `list` example to find the source, then its `receiver` example with that name. The frame count should increase in both passthrough modes.

## License

Copyright © 2026 reon-nynes <reon.nynes@gmail.com>. AudIO Wrapper is licensed under the [GNU General Public License version 3](LICENSE) (`GPL-3.0-only`). It comes without warranty.

The open-source build uses [JUCE under AGPLv3](https://github.com/juce-framework/JUCE/blob/9.0.7/LICENSE.md). The AudIO and VST3 SDKs retain their MIT licenses. The release includes the applicable notices and matching source code.
