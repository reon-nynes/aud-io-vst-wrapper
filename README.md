# AudIO Wrapper

A Windows x64 VST3 effect that shares a DAW track with [AudIO](https://github.com/audcore/aud-io) receivers on the same computer. It sends the audio arriving at the insert, including any effects earlier in the chain. It supports matching mono or stereo input and output at the host's sample rate.

[Download the Windows x64 ZIP from the latest release](https://github.com/reon-nynes/aud-io-vst-wrapper/releases/latest).

## Install and use

1. Copy the **entire `AudIO Wrapper.vst3` folder** into `C:\Program Files\Common Files\VST3\` or a VST3 directory scanned by your host. The bundle includes the AudIO sender. No separate AudIO DLL is needed.
2. Rescan plug-ins, insert **AudIO Wrapper** on a track, and run audio through it.
3. In the receiving app, select the exact source name shown in the plug-in. A track named `Bass` starts as `AudIO_Bass` if the host supplies its name. If the source name is busy, AudIO adds a suffix such as `_1`.
4. Choose a **Mode** and start playback. New instances use **Passthrough (Mute on Playback)**.

## Mode

| Mode | AudIO during playback | DAW during playback | DAW when stopped | DAW during offline render |
| --- | --- | --- | --- | --- |
| Disable | Off | Pass | Pass | Pass |
| Passthrough (Mute on Playback) | Send | Mute | Pass | Pass |
| Passthrough (Mute All) | Send | Mute | Mute | Mute |

Both Passthrough modes send the input to AudIO before muting the DAW output. The output stays muted during playback even if sending fails. Host bypass behaves like **Disable**.

The plug-in sends no frames while the transport is stopped or during an offline render. The source may remain visible in the receiver so you can switch modes without reconnecting. Render detection depends on the host's offline flag. If a host reports a real-time export as playback, select **Disable** to keep audio in that export.

**Upgrading from v0.1.2 or earlier** keeps the previous DAW output. Projects saved with **Pass audio through to DAW** checked load in **Disable**, so choose a Passthrough mode to resume sending. Unchecked instances load in **Passthrough (Mute All)**. Check any automation for the old switch and reassign it to **Mode**.

## Source names

The plug-in adds `AudIO_` on insertion and follows track renames reported by the host, even with the editor closed. For example, renaming a track to `Lead / Vocals-2` changes the source to `AudIO_Lead_Vocals-2`. If the cleaned name already starts with `AudIO_`, the plug-in keeps that prefix without adding another. A new instance with no usable track name starts as `AudIO_Source`.

The plug-in skips leading characters up to the first ASCII letter or digit, keeps letters, digits, hyphens and underscores, and replaces runs of unsupported characters between them with one underscore. The 64-character limit includes the prefix.

To override the name, type it and click **Apply**. Press Escape or close the editor to discard a draft. The DAW project saves the assigned name and mode. Manual names and names saved by older versions keep their original spelling until the host reports a different track name. After any source rename, select the new name in the receiver.

Share names are case-sensitive and contain 1–64 ASCII characters. Start with a letter or digit. Subsequent characters may also include `-` and `_`. Invalid edits leave the current source running.

In REAPER, wrap a scripted rename in an undo block so the host notifies the VST3. This Lua example renames the first selected track and sets the source to `AudIO_Lead_Vocals` if that name is available.

```lua
local track = reaper.GetSelectedTrack(0, 0)
if track then
    reaper.Undo_BeginBlock()
    reaper.GetSetMediaTrackInfo_String(track, "P_NAME", "Lead Vocals", true)
    reaper.Undo_EndBlock("Rename track", -1)
end
```

## Receiving audio

The receiving program must support AudIO. This plug-in does not register a Windows recording device. Other AudIO programs can discover and receive a live source without a connection prompt. Sending continues during playback with the editor closed. A suspended track or a host that skips processing will stop the feed. If the plug-in receives no playhead position, it treats real-time processing as playback.

## Build

Use Git, CMake 3.24 or later and Visual Studio 2022 with Desktop development with C++ and a Windows SDK. Run these commands from the project root in PowerShell.

```powershell
git submodule update --init --recursive
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target AudIoWrapper_VST3 --parallel
```

Find the bundle in `build/AudIoWrapper_artefacts/Release/VST3/AudIO Wrapper.vst3`. The first configure downloads [JUCE 9.0.7](https://github.com/juce-framework/JUCE/releases/tag/9.0.7). The build statically links the pinned [AudIO submodule](external/aud-io) and includes its [MIT notice](external/aud-io/LICENSE) in the bundle.

The **Source.tar.gz** release asset includes both dependencies. To build from that archive, skip the Git step and add `"-DFETCHCONTENT_SOURCE_DIR_JUCE=$PWD/juce-src"` to the configure command. To reproduce a specific release, pass its numeric version with `"-DAUDIO_WRAPPER_VERSION=0.1.3"`, replacing `0.1.3` as needed.

## Test

```powershell
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build --config Release --target PluginTests --parallel
ctest --test-dir build -C Release --output-on-failure
```

Tests use real AudIO senders and receivers under temporary names. They check all three modes during playback, stop and offline rendering, plus sample order, host bypass, block sizes, format changes, source naming, saved state, migration and editor interaction. For a manual cross-process check, run the SDK's `list` example to find the source, then its `receiver` example with that name. The frame count should increase during playback in both Passthrough modes.

## License

Copyright © 2026 reon-nynes <reon.nynes@gmail.com>. AudIO Wrapper is licensed under the [GNU General Public License version 3](LICENSE) (`GPL-3.0-only`). It comes without warranty.

The open-source build uses [JUCE under AGPLv3](https://github.com/juce-framework/JUCE/blob/9.0.7/LICENSE.md). The AudIO and VST3 SDKs retain their MIT licenses. The release includes the applicable notices and matching source code.
