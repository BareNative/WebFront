// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-28
//
// WebFront — platform/android
// Role: The body of an intercepted answer, whatever the engine does with the Range of the request.
// Thread: thread-safe | Alloc: zero-hot-path
// LLM: one request thread reads each instance; the application's server has already applied the range, the engine applies it again

package org.webfront.android;

import java.io.ByteArrayInputStream;

/**
 * The engine takes the body of an intercepted request for the whole resource: it reads its size from {@link #available()}, refuses a
 * range that starts past it, and skips to the first byte asked. The application's server answered the range already, or decided not to
 * (416, an {@code If-Range} that no longer holds): this stream has the size the engine expects, and the bytes skipped before the
 * first read are none of the body's. The size is an int for the engine: past 2 GiB a range is refused and the length of a HEAD answer is
 * not the resource's.
 */
final class InterceptedBody extends ByteArrayInputStream {
    private long before;  // what the engine is to skip, and is not in the body
    private int announced;

    /** @param range the {@code Range} of the request, or null; @param length the length that a {@code HEAD} answer gives, or -1 */
    InterceptedBody(byte[] body, String range, int length) {
        super(body);
        announced = length >= 0 ? length : body.length;
        final String asked = range == null ? "" : range.replace(" ", "").toLowerCase(java.util.Locale.ROOT);
        if (length >= 0 || !asked.startsWith("bytes=") || asked.indexOf(',') >= 0) {
            return;  // the engine applies a single range only
        }
        final int dash = asked.indexOf('-');
        try {
            if (dash == 6) {
                announced = (int) Math.min(body.length, Long.parseLong(asked.substring(7)));  // the last bytes: nothing to skip
            } else if (dash > 6) {
                before = Long.parseLong(asked.substring(6, dash));
                announced = (int) Math.min(Integer.MAX_VALUE, before + Math.max(1, body.length));
            }
        } catch (NumberFormatException malformed) {
            // Not a range for the engine either.
        }
    }

    @Override
    public synchronized int available() {
        return announced;
    }

    @Override
    public synchronized long skip(long count) {
        final long none = Math.min(before, Math.max(0, count));
        before -= none;
        return none > 0 ? none : super.skip(count);
    }

    @Override
    public synchronized int read(byte[] to, int offset, int count) {
        before = 0;
        return super.read(to, offset, count);
    }
}
