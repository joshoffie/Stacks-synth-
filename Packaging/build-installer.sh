#!/bin/sh
# Builds the signed macOS installer: Cuttlefish-<version>.pkg with the Audio Unit,
# the VST3, the standalone app and the sound engine data.
#
# Cuttlefish was called Stacks. The plug-in answers to the same codes as it did
# (so projects made with Stacks open), which means a Stacks plug-in left beside
# it would clash: every package here removes the bundle of the old name before
# it installs, and the engine package takes over the engine data's old folder
# instead of putting a second 2.5 GB copy beside it.
#
#   Packaging/build-installer.sh [--model /path/to/engine.gguf] [--notary-profile NAME] [--skip-build] [--update-only]
#
# Produces dist/Cuttlefish-<version>.pkg (full: plug-ins, app and the engine data,
# for a first install) and dist/Cuttlefish-<version>-update.pkg (plug-ins and app
# only, a few MB, for everyone who already has the engine data). --update-only
# skips the full package and does not need the engine file.
#
# Signing uses the Developer ID certificates in the login keychain. Pass
# --notary-profile with a profile made by `xcrun notarytool store-credentials`
# to notarize and staple the package so it opens on another Mac with no
# Gatekeeper detour. Without it the package is signed but not notarised.
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$ROOT/build.nosync"
OUT="$ROOT/dist"
# Staged outside the project: iCloud Drive re-adds Finder attributes that codesign rejects.
WORK="$(mktemp -d "${TMPDIR:-/tmp}/cuttlefish-installer.XXXXXX")"
STAGE="$WORK/stage"
trap 'rm -rf "$WORK"' EXIT
APP_ID="Developer ID Application"
PKG_ID="Developer ID Installer"
MODEL=""
PROFILE=""
SKIP_BUILD=0
UPDATE_ONLY=0

while [ $# -gt 0 ]; do
    case "$1" in
        --model) MODEL="$2"; shift 2 ;;
        --notary-profile) PROFILE="$2"; shift 2 ;;
        --skip-build) SKIP_BUILD=1; shift ;;
        --update-only) UPDATE_ONLY=1; shift ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
done

VERSION="$(sed -n 's/^project(Cuttlefish VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")"
[ -n "$VERSION" ] || { echo "could not read the version from CMakeLists.txt" >&2; exit 1; }

# The engine data: the user's own copy, else the shared one, else a path given.
if [ -z "$MODEL" ]; then
    for candidate in "$HOME/Library/Application Support/Cuttlefish/models/Qwen3-4B-Q4_K_M.gguf" \
                     "/Library/Application Support/Cuttlefish/models/Qwen3-4B-Q4_K_M.gguf" \
                     "$HOME/Library/Application Support/Stacks/models/Qwen3-4B-Q4_K_M.gguf" \
                     "/Library/Application Support/Stacks/models/Qwen3-4B-Q4_K_M.gguf"; do
        [ -f "$candidate" ] && MODEL="$candidate" && break
    done
fi
if [ "$UPDATE_ONLY" = 0 ]; then
    [ -f "$MODEL" ] || { echo "engine data not found; pass --model /path/to/Qwen3-4B-Q4_K_M.gguf (or --update-only)" >&2; exit 1; }
fi

echo "== Cuttlefish $VERSION"
[ "$UPDATE_ONLY" = 0 ] && echo "   engine data: $MODEL ($(du -h "$MODEL" | cut -f1))"

if [ "$SKIP_BUILD" = 0 ]; then
    echo "== building"
    cmake -S "$ROOT" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release >/dev/null
    cmake --build "$BUILD" --target Stacks_Standalone Stacks_AU Stacks_VST3
fi

ART="$BUILD/Stacks_artefacts/Release"
rm -rf "$STAGE"
mkdir -p "$STAGE/app" "$STAGE/au" "$STAGE/vst3" "$STAGE/engine/Library/Application Support/Cuttlefish/models" "$WORK/pkgs" "$STAGE/res" "$OUT"
cp -R "$ART/Standalone/Cuttlefish.app" "$STAGE/app/"
cp -R "$ART/AU/Cuttlefish.component" "$STAGE/au/"
cp -R "$ART/VST3/Cuttlefish.vst3" "$STAGE/vst3/"
if [ "$UPDATE_ONLY" = 0 ]; then
    cp "$MODEL" "$STAGE/engine/Library/Application Support/Cuttlefish/models/Qwen3-4B-Q4_K_M.gguf"
    chmod -R a+rX "$STAGE/engine"
fi
cp "$ROOT/Packaging/welcome.txt" "$ROOT/Packaging/conclusion.txt" "$STAGE/res/"

echo "== signing bundles"
for bundle in "$STAGE/app/Cuttlefish.app" "$STAGE/au/Cuttlefish.component" "$STAGE/vst3/Cuttlefish.vst3"; do
    xattr -cr "$bundle"
    codesign --force --timestamp --options runtime \
             --entitlements "$ROOT/Packaging/Cuttlefish.entitlements" \
             --sign "$APP_ID" "$bundle"
    codesign --verify --strict --verbose=1 "$bundle"
done

echo "== component packages"
# What each package does before it installs: the bundle a copy called Stacks left goes (it would answer
# to the same plug-in codes), and the engine data's old folder is taken over under the new name.
# The scripts work on the volume the installer is installing to ($3: "/" for the startup disk), so they
# can be tried on a test folder first (Packaging/test-update.sh) and never reach past that volume.
script() {   # $1 package, $2 preinstall or postinstall, $3... the shell lines to run
    scripts="$WORK/scripts-$1"
    name="$2"
    shift 2
    mkdir -p "$scripts"
    {
        echo '#!/bin/sh'
        echo 'T="${3%/}"   # the target volume without its trailing slash: "" for the startup disk'
        for line in "$@"; do echo "$line"; done
        echo 'exit 0'
    } > "$scripts/$name"
    chmod 755 "$scripts/$name"
}
script au     preinstall  'rm -rf "$T/Library/Audio/Plug-Ins/Components/Stacks.component"'
script vst3   preinstall  'rm -rf "$T/Library/Audio/Plug-Ins/VST3/Stacks.vst3"'
script app    preinstall  'rm -rf "$T/Applications/Stacks.app"'
script engine preinstall  'if [ -d "$T/Library/Application Support/Stacks" ] && [ ! -e "$T/Library/Application Support/Cuttlefish" ]; then mv "$T/Library/Application Support/Stacks" "$T/Library/Application Support/Cuttlefish"; fi'
# After the Audio Unit lands: the receipts of the old name's packages are forgotten (their files are gone),
# and the Audio Unit registry is restarted so hosts see the new bundle at once. Only on the startup disk.
script au     postinstall 'if [ -z "$T" ]; then' \
                          '  for id in com.hoffmanaudio.stacks.au com.hoffmanaudio.stacks.vst3 com.hoffmanaudio.stacks.app; do pkgutil --forget "$id" >/dev/null 2>&1 || true; done' \
                          '  killall -9 AudioComponentRegistrar >/dev/null 2>&1 || true' \
                          'fi'

pkgbuild --component "$STAGE/au/Cuttlefish.component" --install-location /Library/Audio/Plug-Ins/Components --scripts "$WORK/scripts-au" \
         --identifier com.hoffmanaudio.cuttlefish.au --version "$VERSION" "$WORK/pkgs/Cuttlefish-AU.pkg" >/dev/null
pkgbuild --component "$STAGE/vst3/Cuttlefish.vst3" --install-location /Library/Audio/Plug-Ins/VST3 --scripts "$WORK/scripts-vst3" \
         --identifier com.hoffmanaudio.cuttlefish.vst3 --version "$VERSION" "$WORK/pkgs/Cuttlefish-VST3.pkg" >/dev/null
pkgbuild --component "$STAGE/app/Cuttlefish.app" --install-location /Applications --scripts "$WORK/scripts-app" \
         --identifier com.hoffmanaudio.cuttlefish.app --version "$VERSION" "$WORK/pkgs/Cuttlefish-App.pkg" >/dev/null
if [ "$UPDATE_ONLY" = 0 ]; then
    pkgbuild --root "$STAGE/engine" --install-location / --scripts "$WORK/scripts-engine" \
             --identifier com.hoffmanaudio.cuttlefish.engine --version "$VERSION" "$WORK/pkgs/Cuttlefish-Engine.pkg" >/dev/null
fi

sed "s/@VERSION@/$VERSION/g" "$ROOT/Packaging/welcome-update.txt" > "$STAGE/res/welcome-update.txt"

# Two products from the same components: the full installer (first install,
# carries the engine data) and the update (plug-ins and app only, a few MB).
build_product() {   # $1 distribution file, $2 output name
    echo "== product package: $2"
    sed "s/@VERSION@/$VERSION/g" "$ROOT/Packaging/$1" > "$WORK/$1"
    local pkg="$WORK/$2"
    productbuild --distribution "$WORK/$1" --package-path "$WORK/pkgs" --resources "$STAGE/res" \
                 --sign "$PKG_ID" --timestamp "$pkg" >/dev/null
    pkgutil --check-signature "$pkg" | sed -n 2p
    if [ -n "$PROFILE" ]; then
        echo "   notarizing (a few minutes)"
        xcrun notarytool submit "$pkg" --keychain-profile "$PROFILE" --wait | grep -E "status:|id:" | tail -2
        xcrun stapler staple "$pkg" >/dev/null
        spctl -a -vv -t install "$pkg" 2>&1 | sed -n 2p
    else
        echo "   not notarized: pass --notary-profile NAME to notarize and staple"
    fi
    mv -f "$pkg" "$OUT/$2"
    echo "   $OUT/$2 ($(du -h "$OUT/$2" | cut -f1))"
}

build_product distribution-update.xml "Cuttlefish-$VERSION-update.pkg"
if [ "$UPDATE_ONLY" = 0 ]; then
    build_product distribution.xml "Cuttlefish-$VERSION.pkg"
fi
echo "== done"
