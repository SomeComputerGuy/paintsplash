package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Region;
import android.view.View;

abstract class SeeThroughView extends View {
    private final Rect now = new Rect(), told = new Rect();
    private final int[] at = new int[2];

    SeeThroughView(Context c) { super(c); }

    void drewNothing() { drew(0, 0); }

    void drewLines(RectF part) { drew((int) Math.floor(part.top), (int) Math.ceil(part.bottom)); }

    void drewAnywhere() { drew(0, getHeight()); }

    private void drew(int top, int bottom) {
        now.set(0, top, bottom > top ? getWidth() : 0, bottom);
        if (now.isEmpty()) now.setEmpty();
        if (!now.equals(told)) post(this::requestLayout);
    }

    @Override
    protected void onVisibilityChanged(View changed, int visibility) {
        super.onVisibilityChanged(changed, visibility);
        requestLayout();
    }

    @Override
    public boolean gatherTransparentRegion(Region region) {
        if (region == null) return true;
        told.set(now);
        if (now.isEmpty()) return true;
        getLocationInWindow(at);
        region.op(at[0] + now.left, at[1] + now.top, at[0] + now.right, at[1] + now.bottom, Region.Op.DIFFERENCE);
        return true;
    }
}
