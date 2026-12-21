param([Parameter(Mandatory)][string]$Tag)

$ErrorActionPreference = 'Stop'
if ($Tag -cnotmatch '\Av[0-9]+\.[0-9]+\.[0-9]+\z') { throw 'Expected a tag like v0.1.0' }
$base = "build/AudIO-Wrapper-$Tag"
$bundle = 'build/AudIoWrapper_artefacts/Release/VST3/AudIO Wrapper.vst3'
$resources = "$bundle/Contents/Resources"
$metadata = Get-Content -LiteralPath "$resources/moduleinfo.json" -Raw | ConvertFrom-Json
if ("v$($metadata.Version)" -cne $Tag) { throw "Bundle version does not match $Tag" }
if (!(Test-Path -LiteralPath "$bundle/Contents/x86_64-win/AudIO Wrapper.vst3")) { throw 'Missing VST3 binary' }

$juce = 'build/_deps/juce-src'
$notices = @(
    'LICENSE.md'
    'modules/juce_gui_extra/native/typescript/webview-interop/LICENSE-AGPL.md'
    'modules/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt'
    'modules/juce_core/zip/zlib/LICENSE'
    'modules/juce_graphics/fonts/harfbuzz/COPYING'
    'modules/juce_graphics/unicode/sheenbidi/LICENSE'
    'modules/juce_graphics/drawables/lunasvg/LICENSE'
    'modules/juce_graphics/drawables/lunasvg/plutovg/LICENSE'
    'modules/juce_graphics/image_formats/pnglib/LICENSE'
    'modules/juce_graphics/image_formats/libwebp/COPYING'
    'modules/juce_graphics/image_formats/jpglib/README'
)
& {
    "AudIO Wrapper $Tag - Copyright 2026 reon-nynes <reon.nynes@gmail.com> (GPL-3.0-only)"
    "Corresponding source: https://github.com/reon-nynes/aud-io-vst-wrapper/releases/tag/$Tag"
    'This build uses the AGPLv3 edition of JUCE.'
    'This software is based in part on the work of the Independent JPEG Group.'
    foreach ($file in $notices) {
        "`n--- JUCE/$file ---`n"
        Get-Content -LiteralPath "$juce/$file" -Raw
    }
} | Set-Content -LiteralPath "$resources/Notices.txt" -Encoding utf8
Compress-Archive -LiteralPath $bundle -DestinationPath "$base-Windows-x64.zip" -Force

# Include the pinned SDK and framework that GitHub's automatic source archives omit.
tar.exe -czf "$base-Source.tar.gz" --exclude=.git .github .gitignore .gitmodules CMakeLists.txt LICENSE README.md scripts Source Tests external/aud-io -C build/_deps juce-src
if ($LASTEXITCODE) { throw 'Could not archive the source tree' }
