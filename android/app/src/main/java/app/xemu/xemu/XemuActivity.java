package app.xemu.xemu;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.libsdl.app.SDLActivity;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.PrintWriter;
import java.io.StringWriter;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/**
 * Main Android Activity for xemu.
 *
 * Extends SDL3's SDLActivity, loads libxemu.so (resolving uncompressed
 * 16KB-aligned libs directly from the APK), bridges Android SAF file/folder
 * picking and All Files Access, hosts a toggleable virtual Xbox touch gamepad
 * overlay, and provides a built-in crash & log viewer with Copy/Share support.
 */
public class XemuActivity extends SDLActivity {
    private static final String TAG = "XemuActivity";
    private static final int REQ_OPEN_DOCUMENT = 1001;
    private static final int REQ_OPEN_DOCUMENT_TREE = 1002;
    private static final long SMALL_FILE_COPY_THRESHOLD_BYTES = 16L * 1024L * 1024L;
    private static final Uri DOWNLOADS_INITIAL_URI = Uri.parse(
            "content://com.android.externalstorage.documents/document/primary%3ADownload");

    private final List<ParcelFileDescriptor> openSafFds = new ArrayList<>();
    private final Handler uiHandler = new Handler(Looper.getMainLooper());
    private TouchGamepadOverlay touchOverlay;
    private boolean userForcedOverlay = false;
    private boolean overlayEnabled = true;

    public static native void nativeOnFilePicked(String path);
    public static native void nativeSetTouchGamepadState(
            int buttons, int lx, int ly, int rx, int ry, int lt, int rt);
    public static native boolean nativeHasPhysicalController();

    @Override
    protected String[] getLibraries() {
        return new String[] {
            "c++_shared",
            "xemu"
        };
    }

    @Override
    protected String getMainSharedObject() {
        // Use basename only so Android's linker namespace resolves libxemu.so
        // directly from the APK when extractNativeLibs="false" (16KB alignment).
        return "libxemu.so";
    }

    @Override
    protected String[] getArguments() {
        File extFiles = getExternalFilesDir(null);
        if (extFiles != null) {
            File configFile = new File(extFiles, "xemu.toml");
            return new String[] { "-config_path", configFile.getAbsolutePath() };
        }
        return new String[0];
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        installJavaCrashHandler();
        super.onCreate(savedInstanceState);
        getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        try {
            getWindow().setSustainedPerformanceMode(true);
        } catch (Exception ignored) {
        }

        File extFiles = getExternalFilesDir(null);
        if (extFiles != null && !extFiles.exists()) {
            //noinspection ResultOfMethodCallIgnored
            extFiles.mkdirs();
        }

        setupOverlays();
        scheduleControllerPoll();
        checkPreviousCrashLog();
        checkStoragePermission();
    }

    @Override
    protected void onDestroy() {
        uiHandler.removeCallbacksAndMessages(null);
        for (ParcelFileDescriptor pfd : openSafFds) {
            try {
                pfd.close();
            } catch (IOException ignored) {
            }
        }
        openSafFds.clear();
        super.onDestroy();
    }

    private File getLogDir() {
        File dir = getExternalFilesDir(null);
        return dir != null ? dir : getFilesDir();
    }

    private void installJavaCrashHandler() {
        Thread.UncaughtExceptionHandler prev = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((thread, throwable) -> {
            try {
                StringWriter sw = new StringWriter();
                throwable.printStackTrace(new PrintWriter(sw));
                String report = "Java Uncaught Exception on thread " + thread.getName() + ":\n"
                        + sw.toString();
                File crashFile = new File(getLogDir(), "xemu-crash.log");
                try (FileOutputStream out = new FileOutputStream(crashFile)) {
                    out.write(report.getBytes(StandardCharsets.UTF_8));
                }
            } catch (Exception ignored) {
            }
            if (prev != null) {
                prev.uncaughtException(thread, throwable);
            }
        });
    }

    private void checkPreviousCrashLog() {
        File crashFile = new File(getLogDir(), "xemu-crash.log");
        if (crashFile.exists() && crashFile.length() > 0) {
            uiHandler.postDelayed(() -> showLogDialog(true), 400);
        }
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

    private String collectDiagnosticsReport() {
        StringBuilder sb = new StringBuilder();
        sb.append("=== xemu Android Diagnostics ===\n");
        sb.append("Device: ").append(Build.MANUFACTURER).append(" ").append(Build.MODEL).append("\n");
        sb.append("Android: ").append(Build.VERSION.RELEASE)
                .append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
        sb.append("ABIs: ").append(String.join(", ", Build.SUPPORTED_ABIS)).append("\n\n");

        File crashFile = new File(getLogDir(), "xemu-crash.log");
        if (crashFile.exists()) {
            sb.append("=== Previous Crash (xemu-crash.log) ===\n");
            sb.append(readTail(crashFile, 16384)).append("\n\n");
        }

        File prevLog = new File(getLogDir(), "xemu-prev.log");
        if (prevLog.exists()) {
            sb.append("=== Crashed/Previous Run Log (xemu-prev.log) ===\n");
            sb.append(readTail(prevLog, 24576)).append("\n\n");
        }

        File lastLog = new File(getLogDir(), "xemu-last.log");
        if (lastLog.exists()) {
            sb.append("=== Current Run Log (xemu-last.log) ===\n");
            sb.append(readTail(lastLog, 24576)).append("\n\n");
        }

        sb.append("=== Recent logcat (pid) ===\n");
        try {
            Process p = new ProcessBuilder("logcat", "-d", "-t", "120",
                    "xemu:V", "xemu-vk:V", "SDL:V", "XemuActivity:V",
                    "AndroidRuntime:E", "DEBUG:V", "*:W").start();
            try (BufferedReader br = new BufferedReader(
                    new InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                while ((line = br.readLine()) != null) {
                    sb.append(line).append('\n');
                }
            }
        } catch (Exception e) {
            sb.append("(logcat unavailable: ").append(e.getMessage()).append(")\n");
        }

        return sb.toString();
    }

    private void showLogDialog(boolean fromCrash) {
        String report = collectDiagnosticsReport();

        TextView tv = new TextView(this);
        tv.setText(report);
        tv.setTextSize(11f);
        tv.setTextIsSelectable(true);
        tv.setPadding(24, 16, 24, 16);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(tv);

        new AlertDialog.Builder(this)
                .setTitle(fromCrash ? "xemu Crash Report" : "xemu Logs")
                .setView(scroll)
                .setPositiveButton("Copy & Share", (d, w) -> {
                    ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
                    if (cm != null) {
                        cm.setPrimaryClip(ClipData.newPlainText("xemu-log", report));
                        Toast.makeText(this, "Log copied to clipboard", Toast.LENGTH_SHORT).show();
                    }
                    Intent share = new Intent(Intent.ACTION_SEND);
                    share.setType("text/plain");
                    share.putExtra(Intent.EXTRA_SUBJECT, "xemu Android Log");
                    share.putExtra(Intent.EXTRA_TEXT, report);
                    startActivity(Intent.createChooser(share, "Share xemu Log"));
                })
                .setNeutralButton("Clear Crash", (d, w) -> {
                    File crashFile = new File(getLogDir(), "xemu-crash.log");
                    if (crashFile.exists()) {
                        //noinspection ResultOfMethodCallIgnored
                        crashFile.delete();
                    }
                })
                .setNegativeButton("Close", null)
                .show();
    }

    private void setupOverlays() {
        ViewGroup content = findViewById(android.R.id.content);
        if (content == null) {
            return;
        }

        touchOverlay = new TouchGamepadOverlay(this,
                (buttons, lx, ly, rx, ry, lt, rt) ->
                        nativeSetTouchGamepadState(buttons, lx, ly, rx, ry, lt, rt));
        FrameLayout.LayoutParams overlayParams = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT);
        content.addView(touchOverlay, overlayParams);

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);

        TextView logBtn = new TextView(this);
        logBtn.setText("LOG");
        logBtn.setTextSize(11f);
        logBtn.setTextColor(0xCCFFFFFF);
        logBtn.setBackgroundColor(0x55000000);
        logBtn.setPadding(18, 8, 18, 8);
        logBtn.setOnClickListener(v -> showLogDialog(false));
        bar.addView(logBtn);

        TextView padBtn = new TextView(this);
        padBtn.setText("PAD");
        padBtn.setTextSize(11f);
        padBtn.setTextColor(0xCCFFFFFF);
        padBtn.setBackgroundColor(0x55000000);
        padBtn.setPadding(18, 8, 18, 8);
        LinearLayout.LayoutParams padLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        padLp.setMargins(10, 0, 0, 0);
        padBtn.setOnClickListener(v -> {
            userForcedOverlay = true;
            overlayEnabled = !overlayEnabled;
            touchOverlay.setVisibility(overlayEnabled ? View.VISIBLE : View.GONE);
        });
        bar.addView(padBtn, padLp);

        TextView filesBtn = new TextView(this);
        filesBtn.setText("FILES");
        filesBtn.setTextSize(11f);
        filesBtn.setTextColor(0xCCFFFFFF);
        filesBtn.setBackgroundColor(0x55000000);
        filesBtn.setPadding(18, 8, 18, 8);
        LinearLayout.LayoutParams filesLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        filesLp.setMargins(10, 0, 0, 0);
        filesBtn.setOnClickListener(v -> {
            if (Environment.isExternalStorageManager()) {
                Toast.makeText(this,
                        "All files access granted (Download folder ready)",
                        Toast.LENGTH_SHORT).show();
            } else {
                openAllFilesAccessSettings();
            }
        });
        bar.addView(filesBtn, filesLp);

        FrameLayout.LayoutParams barParams = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.END);
        barParams.setMargins(0, 16, 16, 0);
        content.addView(bar, barParams);
    }

    private void scheduleControllerPoll() {
        uiHandler.postDelayed(new Runnable() {
            @Override
            public void run() {
                if (!isFinishing() && touchOverlay != null && !userForcedOverlay) {
                    try {
                        boolean hasPhysical = nativeHasPhysicalController();
                        overlayEnabled = !hasPhysical;
                        touchOverlay.setVisibility(overlayEnabled ? View.VISIBLE : View.GONE);
                    } catch (UnsatisfiedLinkError ignored) {
                    }
                }
                if (!isFinishing()) {
                    uiHandler.postDelayed(this, 1500);
                }
            }
        }, 1500);
    }

    private void checkStoragePermission() {
        if (!Environment.isExternalStorageManager()) {
            uiHandler.postDelayed(() -> {
                if (isFinishing() || Environment.isExternalStorageManager()) {
                    return;
                }
                new AlertDialog.Builder(this)
                        .setTitle("Allow Access to Game & Download Files")
                        .setMessage("To pick Xbox games (.xiso), BIOS, and game directories directly from your Download folder and save their paths in xemu, grant \"All files access\" for xemu.")
                        .setPositiveButton("Grant Access", (d, w) -> openAllFilesAccessSettings())
                        .setNegativeButton("Later", null)
                        .show();
            }, 900);
        }
    }

    private void openAllFilesAccessSettings() {
        try {
            Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
            intent.setData(Uri.parse("package:" + getPackageName()));
            startActivity(intent);
        } catch (Exception e) {
            Intent intent = new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION);
            startActivity(intent);
        }
    }

    /**
     * Called from native code (ui/xemu-os-utils-android.c) via JNI when the
     * user clicks a file picker in xemu's ImGui settings or Load Disc menu.
     */
    public void openDocumentPicker() {
        runOnUiThread(() -> {
            Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            intent.setType("*/*");
            intent.putExtra(DocumentsContract.EXTRA_INITIAL_URI, DOWNLOADS_INITIAL_URI);
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                    | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            startActivityForResult(intent, REQ_OPEN_DOCUMENT);
        });
    }

    /**
     * Called from native code (ui/xemu-os-utils-android.c) via JNI when the
     * user clicks a folder picker (e.g. Game Directory) in xemu's ImGui settings.
     */
    public void openFolderPicker() {
        runOnUiThread(() -> {
            if (!Environment.isExternalStorageManager()) {
                Toast.makeText(this,
                        "Tip: Tap FILES to grant All Files Access so xemu can read your chosen folder",
                        Toast.LENGTH_LONG).show();
            }
            Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            intent.putExtra(DocumentsContract.EXTRA_INITIAL_URI, DOWNLOADS_INITIAL_URI);
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                    | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            startActivityForResult(intent, REQ_OPEN_DOCUMENT_TREE);
        });
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode == REQ_OPEN_DOCUMENT) {
            String resolvedPath = "";
            if (resultCode == Activity.RESULT_OK && data != null && data.getData() != null) {
                Uri uri = data.getData();
                try {
                    getContentResolver().takePersistableUriPermission(
                            uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                } catch (SecurityException ignored) {
                }
                resolvedPath = resolveSafUriToPosixPath(uri);
            }
            nativeOnFilePicked(resolvedPath);
            return;
        }
        if (requestCode == REQ_OPEN_DOCUMENT_TREE) {
            String resolvedPath = "";
            if (resultCode == Activity.RESULT_OK && data != null && data.getData() != null) {
                Uri uri = data.getData();
                try {
                    getContentResolver().takePersistableUriPermission(
                            uri, Intent.FLAG_GRANT_READ_URI_PERMISSION
                                    | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
                } catch (SecurityException ignored) {
                }
                resolvedPath = resolveExternalStorageUriToPosixPath(uri, true);
                if (resolvedPath == null || resolvedPath.isEmpty()) {
                    File dl = Environment.getExternalStoragePublicDirectory(
                            Environment.DIRECTORY_DOWNLOADS);
                    resolvedPath = dl != null ? dl.getAbsolutePath() : "";
                }
            }
            nativeOnFilePicked(resolvedPath);
            return;
        }
        super.onActivityResult(requestCode, resultCode, data);
    }

    private String resolveExternalStorageUriToPosixPath(Uri uri, boolean isTree) {
        try {
            String authority = uri.getAuthority();
            if ("com.android.externalstorage.documents".equals(authority)) {
                String docId = isTree
                        ? DocumentsContract.getTreeDocumentId(uri)
                        : DocumentsContract.getDocumentId(uri);
                if (docId != null) {
                    int colon = docId.indexOf(':');
                    String volume = colon >= 0 ? docId.substring(0, colon) : docId;
                    String relPath = colon >= 0 ? docId.substring(colon + 1) : "";
                    String baseDir;
                    if ("primary".equalsIgnoreCase(volume)) {
                        baseDir = Environment.getExternalStorageDirectory().getAbsolutePath();
                    } else {
                        baseDir = "/storage/" + volume;
                    }
                    File target = relPath.isEmpty() ? new File(baseDir) : new File(baseDir, relPath);
                    if (isTree || (Environment.isExternalStorageManager() && target.exists() && target.canRead())) {
                        return target.getAbsolutePath();
                    }
                }
            } else if (!isTree && "com.android.providers.downloads.documents".equals(authority)) {
                String docId = DocumentsContract.getDocumentId(uri);
                if (docId != null && docId.startsWith("raw:")) {
                    File target = new File(docId.substring(4));
                    if (Environment.isExternalStorageManager() && target.exists() && target.canRead()) {
                        return target.getAbsolutePath();
                    }
                }
            }
        } catch (Exception e) {
            Log.w(TAG, "Could not resolve external storage URI directly: " + uri, e);
        }
        return null;
    }

    private File findFileByNameAndSize(File dir, String name, long expectedSize, int maxDepth) {
        if (dir == null || !dir.isDirectory() || maxDepth < 0) {
            return null;
        }
        File direct = new File(dir, name);
        if (direct.isFile() && direct.canRead()
                && (expectedSize <= 0 || direct.length() == expectedSize)) {
            return direct;
        }
        if (maxDepth == 0) {
            return null;
        }
        File[] children = dir.listFiles();
        if (children == null) {
            return null;
        }
        for (File child : children) {
            if (child.isDirectory() && !child.getName().startsWith(".")) {
                File found = findFileByNameAndSize(child, name, expectedSize, maxDepth - 1);
                if (found != null) {
                    return found;
                }
            }
        }
        return null;
    }

    private String resolveSafUriToPosixPath(Uri uri) {
        // Prefer real persistent POSIX path (e.g. /storage/emulated/0/Download/...)
        // when All Files Access is granted so paths survive app restarts in xemu.toml.
        String directPath = resolveExternalStorageUriToPosixPath(uri, false);
        if (directPath != null && !directPath.isEmpty()) {
            Log.i(TAG, "Resolved external URI " + uri + " -> " + directPath);
            Toast.makeText(this, "Selected: " + directPath, Toast.LENGTH_SHORT).show();
            return directPath;
        }

        String displayName = "picked_file.bin";
        long fileSize = -1;

        try (Cursor cursor = getContentResolver().query(
                uri, new String[] { OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE },
                null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                int nameIdx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                int sizeIdx = cursor.getColumnIndex(OpenableColumns.SIZE);
                if (nameIdx >= 0 && cursor.getString(nameIdx) != null) {
                    displayName = cursor.getString(nameIdx);
                }
                if (sizeIdx >= 0 && !cursor.isNull(sizeIdx)) {
                    fileSize = cursor.getLong(sizeIdx);
                }
            }
        } catch (Exception e) {
            Log.w(TAG, "Failed to query SAF metadata", e);
        }

        // Android 16 Downloads/Recents returns msf: URIs; locate the real file
        // under Download/ or external storage by exact name + size when All Files Access is granted.
        if (Environment.isExternalStorageManager()
                && displayName != null && !displayName.isEmpty()
                && !"picked_file.bin".equals(displayName)) {
            File dlDir = Environment.getExternalStoragePublicDirectory(
                    Environment.DIRECTORY_DOWNLOADS);
            File found = findFileByNameAndSize(dlDir, displayName, fileSize, 3);
            if (found == null) {
                found = findFileByNameAndSize(
                        Environment.getExternalStorageDirectory(), displayName, fileSize, 2);
            }
            if (found != null) {
                String path = found.getAbsolutePath();
                Log.i(TAG, "Resolved msf/SAF URI " + uri + " -> " + path);
                Toast.makeText(this, "Selected: " + path, Toast.LENGTH_SHORT).show();
                return path;
            }
        }

        if (fileSize > 0 && fileSize <= SMALL_FILE_COPY_THRESHOLD_BYTES) {
            File extFiles = getExternalFilesDir(null);
            if (extFiles != null) {
                File outDir = new File(extFiles, "imported");
                //noinspection ResultOfMethodCallIgnored
                outDir.mkdirs();
                File outFile = new File(outDir, displayName);
                try (ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r");
                     FileInputStream in = new FileInputStream(pfd.getFileDescriptor());
                     FileOutputStream out = new FileOutputStream(outFile)) {
                    byte[] buf = new byte[65536];
                    int n;
                    while ((n = in.read(buf)) > 0) {
                        out.write(buf, 0, n);
                    }
                    return outFile.getAbsolutePath();
                } catch (Exception e) {
                    Log.e(TAG, "Failed to copy small SAF file", e);
                }
            }
        }

        try {
            ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "rw");
            if (pfd == null) {
                pfd = getContentResolver().openFileDescriptor(uri, "r");
            }
            if (pfd != null) {
                openSafFds.add(pfd);
                return "/proc/self/fd/" + pfd.getFd();
            }
        } catch (Exception e) {
            try {
                ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r");
                if (pfd != null) {
                    openSafFds.add(pfd);
                    return "/proc/self/fd/" + pfd.getFd();
                }
            } catch (Exception e2) {
                Log.e(TAG, "Failed to open SAF file descriptor", e2);
            }
        }
        return "";
    }
}
