#!/bin/bash
# Tests an update package the way a friend's Mac will meet it, without installing anything on this Mac.
#
#   Packaging/test-update.sh dist/Cuttlefish-<version>-update.pkg [an older package, default dist/Stacks-0.1.3-update.pkg]
#
# 1. The package as Gatekeeper and the installer judge it: signature, notarisation, requirements,
#    every file it installs and where, the signatures of the bundles inside.
# 2. Its install scripts, run on a stand-in disk laid out like a Mac with the older version installed
#    (plug-ins, app, the engine data in its old folder) beside other people's plug-ins: what goes, what stays.
# 3. The upgrade of a player's own data: the older app runs first in a test home and writes its folders and
#    settings, a copy of this Mac's real library is added under the old names, then the new app runs there.
#    Every file must come through, renamed, unchanged; nothing may crash.
#
# Everything happens in a temporary folder. Apps started here are stopped by their process number, so a
# copy of Cuttlefish the developer has open is never touched.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
NEW_PKG="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
OLD_PKG="${2:-$ROOT/dist/Stacks-0.1.3-update.pkg}"
OLD_PKG="$(cd "$(dirname "$OLD_PKG")" && pwd)/$(basename "$OLD_PKG")"
W="$(mktemp -d "${TMPDIR:-/tmp}/cuttlefish-test.XXXXXX")"
PASS=0; FAIL=0
ok()   { if [ "$1" = 0 ]; then echo "  ok    $2"; PASS=$((PASS + 1)); else echo "  FAIL  $2"; FAIL=$((FAIL + 1)); fi; }
check(){ local what="$1"; shift; if "$@" >/dev/null 2>&1; then ok 0 "$what"; else ok 1 "$what"; fi; }
sums() { (cd "$1" && find . -type f ! -name .DS_Store -print0 | sort -z | xargs -0 md5 -r 2>/dev/null); }
START_STAMP="$W/start"; touch "$START_STAMP"

echo "package: $NEW_PKG"
echo "older:   $OLD_PKG"
echo "work:    $W"

#--------------------------------------------------------------------------------------------------------
echo "1. the package"
SIG="$(pkgutil --check-signature "$NEW_PKG" 2>&1)"
echo "$SIG" | grep -q "signed by a developer certificate issued by Apple for distribution"; ok $? "signed with a Developer ID Installer certificate"
echo "$SIG" | grep -q "Notarization: trusted by the Apple notary service"; ok $? "notarised by Apple"
check "the notarisation ticket is stapled (opens offline)" xcrun stapler validate "$NEW_PKG"
spctl -a -vv -t install "$NEW_PKG" 2>&1 | grep -q "source=Notarized Developer ID"; ok $? "Gatekeeper accepts it as a notarised Developer ID installer"
pkgutil --expand-full "$NEW_PKG" "$W/new" >/dev/null 2>&1; ok $? "it unpacks"
grep -q 'hostArchitectures="arm64"' "$W/new/Distribution" && grep -q '<os-version min="12.0"/>' "$W/new/Distribution"
ok $? "it asks for Apple silicon and macOS 12 or later, and refuses anything else with a message"
! grep -q "Cuttlefish-Engine.pkg" "$W/new/Distribution"; ok $? "it carries no engine data (that stays where an earlier installer put it)"
VERSION="$(sed -n 's/.*<pkg-ref id="com.hoffmanaudio.cuttlefish.au" version="\([0-9.]*\)".*/\1/p' "$W/new/Distribution" | head -1)"
echo "     version $VERSION"
for part in AU:Components/Cuttlefish.component:/Library/Audio/Plug-Ins/Components VST3:VST3/Cuttlefish.vst3:/Library/Audio/Plug-Ins/VST3 App:Cuttlefish.app:/Applications; do
    name="${part%%:*}"; rest="${part#*:}"; loc="${rest#*:}"
    dir="$W/new/Cuttlefish-$name.pkg"
    grep -q "install-location=\"$loc\"" "$dir/PackageInfo"; ok $? "$name installs to $loc"
    grep -q "relocatable=\"false\"" "$dir/PackageInfo"; ok $? "$name goes exactly there (not moved to another copy found elsewhere)"
    bundle="$(ls -d "$dir/Payload/"*.{component,vst3,app} 2>/dev/null | head -1)"
    check "$name: the bundle's signature is intact (deep, strict)" codesign --verify --deep --strict "$bundle"
    codesign -dvv "$bundle" 2>&1 | grep -q "Authority=Developer ID Application"; ok $? "$name: signed with the Developer ID Application certificate"
    codesign -dvv "$bundle" 2>&1 | grep -q "runtime"; ok $? "$name: hardened runtime on (required for notarisation)"
    v="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$bundle/Contents/Info.plist" 2>/dev/null)"
    [ "$v" = "$VERSION" ]; ok $? "$name: says version $v"
    bin="$bundle/Contents/MacOS/Cuttlefish"
    [ "$(lipo -archs "$bin" 2>/dev/null)" = "arm64" ]; ok $? "$name: Apple silicon code"
    ! otool -L "$bin" | tail -n +2 | grep -v -e "/System/Library/" -e "/usr/lib/" | grep -q .; ok $? "$name: needs only libraries every Mac has"
    # (the engine library names its own source files in its error messages; nothing else may name this Mac)
    ! strings "$bin" | grep "/Users/$(whoami)" | grep -v "/_deps/llama-src/" | grep -q .; ok $? "$name: no path of this Mac that it could try to open"
    [ "$(find "$bundle/Contents/Resources/Factory" -name '*.json' | wc -l | tr -d ' ')" = "$(find "$ROOT/Factory" -name '*.json' | wc -l | tr -d ' ')" ]; ok $? "$name: carries all $(find "$ROOT/Factory" -name '*.json' | wc -l | tr -d ' ') built-in sounds"
    for s in "$dir/Scripts/"*; do [ -f "$s" ] && { sh -n "$s"; ok $? "$name: $(basename "$s") script is valid shell"; }; done
done
spctl -a -t exec -vv "$W/new/Cuttlefish-App.pkg/Payload/Cuttlefish.app" 2>&1 | grep -q "source=Notarized Developer ID"; ok $? "Gatekeeper accepts the app as notarised"
AUPLIST="$W/new/Cuttlefish-AU.pkg/Payload/Cuttlefish.component/Contents/Info.plist"
[ "$(/usr/libexec/PlistBuddy -c 'Print :AudioComponents:0:subtype' "$AUPLIST")" = "Stck" ] && [ "$(/usr/libexec/PlistBuddy -c 'Print :AudioComponents:0:manufacturer' "$AUPLIST")" = "Hofa" ]
ok $? "the Audio Unit keeps Stacks' codes (Hofa / Stck): projects made with Stacks find it"
# every command in the scripts works under the target volume, nowhere else
! cat "$W/new/"*/Scripts/* 2>/dev/null | grep -E "rm |mv " | grep -v '"\$T/' | grep -q .; ok $? "every file the scripts remove or move is under the target volume"

#--------------------------------------------------------------------------------------------------------
echo "2. the install scripts on a stand-in disk"
pkgutil --expand-full "$OLD_PKG" "$W/old" > "$W/old-expand.log" 2>&1; ok $? "the older package unpacks"
if [ ! -d "$W/old" ] || ! ls -d "$W/old/"*App.pkg/Payload/*.app >/dev/null 2>&1; then
    sed 's/^/     /' "$W/old-expand.log"
    echo "  FAIL  the older package could not be read: the rest needs it, stopping here"
    echo; echo "$PASS passed, $((FAIL + 1)) failed"; echo "UPDATE TEST FAILED"; exit 1
fi
T="$W/target"
mkdir -p "$T/Library/Audio/Plug-Ins/Components" "$T/Library/Audio/Plug-Ins/VST3" "$T/Applications" "$T/Library/Application Support/Stacks/models"
cp -R "$W/old/"*AU.pkg/Payload/*.component "$T/Library/Audio/Plug-Ins/Components/"
cp -R "$W/old/"*VST3.pkg/Payload/*.vst3 "$T/Library/Audio/Plug-Ins/VST3/"
cp -R "$W/old/"*App.pkg/Payload/*.app "$T/Applications/"
echo "stand-in for the engine data" > "$T/Library/Application Support/Stacks/models/Qwen3-4B-Q4_K_M.gguf"
# other people's things on the same disk
mkdir -p "$T/Library/Audio/Plug-Ins/Components/Other Synth.component/Contents" "$T/Library/Audio/Plug-Ins/VST3/Other Synth.vst3/Contents" \
         "$T/Applications/Other App.app/Contents" "$T/Library/Application Support/Other Company"
for f in "$T/Library/Audio/Plug-Ins/Components/Other Synth.component/Contents/x" "$T/Library/Audio/Plug-Ins/VST3/Other Synth.vst3/Contents/x" \
         "$T/Applications/Other App.app/Contents/x" "$T/Library/Application Support/Other Company/x" \
         "$T/Library/Audio/Plug-Ins/Components/Stacks Old Backup.txt"; do echo keep > "$f"; done
[ -d "$T/Library/Audio/Plug-Ins/Components/Stacks.component" ] && [ -d "$T/Applications/Stacks.app" ]; ok $? "the stand-in disk has Stacks installed as the older package left it"
sums "$T" | grep -v -e "/Stacks.component/" -e "/Stacks.vst3/" -e "/Stacks.app/" > "$W/before-others"

run_scripts() {   # $1 preinstall or postinstall
    for part in AU VST3 App; do
        s="$W/new/Cuttlefish-$part.pkg/Scripts/$1"
        [ -f "$s" ] && /bin/sh "$s" "$NEW_PKG" "/" "$T" "/"
    done
}
run_scripts preinstall
[ ! -e "$T/Library/Audio/Plug-Ins/Components/Stacks.component" ] && [ ! -e "$T/Library/Audio/Plug-Ins/VST3/Stacks.vst3" ] && [ ! -e "$T/Applications/Stacks.app" ]
ok $? "before installing, Stacks' Audio Unit, VST3 and app are removed (they answer to the same codes)"
# what the installer then puts down
cp -R "$W/new/Cuttlefish-AU.pkg/Payload/Cuttlefish.component" "$T/Library/Audio/Plug-Ins/Components/"
cp -R "$W/new/Cuttlefish-VST3.pkg/Payload/Cuttlefish.vst3" "$T/Library/Audio/Plug-Ins/VST3/"
cp -R "$W/new/Cuttlefish-App.pkg/Payload/Cuttlefish.app" "$T/Applications/"
run_scripts postinstall
sums "$T" | grep -v -e "/Stacks.component/" -e "/Stacks.vst3/" -e "/Stacks.app/" -e "/Cuttlefish.component/" -e "/Cuttlefish.vst3/" -e "/Cuttlefish.app/" > "$W/after-others"
diff -q "$W/before-others" "$W/after-others" >/dev/null; ok $? "everything else on the disk is exactly as it was (other plug-ins, apps, a file named Stacks..., the engine data)"
[ "$(cat "$T/Library/Application Support/Stacks/models/Qwen3-4B-Q4_K_M.gguf")" = "stand-in for the engine data" ]; ok $? "the engine data stays where the older installer put it (the new code looks there)"
run_scripts preinstall; run_scripts postinstall
[ -d "$T/Library/Audio/Plug-Ins/Components/Cuttlefish.component" ]; ok $? "installing the same update twice is harmless"
rm -rf "$W/fresh"; mkdir -p "$W/fresh"; T="$W/fresh"; run_scripts preinstall; run_scripts postinstall
[ -z "$(ls -A "$W/fresh")" ]; ok $? "on a Mac that never had Stacks the scripts do nothing"

#--------------------------------------------------------------------------------------------------------
echo "3. a player's own data, carried over"
H="$W/home"; mkdir -p "$H"
OLD_APP="$(ls -d "$W/old/"*App.pkg/Payload/*.app | head -1)"
OLD_BIN="$OLD_APP/Contents/MacOS/$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$OLD_APP/Contents/Info.plist")"
OLD_ID="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$OLD_APP/Contents/Info.plist")"
CFFIXED_USER_HOME="$H" "$OLD_BIN" >/dev/null 2>&1 &
OLD_PID=$!
sleep 10
kill -0 "$OLD_PID" 2>/dev/null; ok $? "the older app runs in the test home"
osascript -e "tell application id \"$OLD_ID\" to quit" >/dev/null 2>&1
for i in 1 2 3 4 5 6 7 8 9 10; do kill -0 "$OLD_PID" 2>/dev/null || break; sleep 1; done
kill -9 "$OLD_PID" 2>/dev/null
[ -d "$H/Music/Stacks Patches/Factory" ] && [ -f "$H/Library/Application Support/Stacks/Stacks.settings" ]; ok $? "it left its folders and settings under the old name, as on a friend's Mac"
if [ ! -d "$H/Music/Stacks Patches" ]; then
    echo "  FAIL  without the older app's folders there is nothing to carry over: stopping here"
    echo; echo "$PASS passed, $((FAIL + 1)) failed"; echo "UPDATE TEST FAILED"; exit 1
fi
# a long-used library: a copy of this Mac's real one, under the old names
REAL_LIB="$HOME/Music/Cuttlefish Patches"; [ -d "$REAL_LIB" ] || REAL_LIB="$HOME/Music/Stacks Patches"
REAL_DATA="$HOME/Library/Application Support/Cuttlefish"; [ -d "$REAL_DATA" ] || REAL_DATA="$HOME/Library/Application Support/Stacks"
if [ -d "$REAL_LIB" ]; then
    (cd "$REAL_LIB" && find . -mindepth 1 -maxdepth 1 ! -name Factory ! -name .installed -exec cp -R {} "$H/Music/Stacks Patches/" \;)
fi
for d in history wavetables ratings; do [ -d "$REAL_DATA/$d" ] && cp -R "$REAL_DATA/$d" "$H/Library/Application Support/Stacks/"; done
sums "$H/Music/Stacks Patches" | grep -v -e " ./Factory/" -e " ./.installed" > "$W/lib-before"
sums "$H/Library/Application Support/Stacks" | grep -v -e "Stacks.settings" -e "llama.log" > "$W/data-before"
echo "     $(wc -l < "$W/lib-before" | tr -d ' ') files of the player's own in the library, $(wc -l < "$W/data-before" | tr -d ' ') in the settings folder"
[ "$(wc -l < "$W/lib-before" | tr -d ' ')" -gt 0 ]; ok $? "there is a real library to carry over (not an empty one that passes by default)"
cp "$H/Library/Application Support/Stacks/Stacks.settings" "$W/settings-before"

NEW_BIN="$W/new/Cuttlefish-App.pkg/Payload/Cuttlefish.app/Contents/MacOS/Cuttlefish"
CFFIXED_USER_HOME="$H" "$NEW_BIN" >/dev/null 2>&1 &
NEW_PID=$!
sleep 15
kill -0 "$NEW_PID" 2>/dev/null; ok $? "the new app starts on the old data and keeps running"
{ kill -TERM "$NEW_PID"; sleep 2; kill -9 "$NEW_PID"; wait "$NEW_PID"; } 2>/dev/null
[ -d "$H/Music/Cuttlefish Patches" ] && [ ! -e "$H/Music/Stacks Patches" ]; ok $? "Music/Stacks Patches is now Music/Cuttlefish Patches"
[ -d "$H/Library/Application Support/Cuttlefish" ] && [ ! -e "$H/Library/Application Support/Stacks" ]; ok $? "the settings folder has its new name too"
[ -f "$H/Library/Application Support/Cuttlefish/Cuttlefish.settings" ] && [ ! -e "$H/Library/Application Support/Cuttlefish/Stacks.settings" ]; ok $? "and the settings file"
sums "$H/Music/Cuttlefish Patches" | grep -v -e " ./Factory/" -e " ./.installed" > "$W/lib-after"
missing="$(comm -23 "$W/lib-before" "$W/lib-after" | wc -l | tr -d ' ')"
[ "$missing" = 0 ]; ok $? "every one of the player's sounds, samples, tables and ratings is there, byte for byte ($missing missing or changed)"
sums "$H/Library/Application Support/Cuttlefish" | grep -v -e "settings" -e "llama.log" > "$W/data-after"
missing="$(comm -23 "$W/data-before" "$W/data-after" | wc -l | tr -d ' ')"
[ "$missing" = 0 ]; ok $? "so is everything in the settings folder (history, wavetables, ratings: $missing missing or changed)"
lost=0
for key in $(grep -o 'name="[^"]*"' "$W/settings-before" | sed 's/name="//;s/"//'); do
    grep -q "name=\"$key\"" "$H/Library/Application Support/Cuttlefish/Cuttlefish.settings" || { echo "     setting lost: $key"; lost=$((lost + 1)); }
done
[ "$lost" = 0 ]; ok $? "every setting the older version wrote is still set"
[ "$(find "$H/Music/Cuttlefish Patches/Factory" -name '*.json' | wc -l | tr -d ' ')" -ge "$(find "$ROOT/Factory" -name '*.json' | wc -l | tr -d ' ')" ]; ok $? "the new built-in sounds were added to the library"

H2="$W/home-new"; mkdir -p "$H2"
CFFIXED_USER_HOME="$H2" "$NEW_BIN" >/dev/null 2>&1 &
P2=$!; sleep 12
kill -0 "$P2" 2>/dev/null; ok $? "the new app also starts on a Mac where Stacks never ran"
{ kill -TERM "$P2"; sleep 2; kill -9 "$P2"; wait "$P2"; } 2>/dev/null
[ -d "$H2/Music/Cuttlefish Patches/Factory" ] && [ ! -e "$H2/Music/Stacks Patches" ]; ok $? "there it makes the Cuttlefish folders and nothing under the old name"

crashes="$(find "$HOME/Library/Logs/DiagnosticReports" -newer "$START_STAMP" \( -iname '*Cuttlefish*' -o -iname '*Stacks*' \) 2>/dev/null | wc -l | tr -d ' ')"
[ "$crashes" = 0 ]; ok $? "no crash report from any of it"
echo "$W/home" > "$W/test-home-path"

echo
echo "$PASS passed, $FAIL failed"
[ "$FAIL" = 0 ] && echo "UPDATE TEST PASSED" || echo "UPDATE TEST FAILED"
echo "(test folders kept in $W)"
[ "$FAIL" = 0 ]
