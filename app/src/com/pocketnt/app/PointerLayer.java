package com.pocketnt.app;

import android.annotation.TargetApi;
import android.graphics.Canvas;
import android.graphics.PixelFormat;
import android.graphics.PorterDuff;
import android.os.Build;
import android.os.SystemClock;
import android.view.AttachedSurfaceControl;
import android.view.Surface;
import android.view.SurfaceControl;
import android.view.View;

/**
 * The pointer in a layer of its own above a window, as Android's is: to move it, nothing is drawn again. A view that
 * draws it has to draw the whole desktop below it too, which a 4K display does not get done for each of its frames.
 */
@TargetApi(33)
final class PointerLayer {
    private static final int MOST = 1024;  // one that is larger is drawn by the view
    private static final int TURN = 50;    // ms between two pictures of one that turns, however often it moves

    private final SurfaceControl.Transaction change = new SurfaceControl.Transaction();
    private SurfaceControl control;
    private Surface surface;
    private int side;
    private boolean visible;
    private int drawnShape;
    private float drawnSize, drawnPress;
    private CursorArt.Look drawnLook;
    private long drawnAt;

    static boolean available() {
        return Build.VERSION.SDK_INT >= 33;
    }

    /** Shows it with its hot spot at (x, y) of the view's window. False if that did not work, and somebody else has to. */
    boolean show(View view, CursorArt art, int shape, float x, float y, float size, float press) {
        if (shape == 0) {
            hide();
            return true;
        }
        int wanted = 2 * (int) Math.ceil(art.reach(shape, size) + 2);
        if (wanted > MOST) return false;
        boolean fresh = control == null || wanted != side;
        if (fresh && !make(view, wanted)) return false;
        boolean turned = CursorArt.turns(shape) && SystemClock.uptimeMillis() - drawnAt >= TURN;
        if (fresh || turned || shape != drawnShape || size != drawnSize || press != drawnPress || art.look() != drawnLook) {
            if (!draw(art, shape, size, press)) {
                release();
                return false;
            }
        }
        change.setPosition(control, Math.round(x) - side / 2, Math.round(y) - side / 2);
        if (!visible) change.setVisibility(control, true);
        change.apply();
        visible = true;
        return true;
    }

    void hide() {
        if (control == null || !visible) return;
        change.setVisibility(control, false).apply();
        visible = false;
    }

    private boolean make(View view, int wanted) {
        release();
        AttachedSurfaceControl root = view.getRootSurfaceControl();
        if (root == null) return false;
        control = new SurfaceControl.Builder().setName("PocketNT pointer").setBufferSize(wanted, wanted)
                .setFormat(PixelFormat.RGBA_8888).build();
        SurfaceControl.Transaction attach = root.buildReparentTransaction(control);
        if (attach == null) {
            release();
            return false;
        }
        attach.setLayer(control, 1).setVisibility(control, false).apply();
        surface = new Surface(control);
        side = wanted;
        return true;
    }

    private boolean draw(CursorArt art, int shape, float size, float press) {
        try {
            // Not a hardware canvas: that one waits for the thread which draws the app's windows.
            Canvas c = surface.lockCanvas(null);
            c.drawColor(0, PorterDuff.Mode.CLEAR);
            art.draw(c, shape, side / 2f, side / 2f, size, press);
            surface.unlockCanvasAndPost(c);
        } catch (Surface.OutOfResourcesException | IllegalArgumentException | IllegalStateException e) {
            return false;
        }
        drawnShape = shape;
        drawnSize = size;
        drawnPress = press;
        drawnLook = art.look();
        drawnAt = SystemClock.uptimeMillis();
        return true;
    }

    void release() {
        if (surface != null) surface.release();
        if (control != null) {
            change.reparent(control, null).apply();
            control.release();
        }
        surface = null;
        control = null;
        visible = false;
    }
}
