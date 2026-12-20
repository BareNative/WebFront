// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-19
//
// WebFront — tests/mobile
// Role: The Android consumer: checks that the host of the AAR and the headers its native library was compiled with are one release
// Thread: ui-loop | Alloc: unrestricted
// LLM: its result file is read by RunAndroidConsumer.sh; the refusal of other headers is the test of ADR-033 point 7
package org.webfront.consumer;

import android.app.Activity;
import android.os.Bundle;

import org.webfront.android.WebFrontHost;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;

public final class MainActivity extends Activity {
    static {
        System.loadLibrary("consumer");
    }

    private static native String headersVersion();

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        final String headers = headersVersion();
        String result;
        try {
            WebFrontHost.requireHeaders(headers);
            // Headers of another release are refused, and the refusal names both versions.
            try {
                WebFrontHost.requireHeaders("0.0.0");
                result = "failure: headers of another version were accepted";
            } catch (IllegalStateException refused) {
                result = refused.getMessage().contains(WebFrontHost.VERSION) && refused.getMessage().contains("0.0.0")
                    ? "consumer=" + headers : "failure: the refusal does not name both versions";
            }
        } catch (IllegalStateException mismatch) {
            result = "failure: " + mismatch.getMessage();
        }
        try (FileOutputStream out = new FileOutputStream(new File(getFilesDir(), "consumer.txt"))) {
            out.write(result.getBytes(StandardCharsets.UTF_8));
        } catch (java.io.IOException failure) {
            throw new IllegalStateException(failure);
        }
        finish();
    }
}
