package app.xemu.xemu;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.Date;
import java.util.List;

/**
 * Pure-Java bootstrap & crash-diagnostics activity.
 *
 * Never loads libxemu.so in this process. Launches XemuActivity in a separate
 * :emu process so that if native startup or Vulkan crashes, Android returns
 * directly here and we can display the exact ApplicationExitInfo / tombstone /
 * logcat trace with one-tap Copy & Share.
 */
public class LauncherActivity extends Activity {
    private static final int REQ_EMU = 2001;
    private boolean launchedOnce = false;
    private long lastLaunchTimeMs = 0;

    private TextView statusView;
    private TextView logView;
    private String currentReport = "";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.parseColor("#121212"));
        root.setPadding(32, 48, 32, 32);

        TextView title = new TextView(this);
        title.setText("xemu for Android");
        title.setTextColor(Color.parseColor("#4CAF50"));
        title.setTextSize(20f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        statusView = new TextView(this);
        statusView.setTextColor(Color.WHITE);
        statusView.setTextSize(13f);
        statusView.setPadding(0, 12, 0, 16);
        root.addView(statusView);

        LinearLayout btnRow = new LinearLayout(this);
        btnRow.setOrientation(LinearLayout.HORIZONTAL);

        Button launchBtn = new Button(this);
        launchBtn.setText("Launch xemu");
        launchBtn.setOnClickListener(v -> startEmulator());
        btnRow.addView(launchBtn);

        Button copyBtn = new Button(this);
        copyBtn.setText("Copy & Share Log");
        copyBtn.setOnClickListener(v -> copyAndShareReport());
        btnRow.addView(copyBtn);

        Button refreshBtn = new Button(this);
        refreshBtn.setText("Refresh");
        refreshBtn.setOnClickListener(v -> refreshReport("Refreshed diagnostics."));
        btnRow.addView(refreshBtn);

        root.addView(btnRow);

        ScrollView scroll = new ScrollView(this);
        LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f);
        sp.setMargins(0, 16, 0, 0);

        logView = new TextView(this);
        logView.setTextColor(Color.parseColor("#E0E0E0"));
        logView.setTextSize(11f);
        logView.setTypeface(Typeface.MONOSPACE);
        logView.setTextIsSelectable(true);
        scroll.addView(logView);
        root.addView(scroll, sp);

        setContentView(root);

        if (savedInstanceState == null && !hasRecentCrash()) {
            startEmulator();
        } else {
            refreshReport("Previous crash detected — tap 'Copy & Share Log' to send diagnostics.");
        }
    }

    private void startEmulator() {
        File crashFile = new File(getLogDir(), "xemu-crash.log");
        if (crashFile.exists()) {
            //noinspection ResultOfMethodCallIgnored
            crashFile.delete();
        }
        launchedOnce = true;
        lastLaunchTimeMs = System.currentTimeMillis();
        statusView.setText("Launching xemu (:emu)...");
        Intent intent = new Intent(this, XemuActivity.class);
        startActivity(intent);
        finish();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQ_EMU) {
            refreshReport("xemu exited or crashed (resultCode=" + resultCode
                    + "). Tap 'Copy & Share Log' to send the error.");
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (launchedOnce) {
            refreshReport("Returned from xemu — diagnostics captured below.");
        }
    }

    private boolean hasRecentCrash() {
        File dir = getLogDir();
        File crashFile = new File(dir, "xemu-crash.log");
        if (crashFile.exists() && crashFile.length() > 0) {
            return true;
        }
        try {
            ActivityManager am = (ActivityManager) getSystemService(Context.ACTIVITY_SERVICE);
            if (am != null) {
                List<ApplicationExitInfo> exits =
                        am.getHistoricalProcessExitReasons(getPackageName(), 0, 5);
                for (ApplicationExitInfo info : exits) {
                    int r = info.getReason();
                    if (r == ApplicationExitInfo.REASON_CRASH
                            || r == ApplicationExitInfo.REASON_CRASH_NATIVE
                            || r == ApplicationExitInfo.REASON_ANR) {
                        return true;
                    }
                }
            }
        } catch (Throwable ignored) {
        }
        return false;
    }

    private File getLogDir() {
        File dir = getExternalFilesDir(null);
        return dir != null ? dir : getFilesDir();
    }

    private String readTail(File f, int maxBytes) {
        if (!f.exists() || f.length() == 0) {
            return "";
        }
        try (FileInputStream in = new FileInputStream(f)) {
            long len = f.length();
            if (len > maxBytes) {
                //noinspection ResultOfMethodCallIgnored
                in.skip(len - maxBytes);
            }
            byte[] data = new byte[(int) Math.min(len, maxBytes)];
            int n = in.read(data);
            return n > 0 ? new String(data, 0, n, StandardCharsets.UTF_8) : "";
        } catch (Exception e) {
            return "(error reading " + f.getName() + ": " + e.getMessage() + ")";
        }
    }

    private static String reasonToString(int reason) {
        switch (reason) {
            case ApplicationExitInfo.REASON_CRASH: return "REASON_CRASH (Java)";
            case ApplicationExitInfo.REASON_CRASH_NATIVE: return "REASON_CRASH_NATIVE (Signal/Tombstone)";
            case ApplicationExitInfo.REASON_ANR: return "REASON_ANR";
            case ApplicationExitInfo.REASON_EXIT_SELF: return "REASON_EXIT_SELF";
            case ApplicationExitInfo.REASON_SIGNALED: return "REASON_SIGNALED";
            case ApplicationExitInfo.REASON_LOW_MEMORY: return "REASON_LOW_MEMORY";
            case ApplicationExitInfo.REASON_USER_REQUESTED: return "REASON_USER_REQUESTED";
            default: return "REASON_" + reason;
        }
    }

    private void refreshReport(String statusMsg) {
        statusView.setText(statusMsg);
        StringBuilder sb = new StringBuilder();
        sb.append("=== xemu Android Crash & Boot Diagnostics ===\n");
        sb.append("Device: ").append(Build.MANUFACTURER).append(" ").append(Build.MODEL).append("\n");
        sb.append("Android: ").append(Build.VERSION.RELEASE)
                .append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
        sb.append("ABIs: ").append(String.join(", ", Build.SUPPORTED_ABIS)).append("\n\n");

        sb.append("=== Android Process Exit History (ApplicationExitInfo) ===\n");
        try {
            ActivityManager am = (ActivityManager) getSystemService(Context.ACTIVITY_SERVICE);
            if (am != null) {
                List<ApplicationExitInfo> exits =
                        am.getHistoricalProcessExitReasons(getPackageName(), 0, 5);
                if (exits.isEmpty()) {
                    sb.append("(no historical exits recorded yet)\n");
                }
                for (ApplicationExitInfo info : exits) {
                    sb.append("- Process: ").append(info.getProcessName())
                            .append(" | Time: ").append(new Date(info.getTimestamp()))
                            .append("\n  Reason: ").append(reasonToString(info.getReason()))
                            .append(" | Status: ").append(info.getStatus())
                            .append("\n  Description: ").append(info.getDescription())
                            .append("\n");
                    try (InputStream trace = info.getTraceInputStream()) {
                        if (trace != null) {
                            sb.append("  --- Trace / Tombstone (first 8KB) ---\n");
                            byte[] buf = new byte[8192];
                            int n = trace.read(buf);
                            if (n > 0) {
                                sb.append(new String(buf, 0, n, StandardCharsets.UTF_8)).append("\n");
                            }
                        }
                    } catch (Throwable t) {
                        sb.append("  (trace read error: ").append(t.getMessage()).append(")\n");
                    }
                }
            }
        } catch (Throwable t) {
            sb.append("(ApplicationExitInfo error: ").append(t.getMessage()).append(")\n");
        }
        sb.append("\n");

        File crashFile = new File(getLogDir(), "xemu-crash.log");
        if (crashFile.exists()) {
            sb.append("=== xemu-crash.log ===\n");
            sb.append(readTail(crashFile, 16384)).append("\n\n");
        }

        File lastLog = new File(getLogDir(), "xemu-last.log");
        if (lastLog.exists()) {
            sb.append("=== xemu-last.log ===\n");
            sb.append(readTail(lastLog, 16384)).append("\n\n");
        }

        sb.append("=== logcat ===\n");
        try {
            Process p = new ProcessBuilder("logcat", "-d", "-t", "120").start();
            try (BufferedReader br = new BufferedReader(
                    new InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                while ((line = br.readLine()) != null) {
                    sb.append(line).append('\n');
                }
            }
        } catch (Exception e) {
            sb.append("(logcat error: ").append(e.getMessage()).append(")\n");
        }

        currentReport = sb.toString();
        logView.setText(currentReport);
    }

    private void copyAndShareReport() {
        if (currentReport.isEmpty()) {
            refreshReport("Collected diagnostics.");
        }
        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (cm != null) {
            cm.setPrimaryClip(ClipData.newPlainText("xemu-crash-report", currentReport));
            Toast.makeText(this, "Diagnostics copied to clipboard", Toast.LENGTH_SHORT).show();
        }
        Intent share = new Intent(Intent.ACTION_SEND);
        share.setType("text/plain");
        share.putExtra(Intent.EXTRA_SUBJECT, "xemu Android Crash Report");
        share.putExtra(Intent.EXTRA_TEXT, currentReport);
        startActivity(Intent.createChooser(share, "Share xemu Crash Report"));
    }
}
