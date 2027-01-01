# Toolchain of the Linux desktop CI job (GCC 16, WebKitGTK, lcov, Xvfb, weston, GNOME Shell), prebuilt so that a job downloads one image from
# ghcr.io instead of dozens of packages from an Ubuntu mirror. BuildAndTest.yml tags it with the hash of this file:
# changing the file (for example to refresh the packages) is what rebuilds it. CMake is not part of it: the
# setup-cmake action installs an exact, checksummed release.
FROM ubuntu:26.04@sha256:c098726dd9b9733f3e885f8de0ef375206a311b0a317eadc40d347b1115fb944

LABEL org.opencontainers.image.source="https://github.com/ambroise-leclerc/WebFront"
LABEL org.opencontainers.image.description="WebFront CI: GCC 16, WebKitGTK 6, OpenSSL, lcov, Xvfb, weston and GNOME Shell on Ubuntu 26.04"

ENV DEBIAN_FRONTEND=noninteractive

# sudo: the composite actions of the repository call it, as they do on a hosted runner. build-essential: the CTest
# fixtures configure sub-projects with CMake's default generator and compiler, which a hosted runner also provides.
# weston: the headless Wayland compositor of the WebKitGTKWayland-* tests.
# libssl-dev: the signature verification of the updater tests (OpenSSL libcrypto).
# file: CPackDeb needs it to list the dependencies of the package ApplicationPackageConfiguration builds.
# libjson-xs-perl: a recommendation of lcov, which falls back to a pure-Perl parser about eight times slower without it.
# libjpeg-dev: the JPEG frames of the image stream and vision examples (docs/IMAGE_STREAMS.md).
# libva-dev: the headers of the optional VA-API video encoder (docs/VIDEO.md).
# libvulkan-dev, mesa-vulkan-drivers: the engine of the native rendering example, on lavapipe (the runners have no GPU).
# gnome-shell, dbus-daemon, libglib2.0-bin (gdbus): the headless GNOME Shell of the WebKitGTKSurfaceShell-* tests, the
# compositor that makes real Wayland input events. at-spi2-core: the accessibility bus those tests read the page from.
RUN apt-get update \
    && apt-get install -y --no-install-recommends -o Acquire::Retries=3 \
        ca-certificates curl git sudo tar xz-utils build-essential \
        ninja-build pkg-config python3 \
        gcc-16 g++-16 libwebkitgtk-6.0-dev libssl-dev lcov libjson-xs-perl libva-dev libjpeg-dev \
        xvfb xauth weston time file libvulkan-dev mesa-vulkan-drivers \
        gnome-shell dbus-daemon libglib2.0-bin at-spi2-core \
    && rm -rf /var/lib/apt/lists/*

# The workspace is mounted from the host runner and owned by another user: let git (and the tests that call it) read it.
RUN git config --system --add safe.directory '*'

ENV CC=gcc-16 CXX=g++-16
