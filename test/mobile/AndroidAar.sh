# Sourced by the scripts that build an Android application from the AAR of WebFront (RunAndroidConsumer.sh, RunAndroidDirectView.sh).
#   publish_aar <repository root> <work directory>
# Installs the repository from a host build, writes the content of the AAR from it, publishes the AAR to <work>/maven and sets $version and
# $aar. Needs what RunAndroidConsumer.sh lists (ANDROID_HOME, JAVA_HOME, Gradle 9, CMake, Ninja, network for the first configure).
publish_aar() {
    local repo=$1 work=$2
    # 1. The installation, made by a host build of the repository, and the content of the AAR written from it.
    cmake -S "$repo" -B "$work/host" -G Ninja -DCMAKE_BUILD_TYPE=Release -DWEBFRONT_EMBED_CEF=OFF -DWEBFRONT_BUILD_EXAMPLES=OFF >/dev/null
    cmake --install "$work/host" --prefix "$work/prefix" --component WebFront >/dev/null
    cmake -DWEBFRONT_PREFIX="$work/prefix" -DWEBFRONT_ANDROID_PACKAGE_DIR="$work/package" -P "$repo/cmake/packaging/android/WebFrontAndroidPackage.cmake"
    version=$(sed -n 's/.*version *= *"\([^"]*\)".*/\1/p' "$work/package/include/webfront/WebFront.hpp" | head -1)

    # 2. The AAR, published to a Maven directory.
    (cd "$repo/platform/android" && ${gradle:-gradle} -PwebfrontPackage="$work/package" -PwebfrontRepository="$work/maven" :webfront:publish)
    aar="$work/maven/org/webfront/webfront/$version/webfront-$version.aar"
    [ -f "$aar" ] || { echo "the AAR was not published: $aar"; return 1; }
    # Headers only: no compiled library may be in the package (ADR-033).
    if unzip -l "$aar" | grep -E '\.(so|a)$'; then echo "the AAR holds a compiled library"; return 1; fi
}
