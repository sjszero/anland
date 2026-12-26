package com.anland.consumer;

import android.content.Context;
import android.content.SharedPreferences;
import android.util.Log;
import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;

/** One opt-in helper per app process, not per window or Surface. */
final class PrismHelper {
    static final String ENABLED = "prism_cdsp_v75";
    private static final String TAG = "AnlandPRISM";
    private static final ScheduledExecutorService control = Executors.newSingleThreadScheduledExecutor();
    private static Process helper; // Owned by control.
    private static volatile String message = "";

    static String status() { return message; }

    static void sync(Context context, SharedPreferences prefs) {
        final boolean enable = prefs.getBoolean(ENABLED, false)
                && prefs.getBoolean(SettingsActivity.KEY_USE_ROOT, true);
        final String binary = context.getApplicationInfo().nativeLibraryDir + "/libprismd.so";
        control.execute(() -> {
            if (!enable) {
                if (helper != null) stop(helper);
                message = "";
                return;
            }
            if (helper != null && helper.isAlive()) return;
            try {
                // Never interpolate paths, flags or commands from a window Intent.
                Process p = new ProcessBuilder("su", "-c", "exec " + SuCommand.shellQuote(binary))
                        .redirectErrorStream(true).start();
                helper = p;
                message = "CDSP …";
                new Thread(() -> monitor(p), TAG).start();
                control.schedule(() -> {
                    if (helper == p && message.equals("CDSP …")) {
                        stop(p);
                        message = "CDSP: timeout";
                    }
                }, 20, TimeUnit.SECONDS);
            } catch (IOException e) {
                message = e.toString();
                Log.e(TAG, "Start failed", e);
            }
        });
    }

    private static void monitor(Process p) {
        try (BufferedReader in = new BufferedReader(new InputStreamReader(p.getInputStream()))) {
            String line;
            while ((line = in.readLine()) != null) {
                Log.i(TAG, line);
                if (line.startsWith("prismd: CDSP-V75 ready ") || line.startsWith("prismd: CDSP-V75 flow ")) {
                    final String report = line;
                    control.execute(() -> { if (helper == p) message = report; });
                }
            }
            int rc = p.waitFor();
            control.execute(() -> {
                if (helper == p) {
                    message = "CDSP: rc=" + rc + " (logcat -s " + TAG + ")";
                    helper = null;
                }
            });
        } catch (IOException | InterruptedException e) {
            Log.w(TAG, "Monitor failed", e);
            control.execute(() -> { if (helper == p) { stop(p); message = e.toString(); } });
        }
    }

    private static void stop(Process p) {
        helper = null;
        try {
            p.getOutputStream().close(); // EOF stops only our helper, including on app death.
            if (!p.waitFor(500, TimeUnit.MILLISECONDS)) p.destroy();
        } catch (IOException | InterruptedException e) {
            p.destroy();
        }
    }

    private PrismHelper() {}
}
