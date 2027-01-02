package com.pocketnt.app;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Presentation;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.Point;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.drawable.ColorDrawable;
import android.hardware.display.DisplayManager;
import android.hardware.input.InputManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.view.Display;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.PointerIcon;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/**
 * Projects the Windows desktop onto an external display via a {@link Presentation} hosted on
 * {@link SessionService}'s window context (so it stays alive when the phone screen turns off or
 * {@link MainActivity} goes to the background).
 *
 * <p>Supports:
 * <ul>
 *   <li>Auto-projecting when an external display is connected (preference, default OFF).</li>
 *   <li>Manual toggling between the external display and the phone screen.</li>
 *   <li>Zero-latency cursor and IME composing overlay synchronized with the phone's touchpad.</li>
 *   <li>Direct USB/Bluetooth keyboard and mouse input on the external display window itself,
 *       keeping input functional even when the phone screen is turned off.</li>
 * </ul>
 */
final class ExternalOutput {
    static final String PREF_EXTERNAL_AUTO = "external_auto";
    static final String PREF_EXTERNAL_FILL = "external_fill";
    private static final int MAX_DIM = 3840;
    private static final int MIN_W = 320, MIN_H = 240;
    private static final int AUTO_RETRIES = 6, AUTO_RETRY_MS = 500;

    interface Listener {
        void onExternalChanged(boolean active, String displayName, int width, int height);
    }

    private final Context app;
    private final Session session;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final DisplayManager displayManager;
    private boolean listening;

    private ExternalPresentation presentation;
    private ExternalDisplayView view;
    private int activeDisplayId = Display.INVALID_DISPLAY;
    private String activeDisplayName = "";
    private int pendingDisplayId = Display.INVALID_DISPLAY;
    private int retryDisplayId = Display.INVALID_DISPLAY;
    private int retriesLeft;
    private final Runnable retry = this::tryAgain;
    private int rawWidth, rawHeight;      // physical pixels of the external display
    private int targetWidth, targetHeight; // desktop pixels sent to kernel

    // Shared cursor & composing state drawn on the external display
    private float cursorX = -1, cursorY = -1;
    private boolean cursorKnown;
    private int cursorShape = 1;
    private final CursorArt cursorArt = new CursorArt();
    private int cursorButtons;
    private long clickPulseUntil;
    private Rect cursorClip;
    private final Rect caret = new Rect();
    private String composing = "";

    private Listener listener;

    private final DisplayManager.DisplayListener displayListener = new DisplayManager.DisplayListener() {
        @Override
        public void onDisplayAdded(int displayId) {
            if (displayId == Display.DEFAULT_DISPLAY) return;
            session.displaysChanged();
            if (!isAutoEnabled(app) || isActive() || !session.running()) return;
            Display d = displayManager.getDisplay(displayId);
            if (d == null || !d.isValid()) return;
            Log.i(Kernel.TAG, "external display added (auto): " + displayId + " (" + d.getName() + ")");
            projectByItself(d);
        }

        @Override
        public void onDisplayRemoved(int displayId) {
            session.displaysChanged();
            if (displayId == pendingDisplayId) pendingDisplayId = Display.INVALID_DISPLAY;
            if (displayId == retryDisplayId) stopRetrying();
            if (activeDisplayId != displayId) return;
            Log.i(Kernel.TAG, "external display removed: " + displayId);
            bringBack();
        }

        @Override
        public void onDisplayChanged(int displayId) {
            if (activeDisplayId != displayId) return;
            Display d = displayManager.getDisplay(displayId);
            if (d == null || !d.isValid()) {
                bringBack();
                return;
            }
            updateRawSizeFromDisplay(d);
            syncSize();
        }
    };

    ExternalOutput(Context app, Session session) {
        this.app = app.getApplicationContext();
        this.session = session;
        this.displayManager = this.app.getSystemService(DisplayManager.class);
    }

    void setListener(Listener l) {
        this.listener = l;
    }

    static boolean isAutoEnabled(Context ctx) {
        return ctx.getSharedPreferences("app", Context.MODE_PRIVATE).getBoolean(PREF_EXTERNAL_AUTO, false);
    }

    static void setAutoEnabled(Context ctx, boolean on) {
        ctx.getSharedPreferences("app", Context.MODE_PRIVATE).edit().putBoolean(PREF_EXTERNAL_AUTO, on).apply();
    }

    static boolean isFillEnabled(Context ctx) {
        return ctx.getSharedPreferences("app", Context.MODE_PRIVATE).getBoolean(PREF_EXTERNAL_FILL, false);
    }

    static void setFillEnabled(Context ctx, boolean on) {
        ctx.getSharedPreferences("app", Context.MODE_PRIVATE).edit().putBoolean(PREF_EXTERNAL_FILL, on).apply();
    }

    static Display[] externalDisplays(Context ctx) {
        DisplayManager dm = ctx.getSystemService(DisplayManager.class);
        if (dm == null) return new Display[0];
        List<Display> out = new ArrayList<>();
        for (Display d : dm.getDisplays()) {
            if (d != null && d.getDisplayId() != Display.DEFAULT_DISPLAY && d.isValid()) {
                out.add(d);
            }
        }
        return out.toArray(new Display[0]);
    }

    void startMonitoring() {
        if (listening || displayManager == null) return;
        displayManager.registerDisplayListener(displayListener, main);
        listening = true;
    }

    void stopMonitoring() {
        pendingDisplayId = Display.INVALID_DISPLAY;
        if (listening && displayManager != null) {
            displayManager.unregisterDisplayListener(displayListener);
            listening = false;
        }
        bringBack();
    }

    boolean isActive() {
        return presentation != null && activeDisplayId != Display.INVALID_DISPLAY;
    }

    String displayName() {
        return activeDisplayName;
    }

    int targetWidth() {
        return targetWidth;
    }

    int targetHeight() {
        return targetHeight;
    }

    int rawWidth() {
        return view != null && view.getWidth() > 0 ? view.getWidth() : rawWidth;
    }

    int rawHeight() {
        return view != null && view.getHeight() > 0 ? view.getHeight() : rawHeight;
    }

    /** If auto-output is enabled and an external display is connected, project onto the first one. */
    void checkAutoConnect() {
        if (!isAutoEnabled(app) || isActive() || !session.running()) return;
        Display[] displays = externalDisplays(app);
        if (displays.length > 0) projectByItself(displays[0]);
    }

    /**
     * Without somebody who could tap again. A display that has just been connected may refuse a presentation for a
     * moment (InvalidDisplayException), though it is valid and takes one a little later: seen with Samsung DeX.
     */
    private void projectByItself(Display display) {
        stopRetrying();
        retryDisplayId = display.getDisplayId();
        retriesLeft = AUTO_RETRIES;
        project(display);
    }

    private void tryAgain() {
        if (retryDisplayId == Display.INVALID_DISPLAY || isActive() || !session.running() || !isAutoEnabled(app)) return;
        Display d = displayManager.getDisplay(retryDisplayId);
        if (d != null && d.isValid()) project(d);
    }

    private void stopRetrying() {
        main.removeCallbacks(retry);
        retryDisplayId = Display.INVALID_DISPLAY;
        retriesLeft = 0;
    }

    /** Manual toggle: return to phone if active, or pick/project onto an external display. */
    void toggle(Activity activity) {
        stopRetrying();
        if (isActive()) {
            bringBack();
            return;
        }
        Display[] displays = externalDisplays(activity);
        if (displays.length == 0) {
            Toast.makeText(activity, R.string.external_none, Toast.LENGTH_SHORT).show();
            return;
        }
        if (displays.length == 1) {
            project(displays[0]);
            return;
        }
        String[] names = new String[displays.length];
        for (int i = 0; i < displays.length; i++) {
            Point sz = displayRealSize(displays[i]);
            names[i] = displays[i].getName() + " (" + sz.x + " \u00D7 " + sz.y + ")";
        }
        new AlertDialog.Builder(activity)
                .setTitle(R.string.external_pick)
                .setItems(names, (d, which) -> project(displays[which]))
                .setNegativeButton(R.string.cancel, null)
                .show();
    }

    /** Called by SessionService once the foreground service is ready to host presentation windows. */
    void onServiceReady(SessionService service) {
        if (pendingDisplayId == Display.INVALID_DISPLAY) {
            if (isActive()) service.setExternalActive(true, activeDisplayName);
            return;
        }
        int id = pendingDisplayId;
        pendingDisplayId = Display.INVALID_DISPLAY;
        if (!session.running() || displayManager == null) return;
        Display d = displayManager.getDisplay(id);
        if (d != null && d.isValid()) openPresentation(service, d);
    }

    void project(Display display) {
        if (display == null || !display.isValid() || display.getDisplayId() == Display.DEFAULT_DISPLAY) return;
        if (isActive() && activeDisplayId == display.getDisplayId()) return;
        SessionService svc = SessionService.instance();
        if (svc == null) {
            pendingDisplayId = display.getDisplayId();
            SessionService.start(app);
            return;
        }
        openPresentation(svc, display);
    }

    private void openPresentation(SessionService svc, Display display) {
        closePresentationOnly();
        Context windowCtx = svc.presentationContext(display);
        if (windowCtx == null) {
            Log.w(Kernel.TAG, "external: no presentation context for display " + display.getDisplayId());
            return;
        }
        updateRawSizeFromDisplay(display);
        ExternalPresentation p = null;
        try {
            p = new ExternalPresentation(windowCtx, display);
            p.show();
            stopRetrying();
            presentation = p;
            view = p.displayView;
            activeDisplayId = display.getDisplayId();
            activeDisplayName = display.getName() != null && !display.getName().isEmpty()
                    ? display.getName() : ("Display " + activeDisplayId);
            svc.setExternalActive(true, activeDisplayName);
            syncSettings();
            Link link = session.link();
            if (link != null && link.frame() != null && view != null) {
                view.show(link.frame(), null);
            }
            syncSize();
            notifyListener();
            Log.i(Kernel.TAG, "external output active on display " + activeDisplayId
                    + " (" + activeDisplayName + ") " + targetWidth + "x" + targetHeight);
        } catch (RuntimeException e) {
            Log.w(Kernel.TAG, "external: failed to show presentation on display " + display.getDisplayId(), e);
            // show() has started it before the window was refused, and dismiss() does nothing for one that is not shown.
            if (p != null && presentation != p) p.onStop();
            closePresentationOnly();
            if (e instanceof WindowManager.InvalidDisplayException && display.getDisplayId() == retryDisplayId && retriesLeft > 0) {
                retriesLeft--;
                main.postDelayed(retry, AUTO_RETRY_MS);
                return;
            }
            stopRetrying();
            Toast.makeText(app, R.string.external_failed, Toast.LENGTH_SHORT).show();
        }
    }

    void bringBack() {
        stopRetrying();
        pendingDisplayId = Display.INVALID_DISPLAY;
        boolean wasActive = isActive();
        closePresentationOnly();
        SessionService svc = SessionService.instance();
        if (svc != null) svc.setExternalActive(false, null);
        if (wasActive) {
            Log.i(Kernel.TAG, "external output returned to phone");
            if (listener == null) session.showDesktop(0, 0, 0);
            else notifyListener();
        }
    }

    private void closePresentationOnly() {
        ExternalPresentation p = presentation;
        presentation = null;
        view = null;
        activeDisplayId = Display.INVALID_DISPLAY;
        activeDisplayName = "";
        rawWidth = rawHeight = targetWidth = targetHeight = 0;
        if (p != null) {
            try {
                p.releaseKeys();
                p.dismiss();
            } catch (RuntimeException ignored) {
            }
        }
    }

    private void notifyListener() {
        Listener l = listener;
        if (l != null) l.onExternalChanged(isActive(), activeDisplayName, targetWidth, targetHeight);
    }

    @SuppressWarnings("deprecation")
    private static Point displayRealSize(Display d) {
        Point p = new Point();
        d.getRealSize(p);
        if (p.x <= 0 || p.y <= 0) {
            Display.Mode m = d.getMode();
            if (m != null) {
                p.x = m.getPhysicalWidth();
                p.y = m.getPhysicalHeight();
            }
        }
        return p;
    }

    private void updateRawSizeFromDisplay(Display d) {
        Point p = displayRealSize(d);
        if (p.x > 0 && p.y > 0) {
            rawWidth = p.x;
            rawHeight = p.y;
        }
    }

    /** What the display settings keep while this display is in use. One from before profiles existed is the fallback. */
    private static int saved(SharedPreferences prefs, String key, int fallback) {
        return prefs.getInt(PanelActivity.EXTERNAL_PROFILE + key, prefs.getInt(key, fallback));
    }

    /** Computes desktop resolution for the external display and sends it to the kernel. */
    void syncSize() {
        if (!isActive()) return;
        int w = view != null && view.getWidth() > 0 ? view.getWidth() : rawWidth;
        int h = view != null && view.getHeight() > 0 ? view.getHeight() : rawHeight;
        if (w <= 0 || h <= 0) return;

        SharedPreferences prefs = app.getSharedPreferences("app", Context.MODE_PRIVATE);
        int res = saved(prefs, PanelActivity.PREF_RES_SCALE, 100);
        int outW, outH;
        if (res == 0) {
            outW = Math.max(MIN_W, Math.min(MAX_DIM, saved(prefs, PanelActivity.PREF_RES_W, 1280)));
            outH = Math.max(MIN_H, Math.min(MAX_DIM, saved(prefs, PanelActivity.PREF_RES_H, 720)));
        } else {
            if (res != 25 && res != 35 && res != 50 && res != 75 && res != 100) res = 100;
            outW = Math.max(MIN_W, Math.min(MAX_DIM, Math.round(w * res / 100f)));
            outH = Math.max(MIN_H, Math.min(MAX_DIM, Math.round(h * res / 100f)));
            int shIdx = saved(prefs, MainActivity.PREF_SHAPE, 0);
            if (shIdx > 0 && shIdx < MainActivity.SHAPES.length) {
                int[] sh = PanelActivity.shaped(outW, outH, MainActivity.SHAPES[shIdx][0], MainActivity.SHAPES[shIdx][1]);
                outW = Math.max(MIN_W, Math.min(MAX_DIM, sh[0]));
                outH = Math.max(MIN_H, Math.min(MAX_DIM, sh[1]));
            }
        }
        boolean changed = outW != targetWidth || outH != targetHeight;
        targetWidth = outW;
        targetHeight = outH;
        session.showDesktop(outW, outH, 0);
        if (changed) notifyListener();
    }

    void syncSettings() {
        ExternalDisplayView v = view;
        if (v == null) return;
        SharedPreferences prefs = app.getSharedPreferences("app", Context.MODE_PRIVATE);
        v.setSmoothWhenZoomed(prefs.getBoolean(PanelActivity.PREF_SMOOTH_ZOOM, true));
        v.setPointerSize(prefs.getInt("pointer size", 100));
        v.setFillScreen(isFillEnabled(app));
    }

    // ---- Frame, cursor and IME updates ----

    /** On the link's thread. `changed` is null if anything may be new. */
    void onFrame(Bitmap frame, Rect changed) {
        ExternalDisplayView v = view;
        if (v != null) v.show(frame, changed);
    }

    void onCaret(Rect c) {
        main.post(() -> {
            caret.set(c);
            ExternalDisplayView v = view;
            if (v != null) v.invalidate();
        });
    }

    void onComposing(String text) {
        composing = text == null ? "" : text;
        ExternalDisplayView v = view;
        if (v != null) v.invalidate();
    }

    void onPointerShape(int shape) {
        main.post(() -> {
            cursorShape = shape;
            ExternalDisplayView v = view;
            if (v != null) v.pointerChanged();
        });
    }

    void onPointerPicture(Bitmap picture, int x, int y, int unit) {
        main.post(() -> {
            cursorArt.picture(picture, x, y, unit);
            ExternalDisplayView v = view;
            if (v != null) v.pointerChanged();
        });
    }

    void onCursorClip(Rect clip) {
        main.post(() -> {
            cursorClip = clip;
            clampCursor();
            ExternalDisplayView v = view;
            if (v != null) v.pointerChanged();
        });
    }

    /** Called from the host link thread when Windows reports cursor position. */
    void onHostCursor(int x, int y, int buttons) {
        main.post(() -> {
            if (x != 0 || y != 0) cursorKnown = true;
            if (SystemClock.uptimeMillis() - lastLocalMove < 120) return;
            cursorX = x;
            cursorY = y;
            cursorButtons = buttons;
            clampCursor();
            ExternalDisplayView v = view;
            if (v != null) v.pointerChanged();
        });
    }

    private long lastLocalMove;

    /** Called immediately on the main thread when the phone touchpad or captured mouse moves the cursor. */
    void updateLocalCursor(float x, float y, int buttons, long pulseUntil) {
        cursorX = x;
        cursorY = y;
        cursorKnown = true;
        cursorButtons = buttons;
        clickPulseUntil = pulseUntil;
        lastLocalMove = SystemClock.uptimeMillis();
        clampCursor();
        ExternalDisplayView v = view;
        if (v != null) v.pointerChanged();
    }

    private void clampCursor() {
        ExternalDisplayView v = view;
        Bitmap b = v != null ? v.shown : null;
        if (b == null || !cursorKnown) return;
        cursorX = Math.max(0, Math.min(b.getWidth() - 1, cursorX));
        cursorY = Math.max(0, Math.min(b.getHeight() - 1, cursorY));
        if (cursorClip != null && !cursorClip.isEmpty()) {
            cursorX = Math.max(cursorClip.left, Math.min(cursorClip.right - 1, cursorX));
            cursorY = Math.max(cursorClip.top, Math.min(cursorClip.bottom - 1, cursorY));
        }
    }

    // ---- Presentation & View on the external display ----

    private final class ExternalPresentation extends Presentation {
        ExternalDisplayView displayView;
        private final SharedPreferences.OnSharedPreferenceChangeListener captureSetting = (prefs, key) -> {
            if (MouseCapture.isSetting(key)) matchMouse();
        };
        private final InputManager.InputDeviceListener captureDevices = new InputManager.InputDeviceListener() {
            @Override public void onInputDeviceAdded(int id) { matchMouse(); }
            @Override public void onInputDeviceRemoved(int id) { matchMouse(); }
            @Override public void onInputDeviceChanged(int id) { matchMouse(); }
        };

        private void matchMouse() {
            MouseCapture.match(displayView, MouseCapture.wanted(app, true));
        }

        @Override
        protected void onStart() {
            super.onStart();
            app.getSharedPreferences("app", Context.MODE_PRIVATE).registerOnSharedPreferenceChangeListener(captureSetting);
            app.getSystemService(InputManager.class).registerInputDeviceListener(captureDevices, main);
            matchMouse();
        }

        @Override
        protected void onStop() {
            app.getSharedPreferences("app", Context.MODE_PRIVATE).unregisterOnSharedPreferenceChangeListener(captureSetting);
            app.getSystemService(InputManager.class).unregisterInputDeviceListener(captureDevices);
            MouseCapture.match(displayView, false);
            releaseKeys();
            super.onStop();
        }

        ExternalPresentation(Context outerContext, Display display) {
            super(outerContext, display);
        }

        @Override
        protected void onCreate(Bundle savedInstanceState) {
            super.onCreate(savedInstanceState);
            setCancelable(false);
            setCanceledOnTouchOutside(false);
            Window w = getWindow();
            if (w != null) {
                w.requestFeature(Window.FEATURE_NO_TITLE);
                w.setBackgroundDrawable(new ColorDrawable(Color.BLACK));
                w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                Older.wholeScreen(w);
                if (Build.VERSION.SDK_INT >= 37) {
                    WindowManager.LayoutParams at = w.getAttributes();
                    at.setKeyboardCaptureEnabled(true);
                    w.setAttributes(at);
                }
            }
            displayView = new ExternalDisplayView(getContext());
            FrameLayout all = new FrameLayout(getContext());
            all.addView(displayView.picture, new FrameLayout.LayoutParams(0, 0));
            all.addView(displayView, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            setContentView(all, new ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            if (w != null) {
                w.setLayout(WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT);
                Older.hideBars(w);
            }
            displayView.requestFocus();
        }

        @Override
        public void onWindowFocusChanged(boolean focused) {
            super.onWindowFocusChanged(focused);
            if (!focused) releaseKeys();
            matchMouse();
        }

        @Override
        public boolean dispatchGenericMotionEvent(MotionEvent e) {
            Gamepads pads = session.gamepads();
            return (pads != null && pads.motion(e)) || super.dispatchGenericMotionEvent(e);
        }

        @Override
        public boolean dispatchKeyEvent(KeyEvent e) {
            Gamepads pads = session.gamepads();
            if (pads != null && pads.key(e)) return true;
            if (displayView != null && PanelView.fromKeyboard(e) && !displayView.hasFocus()) {
                displayView.requestFocus();
            }
            return super.dispatchKeyEvent(e);
        }

        @Override
        public void onBackPressed() {
            // Do not dismiss the external display on Back or mouse right-click fallback.
        }

        void releaseKeys() {
            if (displayView != null) displayView.releaseKeys();
        }
    }

    /**
     * The desktop is in a surface below this view, which takes the input and draws what is on top. Only the part of a frame
     * that is new goes there, and on the link's thread. Drawn by the view, all of a frame went to the GPU whenever a part
     * of it was new: at 4K that took several frames of the display, in which the main thread could not move the pointer.
     */
    private final class ExternalDisplayView extends View implements SurfaceHolder.Callback {
        final SurfaceView picture;
        private final Object drawing = new Object();
        private int pictureW, pictureH;  // of the surface, 0 while there is none
        private boolean incomplete = true;  // the surface lacks more than what is new
        private volatile boolean covered;  // by what this view has drawn itself
        private final PointerLayer pointer = PointerLayer.available() ? new PointerLayer() : null;
        private boolean pointerHere;  // drawn by this view
        private final Runnable pointerAgain = this::pointerChanged;
        private final Paint paint = new Paint();
        private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF dst = new RectF();
        private final Map<Integer, Integer> held = new TreeMap<>();
        private volatile Bitmap shown;
        private boolean smoothWhenZoomed = true;
        private boolean fillScreen;
        private int pointerSize = 100;
        private float wheelUp, wheelRight;
        private float movedX, movedY;

        ExternalDisplayView(Context ctx) {
            super(ctx);
            picture = new SurfaceView(ctx);
            picture.getHolder().setFormat(PixelFormat.RGBX_8888);
            picture.getHolder().addCallback(this);
            setFocusable(true);
            setFocusableInTouchMode(true);
            // Hide Android's system pointer over the external display so our Windows cursor is the single cursor.
            setPointerIcon(PointerIcon.getSystemIcon(ctx, PointerIcon.TYPE_NULL));
            addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or2, ob) -> {
                if (r - l == or2 - ol && b - t == ob - ot) return;
                syncSize();
                post(this::place);
            });
        }

        void setSmoothWhenZoomed(boolean smooth) {
            if (smoothWhenZoomed == smooth) return;
            smoothWhenZoomed = smooth;
            place();
            drawPicture(null);
        }

        void setPointerSize(int percent) {
            if (pointerSize == percent) return;
            pointerSize = percent;
            pointerChanged();
        }

        void setFillScreen(boolean fill) {
            if (fillScreen == fill) return;
            fillScreen = fill;
            place();
        }

        void show(Bitmap b, Rect changed) {
            Bitmap before = shown;
            shown = b;
            if (before == null || before.getWidth() != b.getWidth() || before.getHeight() != b.getHeight()) post(this::place);
            drawPicture(changed);
        }

        /** Puts the surface where the desktop is. It has the desktop's pixels, and the display's hardware scales them. */
        private void place() {
            Bitmap b = shown;
            updateDst();
            if (b == null || dst.isEmpty()) return;
            int left = Math.round(dst.left), top = Math.round(dst.top);
            int w = Math.round(dst.right) - left, h = Math.round(dst.bottom) - top;
            FrameLayout.LayoutParams at = (FrameLayout.LayoutParams) picture.getLayoutParams();
            if (at.width != w || at.height != h || at.leftMargin != left || at.topMargin != top) {
                at.width = w;
                at.height = h;
                at.gravity = Gravity.LEFT | Gravity.TOP;
                at.leftMargin = left;
                at.topMargin = top;
                picture.setLayoutParams(at);
            }
            picture.getHolder().setFixedSize(b.getWidth(), b.getHeight());
            pointerChanged();
            invalidate();
        }

        /** What only a hardware canvas can draw, or nobody but a canvas: pixels that are to be seen as such. */
        private boolean drawsItself(Bitmap b) {
            Link link = session.link();
            if (link != null && link.direct()) return true;
            return !smoothWhenZoomed && (b.getWidth() != getWidth() || b.getHeight() != getHeight());
        }

        /**
         * Brings the surface up to date, on the link's thread or the main one. The link does not write into this frame
         * meanwhile: it has two others, and waits here before it comes back to it.
         */
        private void drawPicture(Rect changed) {
            synchronized (drawing) {
                Bitmap b = shown;
                if (b == null) return;
                if (drawsItself(b)) {
                    incomplete = true;
                    covered = true;
                    postInvalidateOnAnimation();
                    return;
                }
                if (b.getWidth() != pictureW || b.getHeight() != pictureH) {
                    incomplete = true;  // surfaceChanged() comes
                    return;
                }
                Rect part = incomplete || changed == null ? new Rect(0, 0, pictureW, pictureH) : new Rect(changed);
                Canvas c = picture.getHolder().lockCanvas(part);  // which makes it larger if the surface has lost more
                incomplete = c == null;
                if (c == null) return;
                try {
                    c.drawBitmap(b, part, part, null);
                } finally {
                    picture.getHolder().unlockCanvasAndPost(c);
                }
            }
            if (covered) {
                covered = false;
                postInvalidateOnAnimation();
            }
        }

        @Override
        public void surfaceCreated(SurfaceHolder holder) {
            if (pointer != null) pointer.release();  // the window may have another surface, too
            pointerChanged();
        }

        @Override
        public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
            synchronized (drawing) {
                pictureW = width;
                pictureH = height;
                incomplete = true;
            }
            drawPicture(null);
        }

        @Override
        public void surfaceDestroyed(SurfaceHolder holder) {
            synchronized (drawing) {
                pictureW = pictureH = 0;
                incomplete = true;
            }
        }

        @Override
        protected void onDetachedFromWindow() {
            removeCallbacks(pointerAgain);
            if (pointer != null) pointer.release();
            super.onDetachedFromWindow();
        }

        private float updateDst() {
            Bitmap b = shown;
            if (b == null || getWidth() <= 0 || getHeight() <= 0) {
                dst.setEmpty();
                return 0;
            }
            if (fillScreen) {
                dst.set(0, 0, getWidth(), getHeight());
                boolean exactOneToOne = b.getWidth() == getWidth() && b.getHeight() == getHeight();
                paint.setFilterBitmap(!exactOneToOne && smoothWhenZoomed);
                return Math.min(getWidth() / (float) b.getWidth(), getHeight() / (float) b.getHeight());
            }
            float scale = Math.min(getWidth() / (float) b.getWidth(), getHeight() / (float) b.getHeight());
            float w = b.getWidth() * scale, h = b.getHeight() * scale;
            float left = (getWidth() - w) / 2f, top = (getHeight() - h) / 2f;
            boolean exactOneToOne = Math.abs(scale - 1f) < 0.005f;
            if (exactOneToOne) {
                float rl = Math.round(left), rt = Math.round(top);
                dst.set(rl, rt, rl + b.getWidth(), rt + b.getHeight());
            } else {
                dst.set(left, top, left + w, top + h);
            }
            paint.setFilterBitmap(!exactOneToOne && smoothWhenZoomed);
            return scale;
        }

        @Override
        protected void onDraw(Canvas canvas) {
            Bitmap b = shown;
            if (b == null || getWidth() <= 0 || getHeight() <= 0) return;
            float scale = updateDst();
            if (dst.isEmpty()) return;
            if (covered) {
                canvas.drawColor(Color.BLACK);
                Link.draw(canvas, b, dst, paint);
            }
            if (covered && session.link() != null) session.link().drawDirect(canvas, dst.left, dst.top, dst.width() / b.getWidth(), dst.height() / b.getHeight(), paint);
            if (!composing.isEmpty()) drawComposing(canvas, scale);
            if (pointerHere) drawCursor(canvas, b);
        }

        private boolean cursorSeen() {
            return cursorKnown && cursorX >= 0 && cursorY >= 0 && cursorShape != 0;
        }

        private float cursorSize() {
            return Math.max(18f, 24f * getResources().getDisplayMetrics().density) * pointerSize / 100f;
        }

        private float cursorPress() {
            return cursorButtons != 0 || SystemClock.uptimeMillis() < clickPulseUntil ? 0.9f : 1f;
        }

        /** The pointer is somewhere else, or looks different. */
        void pointerChanged() {
            removeCallbacks(pointerAgain);
            Bitmap b = shown;
            boolean inLayer = false;
            if (pointer != null && b != null && isAttachedToWindow()) {
                updateDst();
                if (!cursorSeen() || dst.isEmpty()) {
                    pointer.hide();
                    inLayer = true;
                } else {
                    clampCursor();
                    inLayer = pointer.show(this, cursorArt, cursorShape, dst.left + cursorX * dst.width() / b.getWidth(),
                            dst.top + cursorY * dst.height() / b.getHeight(), cursorSize(), cursorPress());
                    long pulse = clickPulseUntil - SystemClock.uptimeMillis();
                    if (inLayer && CursorArt.turns(cursorShape)) postDelayed(pointerAgain, 50);
                    else if (inLayer && pulse > 0) postDelayed(pointerAgain, pulse);
                }
                if (!inLayer) pointer.hide();
            }
            if (!inLayer || pointerHere) invalidate();
            pointerHere = !inLayer;
        }

        private void drawCursor(Canvas canvas, Bitmap b) {
            if (!cursorSeen()) return;
            clampCursor();
            float x = dst.left + cursorX * dst.width() / b.getWidth();
            float y = dst.top + cursorY * dst.height() / b.getHeight();
            cursorArt.draw(canvas, cursorShape, x, y, cursorSize(), cursorPress());
            CursorArt.turn(this, cursorShape);
        }

        private void drawComposing(Canvas canvas, float scale) {
            float unit = Math.max(1, session.dpi()) / 96f;
            Rect at = caret.isEmpty() ? new Rect(0, 0, 1, (int) (20 * unit)) : caret;
            textPaint.setTextSize(at.height() * 0.8f * scale);
            Paint.FontMetrics m = textPaint.getFontMetrics();
            float w = textPaint.measureText(composing);
            float x = Math.max(dst.left, Math.min(dst.left + at.left * scale, dst.right - w));
            float top = dst.top + at.top * scale, bottom = dst.top + at.bottom * scale;
            textPaint.setColor(Color.WHITE);
            canvas.drawRect(x, top, x + w, bottom, textPaint);
            textPaint.setColor(Color.BLACK);
            canvas.drawText(composing, x, (top + bottom - m.ascent - m.descent) / 2f, textPaint);
            textPaint.setColor(Color.BLACK);
            canvas.drawRect(x, bottom - Math.max(1, scale), x + w, bottom, textPaint);
        }

        // ---- Direct USB / Bluetooth mouse & keyboard input on the external display ----

        @Override
        public PointerIcon onResolvePointerIcon(MotionEvent e, int index) {
            return PointerIcon.getSystemIcon(getContext(), PointerIcon.TYPE_NULL);
        }

        @Override
        public boolean onGenericMotionEvent(MotionEvent e) {
            if (e.isFromSource(InputDevice.SOURCE_MOUSE)) return onMouse(e);
            return super.onGenericMotionEvent(e);
        }

        @Override
        public boolean onTouchEvent(MotionEvent e) {
            if (e.isFromSource(InputDevice.SOURCE_MOUSE)) return onMouse(e);
            return super.onTouchEvent(e);
        }

        private boolean onMouse(MotionEvent e) {
            Link link = session.link();
            Bitmap b = shown;
            if (link == null || b == null) return true;
            updateDst();
            if (dst.isEmpty()) return true;
            int action = e.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN) {
                requestFocus();
                link.focus();
            }
            if (action == MotionEvent.ACTION_SCROLL) {
                wheelUp += Math.max(-1, Math.min(1, e.getAxisValue(MotionEvent.AXIS_VSCROLL))) * 120;
                wheelRight += Math.max(-1, Math.min(1, e.getAxisValue(MotionEvent.AXIS_HSCROLL))) * 120;
                int up = (int) wheelUp, right = (int) wheelRight;
                wheelUp -= up;
                wheelRight -= right;
                if (up != 0) link.wheel(up);
                if (right != 0) link.wheelSideways(right);
                return true;
            }
            float dx = (e.getX() - dst.left) * b.getWidth() / dst.width();
            float dy = (e.getY() - dst.top) * b.getHeight() / dst.height();
            int buttons = buttonsOf(e);
            cursorX = dx;
            cursorY = dy;
            cursorKnown = true;
            cursorButtons = buttons;
            lastLocalMove = SystemClock.uptimeMillis();
            clampCursor();
            link.pointer(Math.round(cursorX), Math.round(cursorY), buttons);
            pointerChanged();
            return true;
        }

        @Override
        public void onPointerCaptureChange(boolean captured) {
            super.onPointerCaptureChange(captured);
            movedX = movedY = 0;
            if (!captured && cursorButtons != 0) {
                cursorButtons = 0;
                Link link = session.link();
                if (link != null) link.pointer(Math.round(cursorX), Math.round(cursorY), 0);
            }
            pointerChanged();
        }

        @Override
        public boolean onCapturedPointerEvent(MotionEvent e) {
            Link link = session.link();
            Bitmap b = shown;
            if (link == null || b == null) return true;
            int action = e.getActionMasked();
            if (action == MotionEvent.ACTION_SCROLL) return onMouse(e);
            if (!cursorKnown) {
                cursorX = b.getWidth() / 2f;
                cursorY = b.getHeight() / 2f;
                cursorKnown = true;
            }
            if (e.isFromSource(InputDevice.SOURCE_TOUCHPAD)) return onCapturedTrackpad(link, e);
            float dx = 0, dy = 0;
            if (action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_HOVER_MOVE) {
                for (int i = 0; i < e.getHistorySize(); i++) {
                    dx += e.getHistoricalX(i);
                    dy += e.getHistoricalY(i);
                }
                dx += e.getX();
                dy += e.getY();
            }
            moveCaptured(link, dx, dy, buttonsOf(e));
            return true;
        }

        /** Moves the pointer by this much of the view. */
        private void moveCaptured(Link link, float dx, float dy, int buttons) {
            updateDst();
            if (dst.width() > 0 && dst.height() > 0) {
                dx *= shown.getWidth() / dst.width();
                dy *= shown.getHeight() / dst.height();
            }
            float gain = MouseCapture.speed(getContext());
            dx *= gain;
            dy *= gain;
            cursorX += dx;
            cursorY += dy;
            cursorButtons = buttons;
            clampCursor();
            movedX += dx;
            movedY += dy;
            int byX = Math.round(movedX), byY = Math.round(movedY);
            movedX -= byX;
            movedY -= byY;
            lastLocalMove = SystemClock.uptimeMillis();
            link.pointer(Math.round(cursorX), Math.round(cursorY), cursorButtons, byX, byY);
            pointerChanged();
        }

        private float padX, padY, padDownX, padDownY;
        private int padMost;  // fingers since the first came
        private boolean padMoved;
        private long padDownTime;

        /** A trackpad that is ours alone tells where its fingers are, not how far they went. As in PanelView, but for swipes of three fingers. */
        private boolean onCapturedTrackpad(Link link, MotionEvent e) {
            int action = e.getActionMasked(), fingers = e.getPointerCount(), buttons = buttonsOf(e);
            // Once across the trackpad is a little more than once across the screen.
            InputDevice.MotionRange across = e.getDevice() == null ? null : e.getDevice().getMotionRange(MotionEvent.AXIS_X, InputDevice.SOURCE_TOUCHPAD);
            float scale = across == null || across.getRange() <= 0 ? 1 : getWidth() * 1.15f / across.getRange();
            float x = 0, y = 0;
            int counted = 0;
            for (int i = 0; i < fingers; i++) {
                if (action == MotionEvent.ACTION_POINTER_UP && i == e.getActionIndex()) continue;  // the pointer does not jump to the others
                x += e.getX(i) * scale;
                y += e.getY(i) * scale;
                counted++;
            }
            x /= Math.max(1, counted);
            y /= Math.max(1, counted);
            float density = getResources().getDisplayMetrics().density;
            switch (action) {
                case MotionEvent.ACTION_DOWN:
                    padMost = 0;
                    padMoved = false;
                    padDownTime = SystemClock.uptimeMillis();
                    // fall through
                case MotionEvent.ACTION_POINTER_DOWN:
                    padMost = Math.max(padMost, fingers);
                    padDownX = x;
                    padDownY = y;
                    break;
                case MotionEvent.ACTION_MOVE:
                    if (Math.hypot(x - padDownX, y - padDownY) > 6 * density) padMoved = true;
                    if (!padMoved) break;
                    if (buttons != 0 || padMost == 1) moveCaptured(link, x - padX, y - padY, buttons);
                    else if (fingers == 2 && padMost == 2) {
                        wheelUp += (y - padY) / (48 * density) * 120;
                        wheelRight -= (x - padX) / (48 * density) * 120;
                        int up = (int) wheelUp, right = (int) wheelRight;
                        wheelUp -= up;
                        wheelRight -= right;
                        if (up != 0) link.wheel(up);
                        if (right != 0) link.wheelSideways(right);
                    }
                    break;
                case MotionEvent.ACTION_UP:
                    if (cursorButtons == 0 && buttons == 0 && !padMoved && padMost <= 2 && SystemClock.uptimeMillis() - padDownTime < 250) {
                        moveCaptured(link, 0, 0, padMost == 2 ? 2 : 1);
                        moveCaptured(link, 0, 0, 0);
                    }
                    break;
                default:
            }
            padX = x;
            padY = y;
            if (buttons != cursorButtons) moveCaptured(link, 0, 0, buttons);
            return true;
        }

        private int buttonsOf(MotionEvent e) {
            if (e.getActionMasked() == MotionEvent.ACTION_CANCEL) return 0;
            int pressed = e.getButtonState(), buttons = 0;
            if ((pressed & MotionEvent.BUTTON_PRIMARY) != 0) buttons |= 1;
            if ((pressed & MotionEvent.BUTTON_SECONDARY) != 0) buttons |= 2;
            if ((pressed & MotionEvent.BUTTON_TERTIARY) != 0) buttons |= 4;
            return buttons;
        }

        @Override
        public boolean onKeyPreIme(int keyCode, KeyEvent event) {
            Link link = session.link();
            if (link == null || !PanelView.fromKeyboard(event) || event.isSystem()) return super.onKeyPreIme(keyCode, event);
            if (event.getAction() == KeyEvent.ACTION_UP) return held.containsKey(keyCode) && onKeyUp(keyCode, event);
            if (PanelView.layoutSwitchChord(event)) {
                link.key(0, true);
                return false;
            }
            return onKeyDown(keyCode, event);
        }

        @Override
        public boolean onKeyDown(int keyCode, KeyEvent event) {
            Link link = session.link();
            if (link == null) return super.onKeyDown(keyCode, event);
            if (PanelView.handleKeyDown(link, held, keyCode, event)) return true;
            return super.onKeyDown(keyCode, event);
        }

        @Override
        public boolean onKeyUp(int keyCode, KeyEvent event) {
            Link link = session.link();
            if (link != null && PanelView.handleKeyUp(link, held, keyCode)) return true;
            return super.onKeyUp(keyCode, event);
        }

        void releaseKeys() {
            Link link = session.link();
            if (link != null) {
                for (int vk : held.values()) link.key(vk, false);
            }
            held.clear();
        }
    }
}
