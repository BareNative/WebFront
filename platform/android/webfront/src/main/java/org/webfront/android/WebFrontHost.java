// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-19
//
// WebFront — platform/android
// Role: The version of the Android host, which must be the version of the headers the application compiles (ADR-033, point 7)
// Thread: worker-safe | Alloc: unrestricted
// LLM: host code stays an adapter (ADR-033 point 2): no message decoding, no policy; the version is generated from the headers by build.gradle.kts

package org.webfront.android;

/** The Android host of WebFront. Its version is that of the headers packaged with it. */
public final class WebFrontHost {
    private WebFrontHost() {}

    /** The version of this host: the one `webfront::version` has in the headers it was packaged with. */
    public static final String VERSION = BuildConfig.WEBFRONT_VERSION;

    /**
     * Refuses headers of another version than this host's, naming both, before any message is exchanged.
     *
     * @param headersVersion `webfront::version` of the headers the application's native library was compiled with
     * @throws IllegalStateException when the two differ
     */
    public static void requireHeaders(String headersVersion) {
        if (!VERSION.equals(headersVersion)) {
            throw new IllegalStateException("WebFront host " + VERSION + " cannot work with the headers of WebFront " + headersVersion
                + ": use the same version of the AAR and of the headers");
        }
    }
}
