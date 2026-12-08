#!/bin/bash
# Builds the engine plugins and copies them into the Unity project:
#   iOS:     source files into Assets/Plugins/iOS (Xcode compiles them with the app)
#   macOS:   BBStarchessPlugin.bundle (universal, Release) into Assets/Plugins
#   Android: release .aar (optimized) into Assets/Plugins/Android
# Usage: tools/build_plugins.sh [ios|mac|android]...   (no argument = all three)
set -euo pipefail

ENGINE="$(cd "$(dirname "$0")/.." && pwd)/src"
UNITY="$HOME/Documents/Development/Unity/Starchess/Assets/Plugins"
MAC_PROJECT="$HOME/Documents/Development/Products/Starchess/BBStarchessPlugin"
ANDROID_PROJECT="$HOME/Documents/Development/AndroidStudioProjects/AndroidStarchessPlugin"
ANDROID_JDK="/Applications/Tools/Android Studio.app/Contents/jbr/Contents/Home"
SOURCES="bbstarchess.cpp constants.h Int343_64.h utils.h tests.h"

ios() {
    for f in $SOURCES; do cp "$ENGINE/$f" "$UNITY/iOS/$f"; done
    echo "iOS: source copied to $UNITY/iOS"
}

mac() {
    for f in $SOURCES; do cp "$ENGINE/$f" "$MAC_PROJECT/$f"; done
    (cd "$MAC_PROJECT" && xcodebuild -configuration Release clean build \
        CODE_SIGN_IDENTITY="" CODE_SIGNING_REQUIRED=NO -quiet)
    rsync -a --delete "$MAC_PROJECT/build/Release/BBStarchessPlugin.bundle/" "$UNITY/BBStarchessPlugin.bundle/"
    echo "macOS: $(lipo -archs "$UNITY/BBStarchessPlugin.bundle/Contents/MacOS/BBStarchessPlugin") bundle copied"
}

android() {
    # The Android project builds one file: the engine with its headers inlined
    local out="$ANDROID_PROJECT/androidstarchessplugin/src/main/cpp/androidstarchessplugin.cpp"
    awk -v dir="$ENGINE" '
        /^#include "/ { split($0, p, "\""); while ((getline line < (dir "/" p[2])) > 0) print line; close(dir "/" p[2]); next }
        { print }' "$ENGINE/bbstarchess.cpp" > "$out"
    (cd "$ANDROID_PROJECT" && JAVA_HOME="$ANDROID_JDK" ./gradlew -q :androidstarchessplugin:assembleRelease)
    cp "$ANDROID_PROJECT/androidstarchessplugin/build/outputs/aar/androidstarchessplugin-release.aar" "$UNITY/Android/"
    echo "Android: release .aar copied"
}

targets="${*:-ios mac android}"
for t in $targets; do
    case "$t" in ios|mac|android) "$t" ;; *) echo "Unknown target: $t"; exit 1 ;; esac
done
