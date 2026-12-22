#!/bin/sh
set -eu

if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
    echo "Usage: $0 BUILD_DIR OUTPUT_PKG [NOTARY_PROFILE]" >&2
    exit 2
fi

BUILD_DIR=$1
OUTPUT_PKG=$2
NOTARY_PROFILE=${3-}
APPLICATION_IDENTITY=${APPLICATION_IDENTITY:?Set APPLICATION_IDENTITY to a Developer ID Application identity}
INSTALLER_IDENTITY=${INSTALLER_IDENTITY:?Set INSTALLER_IDENTITY to a Developer ID Installer identity}
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
PROJECT_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)
RESOURCES="$SCRIPT_DIR/../packaging/macos"

BUNDLE="$BUILD_DIR/AudIoWrapper_artefacts/Release/VST3/AudIO Wrapper.vst3"
if [ ! -d "$BUNDLE" ]; then
    echo "VST3 bundle not found at $BUNDLE" >&2
    exit 1
fi

mkdir -p "$(dirname "$OUTPUT_PKG")"
codesign --force --options runtime --timestamp --sign "$APPLICATION_IDENTITY" "$BUNDLE"
codesign --verify --deep --strict "$BUNDLE"

TEMP_DIR=$(mktemp -d "${TMPDIR:-/tmp}/aud-io-wrapper-pkg.XXXXXX")
trap ' /bin/rm -rf "$TEMP_DIR" ' EXIT
COMPONENT_PKG="$TEMP_DIR/AudIO-Wrapper-component.pkg"
PACKAGE_RESOURCES="$TEMP_DIR/resources"
mkdir -p "$PACKAGE_RESOURCES"

append_license() {
    title=$1
    path=$2
    if [ -f "$path" ]; then
        printf '<h2>%s</h2><pre>\n' "$title"
        sed -e 's/&/\&amp;/g' -e 's/</\&lt;/g' -e 's/>/\&gt;/g' "$path" | sed 's/$/<br>/g'
        printf '%s\n' '</pre>'
    fi
}

# Keep the full project and dependency licenses in the installer agreement.
{
    printf '%s\n' '<!doctype html><html><head><meta charset="utf-8"><title>Licenses</title></head><body>'
    printf '%s\n' '<h1>AudIO Wrapper licenses</h1>'
    append_license 'AudIO Wrapper GPL-3.0-only' "$PROJECT_ROOT/LICENSE"
    append_license 'AudIO MIT license' "$PROJECT_ROOT/external/aud-io/LICENSE"
    append_license 'JUCE license' "$BUILD_DIR/_deps/juce-src/LICENSE.md"
    append_license 'VST3 SDK license' "$BUILD_DIR/_deps/juce-src/modules/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt"
    printf '%s\n' '</body></html>'
} > "$PACKAGE_RESOURCES/license.html"
cp "$RESOURCES/welcome.html" "$PACKAGE_RESOURCES/welcome.html"
cp "$RESOURCES/readme.html" "$PACKAGE_RESOURCES/readme.html"
cp "$RESOURCES/distribution.xml" "$PACKAGE_RESOURCES/distribution.xml"

pkgbuild \
    --component "$BUNDLE" \
    --install-location /Library/Audio/Plug-Ins/VST3 \
    --identifier com.audiowrapper.vst3.pkg \
    --version 0.1.0 \
    --sign "$INSTALLER_IDENTITY" \
    "$COMPONENT_PKG"

productbuild \
    --distribution "$PACKAGE_RESOURCES/distribution.xml" \
    --resources "$PACKAGE_RESOURCES" \
    --package-path "$TEMP_DIR" \
    --sign "$INSTALLER_IDENTITY" \
    "$OUTPUT_PKG"
pkgutil --check-signature "$OUTPUT_PKG"

if [ -n "$NOTARY_PROFILE" ]; then
    xcrun notarytool submit "$OUTPUT_PKG" --keychain-profile "$NOTARY_PROFILE" --wait
    xcrun stapler staple "$OUTPUT_PKG"
    xcrun stapler validate "$OUTPUT_PKG"
fi
