#!/bin/bash
# Builds Syndicate for Mac (Mac/build/Syndicate.app) on an Apple Silicon Mac.
# Needs Apple's Command Line Tools once: xcode-select --install
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
out="$here/build"
app="$out/Syndicate.app"
sdk="$(xcrun --sdk macosx --show-sdk-path)"

if [ "$(uname -m)" != "arm64" ]; then
    echo "Warning: this Mac is not Apple Silicon. The app builds, but Fortnite's iOS builds only run on M1 or later." >&2
fi

rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"

echo "1/4 syndicate-patch (prepares the IPA's executable)"
xcrun clang -std=c11 -O2 -Wall -arch arm64 -mmacosx-version-min=12.0 \
    -o "$app/Contents/Resources/syndicate-patch" "$here/Tools/syndicate-patch.c"

echo "2/4 SyndicateRedirect.dylib (goes into the game: PC redirect, keyboard + mouse controller)"
# Built for macOS with only frameworks shared with Mac Catalyst (Foundation, GameController); the installer marks it
# Mac Catalyst together with the game.
xcrun clang -fobjc-arc -O2 -Wall -arch arm64 -mmacosx-version-min=12.0 -isysroot "$sdk" \
    -dynamiclib -install_name "@executable_path/Frameworks/SyndicateRedirect.dylib" \
    -framework Foundation -framework GameController \
    -o "$app/Contents/Resources/SyndicateRedirect.dylib" "$here/SyndicateRedirect/SyndicateRedirect.m"

echo "3/4 Syndicate (the app)"
xcrun swiftc -O -swift-version 5 -parse-as-library -target arm64-apple-macos12.0 -sdk "$sdk" \
    -o "$app/Contents/MacOS/Syndicate" "$here"/SyndicateMac/Sources/*.swift

cp "$here/SyndicateMac/Info.plist" "$app/Contents/Info.plist"

echo "4/4 signing for this Mac"
codesign --force --sign - --timestamp=none "$app/Contents/Resources/syndicate-patch"
codesign --force --sign - --timestamp=none "$app/Contents/Resources/SyndicateRedirect.dylib"
codesign --force --sign - --timestamp=none "$app"

echo
echo "Done: $app"
echo "Drag it into Applications (or double-click it here)."
