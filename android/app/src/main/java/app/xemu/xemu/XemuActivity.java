package app.xemu.xemu;

import android.app.Activity;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.TextView;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

/**
 * Main Android Activity for xemu.
 *
 * Extends SDL3's SDLActivity, loads libxemu.so, bridges Android SAF
 * (ACTION_OPEN_DOCUMENT) file picking into xemu's ImGui file dialogs, and
 * hosts a toggleable virtual Xbox touch gamepad overlay that automatically
 * hides when a physical Bluetooth/USB controller is attached.
 */
public class XemuActivity extends SDLActivity {
    private static final String TAG = "XemuActivity";
    private static final int REQ_OPEN_DOCUMENT = 1001;
    private static final long SMALL_FILE_COPY_THRESHOLD_BYTES = 16L * 1024L * 1024L;

    private final List<ParcelFileDescriptor> openSafFds = new ArrayList<>();
    private final Handler uiHandler = new Handler(Looper.getMainLooper());
    private TouchGamepadOverlay touchOverlay;
    private TextView toggleButton;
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
        return getContext().getApplicationInfo().nativeLibraryDir + "/libxemu.so";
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
        super.onCreate(savedInstanceState);

        File extFiles = getExternalFilesDir(null);
        if (extFiles != null && !extFiles.exists()) {
            //noinspection ResultOfMethodCallIgnored
            extFiles.mkdirs();
        }

        setupTouchGamepadOverlay();
        scheduleControllerPoll();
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

    private void setupTouchGamepadOverlay() {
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

        toggleButton = new TextView(this);
        toggleButton.setText("PAD");
        toggleButton.setTextSize(11f);
        toggleButton.setTextColor(0xCCFFFFFF);
        toggleButton.setBackgroundColor(0x55000000);
        toggleButton.setPadding(18, 8, 18, 8);
        toggleButton.setOnClickListener(v -> {
            userForcedOverlay = true;
            overlayEnabled = !overlayEnabled;
            touchOverlay.setVisibility(overlayEnabled ? View.VISIBLE : View.GONE);
        });

        FrameLayout.LayoutParams btnParams = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.END);
        btnParams.setMargins(0, 16, 16, 0);
        content.addView(toggleButton, btnParams);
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

    /**
     * Called from native code (ui/xemu-os-utils-android.c) via JNI when the
     * user clicks a file picker in xemu's ImGui settings or Load Disc menu.
     */
    public void openDocumentPicker() {
        runOnUiThread(() -> {
            Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            intent.setType("*/*");
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                    | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            startActivityForResult(intent, REQ_OPEN_DOCUMENT);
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
        super.onActivityResult(requestCode, resultCode, data);
    }

    /**
     * Resolves an Android SAF content:// URI to a POSIX path usable by QEMU:
     * - Small files (BIOS/MCPX/EEPROM, <= 16 MB) are copied into app-private
     *   external storage so they persist cleanly across restarts.
     * - Large files (.xiso / .qcow2) are opened via ParcelFileDescriptor and
     *   exposed as /proc/self/fd/<fd> with zero-copy access.
     */
    private String resolveSafUriToPosixPath(Uri uri) {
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
