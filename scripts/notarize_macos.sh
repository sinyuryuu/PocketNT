#!/usr/bin/env bash
# Has Apple's notary look at what pack_macos.sh made with SIGN_AS, so that a Mac opens it without a warning. The answer is attached to the
# app. The account is in the environment: APPLE_ID,
# APPLE_SPECIFIC_PASSWORD (of this one use, from account.apple.com) and APPLE_TEAM_ID. Nothing of it is printed or kept.
set -euo pipefail
cd "$(dirname "$0")/.."
version=$(sed -nE 's/.*versionName="([^"]*)".*/\1/p' app/AndroidManifest.xml)
app=build/PocketNT.app zip=build/PocketNT-$version-macos-arm64.zip
: "${APPLE_ID:?}" "${APPLE_SPECIFIC_PASSWORD:?}" "${APPLE_TEAM_ID:?}"
[[ $(codesign -d --verbose=2 "$app" 2>&1) == *"Authority=Developer ID Application"* ]] || { echo "$app is not signed with a Developer ID: SIGN_AS=... scripts/pack_macos.sh" >&2; exit 1; }
answer=$(mktemp)
trap 'rm -f "$answer"' EXIT
xcrun notarytool submit "$zip" --apple-id "$APPLE_ID" --password "$APPLE_SPECIFIC_PASSWORD" --team-id "$APPLE_TEAM_ID" --wait --timeout 30m --output-format json > "$answer"
id=$(plutil -extract id raw "$answer") status=$(plutil -extract status raw "$answer")
echo "[notary] $status ($id)"
if [ "$status" != Accepted ]; then
    xcrun notarytool log "$id" --apple-id "$APPLE_ID" --password "$APPLE_SPECIFIC_PASSWORD" --team-id "$APPLE_TEAM_ID" >&2
    exit 1
fi
xcrun stapler staple -q "$app"
xcrun stapler validate -q "$app"
rm "$zip"
ditto -c -k --norsrc --noextattr --keepParent "$app" "$zip"
spctl --assess --type execute --verbose "$app"
echo "[notary] $app, $zip"
