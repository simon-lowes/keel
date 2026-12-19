#!/bin/bash
# Builds the macOS installer for the friends beta: one .pkg that puts the VST3, Audio Unit
# and CLAP plug-ins in /Library/Audio/Plug-Ins and the standalone app in /Applications,
# each a component the installer's "Customise" button can leave out, plus the licences.
#
#   packaging/macos/build-pkg.sh <folder with Keel.vst3, .component, .clap, .app> <version> <output.pkg>
#
# The package is not signed or notarised yet (that needs an Apple Developer ID), so the
# first open needs right-click > Open, or System Settings > Privacy & Security > Open Anyway.
set -euo pipefail

SRC=$1
VERSION=$2
OUT=$3
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

# One component package per format: id, the bundle, where it installs.
component()
{
    local id=$1 bundle=$2 dest=$3
    [ -e "$SRC/$bundle" ] || { echo "missing $SRC/$bundle" >&2; exit 1; }
    mkdir -p "$WORK/root-$id"
    cp -R "$SRC/$bundle" "$WORK/root-$id/"
    # Bundles must not be relocated to wherever an older copy happens to be.
    pkgbuild --analyze --root "$WORK/root-$id" "$WORK/$id.plist"
    plutil -replace 0.BundleIsRelocatable -bool NO "$WORK/$id.plist" 2>/dev/null || true
    # The installer merges a payload into what is already there, so a file an older build
    # had but this one doesn't would stay inside the bundle and break its signature. The
    # old copy goes first ($3 is the volume being installed to).
    mkdir -p "$WORK/scripts-$id"
    printf '#!/bin/sh\nrm -rf "${3%%/}%s/%s"\nexit 0\n' "$dest" "$bundle" > "$WORK/scripts-$id/preinstall"
    chmod +x "$WORK/scripts-$id/preinstall"
    pkgbuild --root "$WORK/root-$id" --component-plist "$WORK/$id.plist" \
             --scripts "$WORK/scripts-$id" \
             --identifier "com.keel.keel.$id" --version "$VERSION" \
             --install-location "$dest" "$WORK/$id.pkg"
}

component vst3 Keel.vst3 /Library/Audio/Plug-Ins/VST3
component au Keel.component /Library/Audio/Plug-Ins/Components
component clap Keel.clap /Library/Audio/Plug-Ins/CLAP
component app Keel.app /Applications

# The user guide and third-party licences, where the conclusion page says they are.
mkdir -p "$WORK/docs/Keel"
cp "$HERE/../user-guide.html" "$WORK/docs/Keel/User guide.html"
cp "$HERE/../third-party-licences.txt" "$WORK/docs/Keel/Third-party licences.txt"
SRC="$WORK/docs"
component docs Keel "/Library/Application Support"

sed "s/@VERSION@/$VERSION/g" "$HERE/distribution.xml" > "$WORK/distribution.xml"
mkdir -p "$WORK/resources"
cp "$HERE/welcome.txt" "$HERE/conclusion.txt" "$HERE/../third-party-licences.txt" "$WORK/resources/"

if [ -n "${APPLE_INSTALLER_IDENTITY:-}" ]; then
    productbuild --sign "$APPLE_INSTALLER_IDENTITY" --distribution "$WORK/distribution.xml" \
                 --package-path "$WORK" --resources "$WORK/resources" "$OUT"
else
    productbuild --distribution "$WORK/distribution.xml" --package-path "$WORK" \
                 --resources "$WORK/resources" "$OUT"
fi

# A quick look that every component made it in.
pkgutil --expand "$OUT" "$WORK/check"
for id in vst3 au clap app docs; do
    [ -d "$WORK/check/$id.pkg" ] || { echo "the installer is missing $id" >&2; exit 1; }
done
echo "Built $OUT"
