#!/bin/bash
# Writes what a release attaches for Android (#1087, ADR-033): the AAR published to a Maven directory, zipped, and its SHA-256.
#   AndroidReleaseAssets.sh <output directory>
# Builds the AAR as RunAndroidConsumer.sh does (same needs: ANDROID_HOME, JAVA_HOME, Gradle 9, CMake, Ninja, network for the first
# configure) and leaves webfront-android-<version>-maven.zip and its .sha256 in the output directory. Nothing is uploaded here.
set -euo pipefail
out=${1:?usage: AndroidReleaseAssets.sh <output directory>}
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
gradle=${GRADLE:-gradle}
work=$(mktemp -d)
mkdir -p "$out"
out=$(cd "$out" && pwd)

source "$here/AndroidAar.sh"
publish_aar "$repo" "$work"

zip_name="webfront-android-$version-maven.zip"
(cd "$work/maven" && zip -qr "$out/$zip_name" .)
(cd "$out" && sha256sum "$zip_name" > "$zip_name.sha256")
echo "release assets: $out/$zip_name"
rm -rf "$work"
