#!/usr/bin/env bash
# R4N release publisher (runs in GitHub Actions on a pushed tag vX.Y.Z, from any branch).
#
# Turns the files the Windows build job produced into an immutable GitHub release:
#   1. the tag must equal the version in the source (VERSION_FILE / VERSION_REGEX), and must not exist as a release yet
#   2. the files get versioned names: <Name>-<ver>-Windows-x64-Setup.exe, <Name>-<ver>-VST3-Windows-x64.zip (+ extras)
#   3. r4n-manifest.json is generated from those final files (r4n_manifest.py)
#   4. a DRAFT release is created with every file, the uploads are downloaded again and compared byte for byte,
#      and only then the release is published. A failed check leaves a draft that nobody can install.
#
# Required environment (set in the workflow):
#   PRODUCT_ID, DISPLAY_NAME, DESCRIPTION, CATEGORY (Instrument|Effect), FAMILY (inno|nsis|xsetup), UNINSTALL_KEY,
#   BUNDLE_NAME (e.g. Kural.vst3), SETUP (path of the built installer), ZIP (path of the portable zip),
#   VERSION_FILE + VERSION_REGEX (first capture group is the version), GH_TOKEN, GITHUB_REPOSITORY, GITHUB_SHA, GITHUB_REF_NAME
# Optional: EXTRA_ASSETS (space-separated paths, uploaded as they are), ARTWORK (png), NOTES_FILE (markdown)
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

tag="${GITHUB_REF_NAME:?}"
[[ "$tag" =~ ^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(-[0-9A-Za-z.-]+)?$ ]] || { echo "::error::tag $tag is not vMAJOR.MINOR.PATCH[-pre]"; exit 1; }
version="${tag#v}"
src_version=$(python3 -c 'import re,sys; m=re.search(sys.argv[1], open(sys.argv[2], encoding="utf-8").read(), re.M); print(m.group(1) if m else "")' "$VERSION_REGEX" "$VERSION_FILE")
[ "$src_version" = "$version" ] || { echo "::error::tag $tag does not match the source version '$src_version' in $VERSION_FILE"; exit 1; }

if gh api "repos/$GITHUB_REPOSITORY/releases/tags/$tag" >/dev/null 2>&1; then
  echo "::error::a release $tag already exists. Releases are immutable: publish a new version number instead."; exit 1
fi

out=release-out; rm -rf "$out"; mkdir -p "$out"
setup="$out/${DISPLAY_NAME}-${version}-Windows-x64-Setup.exe"
zip="$out/${DISPLAY_NAME}-${version}-VST3-Windows-x64.zip"
cp "$SETUP" "$setup"; cp "$ZIP" "$zip"
extras=()
for spec in ${EXTRA_ASSETS:-}; do   # "path" or "path=Release-Name-{version}.zip"
  f="${spec%%=*}"; name="$(basename "$f")"
  [[ "$spec" == *=* ]] && name="${spec#*=}"; name="${name//\{version\}/$version}"
  cp "$f" "$out/$name"; extras+=("$out/$name")
done
art_args=()
if [ -n "${ARTWORK:-}" ] && [ -f "$ARTWORK" ]; then cp "$ARTWORK" "$out/${DISPLAY_NAME}-artwork.png"; art_args=(--artwork "$out/${DISPLAY_NAME}-artwork.png"); extras+=("$out/${DISPLAY_NAME}-artwork.png"); fi

python3 "$here/r4n_manifest.py" make \
  --product-id "$PRODUCT_ID" --display-name "$DISPLAY_NAME" --description "$DESCRIPTION" --category "$CATEGORY" \
  --version "$version" --repo "$GITHUB_REPOSITORY" --commit "$GITHUB_SHA" \
  --family "$FAMILY" --installer "$setup" --uninstall-key "$UNINSTALL_KEY" \
  --bundle-name "$BUNDLE_NAME" --bundle-zip "$zip" --portable "$zip" "${art_args[@]}" \
  --out "$out/r4n-manifest.json"

prerelease=()
[[ "$version" == *-* ]] && prerelease=(--prerelease)
notes="${NOTES_FILE:-}"
if [ -z "$notes" ] || [ ! -f "$notes" ]; then
  notes="$out/notes.md"
  printf '%s\n' "$DISPLAY_NAME $version for Windows (VST3, 64-bit), built from \`$GITHUB_SHA\`." "" \
    "- **${DISPLAY_NAME}-${version}-Windows-x64-Setup.exe**: close your DAW, run it, then rescan plug-ins. Windows may say *Windows protected your PC*: click *More info* > *Run anyway* (the installer is not code-signed)." \
    "- **${DISPLAY_NAME}-${version}-VST3-Windows-x64.zip**: portable; copy ${BUNDLE_NAME} into C:\\Program Files\\Common Files\\VST3." \
    "- **r4n-manifest.json**: file list and SHA-256 digests used by the R4N Launcher to install, verify and repair this exact build." > "$notes"
fi

gh release create "$tag" --verify-tag --draft "${prerelease[@]}" --title "$DISPLAY_NAME $version" --notes-file "$notes" \
  "$setup" "$zip" "$out/r4n-manifest.json" "${extras[@]}"

# compare what GitHub stores with what was built, before anyone can download it
check=$(mktemp -d)
gh release download "$tag" --dir "$check"
for f in "$setup" "$zip" "$out/r4n-manifest.json" "${extras[@]}"; do
  a=$(sha256sum "$f" | cut -d' ' -f1); b=$(sha256sum "$check/$(basename "$f")" | cut -d' ' -f1)
  [ "$a" = "$b" ] || { echo "::error::uploaded $(basename "$f") differs from the built file; the release stays a draft"; exit 1; }
  echo "verified $(basename "$f") $a"
done
gh release edit "$tag" --draft=false
echo "published $tag"
