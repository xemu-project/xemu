package app.xemu.xemu;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Insets;
import android.graphics.Paint;
import android.util.SparseIntArray;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;

import java.util.ArrayList;
import java.util.List;

/**
 * Lightweight multi-touch virtual Xbox gamepad overlay.
 *
 * Includes D-Pad, dual analog sticks (Left + Right), A/B/X/Y, Black/White,
 * LT/RT, L3/R3, Back/Menu(Guide)/Start, and respects Android 16/17 display
 * cutout & system-bar safe-area insets. Unconsumed touches pass through to
 * xemu's ImGui HUD/menu.
 */
public class TouchGamepadOverlay extends View {
    public interface Listener {
        void onStateChanged(int buttons, int lx, int ly, int rx, int ry, int lt, int rt);
    }

    // Matches enum controller_state_buttons_mask in ui/xemu-input.h
    private static final int BTN_A          = 1 << 0;
    private static final int BTN_B          = 1 << 1;
    private static final int BTN_X          = 1 << 2;
    private static final int BTN_Y          = 1 << 3;
    private static final int BTN_DPAD_LEFT  = 1 << 4;
    private static final int BTN_DPAD_UP    = 1 << 5;
    private static final int BTN_DPAD_RIGHT = 1 << 6;
    private static final int BTN_DPAD_DOWN  = 1 << 7;
    private static final int BTN_BACK       = 1 << 8;
    private static final int BTN_START      = 1 << 9;
    private static final int BTN_WHITE      = 1 << 10;
    private static final int BTN_BLACK      = 1 << 11;
    private static final int BTN_LSTICK     = 1 << 12;
    private static final int BTN_RSTICK     = 1 << 13;
    private static final int BTN_GUIDE      = 1 << 14;

    private static final int SPECIAL_LT = -1;
    private static final int SPECIAL_RT = -2;

    private static class TouchButton {
        final String label;
        final int mask;
        final int color;
        float cx, cy, r;
        boolean pressed;

        TouchButton(String label, int mask, int color) {
            this.label = label;
            this.mask = mask;
            this.color = color;
        }

        boolean hit(float x, float y) {
            float dx = x - cx;
            float dy = y - cy;
            return (dx * dx + dy * dy) <= (r * r * 1.25f);
        }
    }

    private final Listener listener;
    private final List<TouchButton> buttons = new ArrayList<>();
    private final SparseIntArray pointerToButton = new SparseIntArray();

    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    private int safeLeft, safeTop, safeRight, safeBottom;

    private float lStickCx, lStickCy, rStickCx, rStickCy, stickRadius;
    private float lStickX, lStickY, rStickX, rStickY;
    private int lStickPointerId = -1;
    private int rStickPointerId = -1;

    private int lastButtons;
    private int lastLx, lastLy, lastRx, lastRy, lastLt, lastRt;

    public TouchGamepadOverlay(Context context, Listener listener) {
        super(context);
        this.listener = listener;

        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeWidth(3f);
        strokePaint.setColor(0x99FFFFFF);

        textPaint.setColor(0xEEFFFFFF);
        textPaint.setTextAlign(Paint.Align.CENTER);

        buttons.add(new TouchButton("A", BTN_A, 0x6622AA22));
        buttons.add(new TouchButton("B", BTN_B, 0x66CC2222));
        buttons.add(new TouchButton("X", BTN_X, 0x662266CC));
        buttons.add(new TouchButton("Y", BTN_Y, 0x66CCAA22));

        buttons.add(new TouchButton("◀", BTN_DPAD_LEFT, 0x55444444));
        buttons.add(new TouchButton("▲", BTN_DPAD_UP, 0x55444444));
        buttons.add(new TouchButton("▶", BTN_DPAD_RIGHT, 0x55444444));
        buttons.add(new TouchButton("▼", BTN_DPAD_DOWN, 0x55444444));

        buttons.add(new TouchButton("LT", SPECIAL_LT, 0x55333333));
        buttons.add(new TouchButton("RT", SPECIAL_RT, 0x55333333));
        buttons.add(new TouchButton("W", BTN_WHITE, 0x55AAAAAA));
        buttons.add(new TouchButton("BK", BTN_BLACK, 0x77111111));

        buttons.add(new TouchButton("BACK", BTN_BACK, 0x55444444));
        buttons.add(new TouchButton("MENU", BTN_GUIDE, 0x66107C10));
        buttons.add(new TouchButton("START", BTN_START, 0x55444444));
        buttons.add(new TouchButton("L3", BTN_LSTICK, 0x55333333));
        buttons.add(new TouchButton("R3", BTN_RSTICK, 0x55333333));

        setOnApplyWindowInsetsListener((v, insets) -> {
            Insets safe = insets.getInsets(
                    WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            safeLeft = safe.left;
            safeTop = safe.top;
            safeRight = safe.right;
            safeBottom = safe.bottom;
            layoutControls(getWidth(), getHeight());
            invalidate();
            return insets;
        });
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        layoutControls(w, h);
    }

    private void layoutControls(int w, int h) {
        if (w <= 0 || h <= 0) {
            return;
        }
        float left = safeLeft;
        float top = safeTop;
        float right = w - safeRight;
        float bottom = h - safeBottom;
        float availW = right - left;
        float availH = bottom - top;
        float unit = Math.min(availW, availH);
        float br = unit * 0.064f;
        textPaint.setTextSize(br * 0.62f);

        // Right cluster: A/B/X/Y (upper-right) + Right Analog Stick (lower-right)
        float faceX = right - br * 2.6f;
        float faceY = bottom - br * 5.0f;
        float spread = br * 1.4f;
        setBtn(0, faceX, faceY + spread, br);          // A
        setBtn(1, faceX + spread, faceY, br);          // B
        setBtn(2, faceX - spread, faceY, br);          // X
        setBtn(3, faceX, faceY - spread, br);          // Y

        rStickCx = right - br * 3.8f;
        rStickCy = bottom - br * 2.0f;
        stickRadius = br * 1.38f;
        rStickX = rStickCx;
        rStickY = rStickCy;

        // Left cluster: D-Pad (upper-left) + Left Analog Stick (lower-left)
        float dx = left + br * 2.5f;
        float dy = bottom - br * 5.0f;
        float ds = br * 1.12f;
        setBtn(4, dx - ds, dy, br * 0.84f);            // Left
        setBtn(5, dx, dy - ds, br * 0.84f);            // Up
        setBtn(6, dx + ds, dy, br * 0.84f);            // Right
        setBtn(7, dx, dy + ds, br * 0.84f);            // Down

        lStickCx = left + br * 3.6f;
        lStickCy = bottom - br * 2.0f;
        lStickX = lStickCx;
        lStickY = lStickCy;

        // Top row: LT, L3 on left; Black, White, R3, RT on right
        float topY = top + br * 1.45f;
        setBtn(8, left + br * 1.5f, topY, br * 0.92f);         // LT
        setBtn(15, left + br * 3.5f, topY, br * 0.72f);        // L3
        setBtn(9, right - br * 1.5f, topY, br * 0.92f);        // RT
        setBtn(16, right - br * 3.5f, topY, br * 0.72f);       // R3
        setBtn(10, right - br * 5.3f, topY, br * 0.76f);       // White
        setBtn(11, right - br * 7.0f, topY, br * 0.76f);       // Black

        // Center bottom: Back / Menu (Guide) / Start
        float centerX = left + availW * 0.5f;
        float cy = bottom - br * 1.0f;
        setBtn(12, centerX - br * 2.1f, cy, br * 0.70f);
        setBtn(13, centerX, cy, br * 0.76f);
        setBtn(14, centerX + br * 2.1f, cy, br * 0.70f);
    }

    private void setBtn(int index, float cx, float cy, float r) {
        TouchButton b = buttons.get(index);
        b.cx = cx;
        b.cy = cy;
        b.r = r;
    }

    private void drawStick(Canvas canvas, float cx, float cy, float kx, float ky, boolean active) {
        fillPaint.setColor(0x44333333);
        canvas.drawCircle(cx, cy, stickRadius, fillPaint);
        canvas.drawCircle(cx, cy, stickRadius, strokePaint);
        fillPaint.setColor(active ? 0xAAFFFFFF : 0x77CCCCCC);
        canvas.drawCircle(kx, ky, stickRadius * 0.42f, fillPaint);
    }

    @Override
    protected void onDraw(Canvas canvas) {
        drawStick(canvas, lStickCx, lStickCy, lStickX, lStickY, lStickPointerId >= 0);
        drawStick(canvas, rStickCx, rStickCy, rStickX, rStickY, rStickPointerId >= 0);

        float textOffset = (textPaint.descent() + textPaint.ascent()) * 0.5f;
        for (TouchButton b : buttons) {
            fillPaint.setColor(b.pressed ? 0xAAFFFFFF : b.color);
            canvas.drawCircle(b.cx, b.cy, b.r, fillPaint);
            canvas.drawCircle(b.cx, b.cy, b.r, strokePaint);
            canvas.drawText(b.label, b.cx, b.cy - textOffset, textPaint);
        }
    }

    private boolean hitStick(float x, float y, float cx, float cy) {
        float dx = x - cx;
        float dy = y - cy;
        return (dx * dx + dy * dy) <= (stickRadius * stickRadius * 1.3f);
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        int idx = event.getActionIndex();
        int pid = event.getPointerId(idx);
        boolean consumed = false;

        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                float x = event.getX(idx);
                float y = event.getY(idx);
                if (lStickPointerId < 0 && hitStick(x, y, lStickCx, lStickCy)) {
                    lStickPointerId = pid;
                    updateLeftStick(x, y);
                    consumed = true;
                } else if (rStickPointerId < 0 && hitStick(x, y, rStickCx, rStickCy)) {
                    rStickPointerId = pid;
                    updateRightStick(x, y);
                    consumed = true;
                } else {
                    for (int i = 0; i < buttons.size(); i++) {
                        if (buttons.get(i).hit(x, y)) {
                            pointerToButton.put(pid, i);
                            consumed = true;
                            break;
                        }
                    }
                }
                break;
            }
            case MotionEvent.ACTION_MOVE: {
                for (int i = 0; i < event.getPointerCount(); i++) {
                    int p = event.getPointerId(i);
                    if (p == lStickPointerId) {
                        updateLeftStick(event.getX(i), event.getY(i));
                        consumed = true;
                    } else if (p == rStickPointerId) {
                        updateRightStick(event.getX(i), event.getY(i));
                        consumed = true;
                    } else if (pointerToButton.indexOfKey(p) >= 0) {
                        consumed = true;
                    }
                }
                break;
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_CANCEL: {
                if (pid == lStickPointerId) {
                    lStickPointerId = -1;
                    lStickX = lStickCx;
                    lStickY = lStickCy;
                    consumed = true;
                }
                if (pid == rStickPointerId) {
                    rStickPointerId = -1;
                    rStickX = rStickCx;
                    rStickY = rStickCy;
                    consumed = true;
                }
                if (pointerToButton.indexOfKey(pid) >= 0) {
                    pointerToButton.delete(pid);
                    consumed = true;
                }
                if (action == MotionEvent.ACTION_CANCEL) {
                    lStickPointerId = -1;
                    lStickX = lStickCx;
                    lStickY = lStickCy;
                    rStickPointerId = -1;
                    rStickX = rStickCx;
                    rStickY = rStickCy;
                    pointerToButton.clear();
                }
                break;
            }
        }

        if (consumed) {
            dispatchState();
            invalidate();
        }
        return consumed;
    }

    private void updateLeftStick(float x, float y) {
        float dx = x - lStickCx;
        float dy = y - lStickCy;
        float dist = (float) Math.hypot(dx, dy);
        if (dist > stickRadius && dist > 0f) {
            dx = dx / dist * stickRadius;
            dy = dy / dist * stickRadius;
        }
        lStickX = lStickCx + dx;
        lStickY = lStickCy + dy;
    }

    private void updateRightStick(float x, float y) {
        float dx = x - rStickCx;
        float dy = y - rStickCy;
        float dist = (float) Math.hypot(dx, dy);
        if (dist > stickRadius && dist > 0f) {
            dx = dx / dist * stickRadius;
            dy = dy / dist * stickRadius;
        }
        rStickX = rStickCx + dx;
        rStickY = rStickCy + dy;
    }

    private void dispatchState() {
        for (TouchButton b : buttons) {
            b.pressed = false;
        }
        int mask = 0;
        int lt = 0;
        int rt = 0;
        for (int i = 0; i < pointerToButton.size(); i++) {
            TouchButton b = buttons.get(pointerToButton.valueAt(i));
            b.pressed = true;
            if (b.mask == SPECIAL_LT) {
                lt = 32767;
            } else if (b.mask == SPECIAL_RT) {
                rt = 32767;
            } else {
                mask |= b.mask;
            }
        }
        int lx = stickRadius > 0 ? Math.round(((lStickX - lStickCx) / stickRadius) * 32767f) : 0;
        int ly = stickRadius > 0 ? Math.round(-((lStickY - lStickCy) / stickRadius) * 32767f) : 0;
        int rx = stickRadius > 0 ? Math.round(((rStickX - rStickCx) / stickRadius) * 32767f) : 0;
        int ry = stickRadius > 0 ? Math.round(-((rStickY - rStickCy) / stickRadius) * 32767f) : 0;

        if (mask != lastButtons || lx != lastLx || ly != lastLy ||
                rx != lastRx || ry != lastRy || lt != lastLt || rt != lastRt) {
            lastButtons = mask;
            lastLx = lx;
            lastLy = ly;
            lastRx = rx;
            lastRy = ry;
            lastLt = lt;
            lastRt = rt;
            if (listener != null) {
                listener.onStateChanged(mask, lx, ly, rx, ry, lt, rt);
            }
        }
    }
}
