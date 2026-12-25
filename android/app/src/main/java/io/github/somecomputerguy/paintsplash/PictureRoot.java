package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Region;
import android.view.SurfaceView;
import android.view.View;
import android.widget.FrameLayout;

class PictureRoot extends FrameLayout {
    PictureRoot(Context c) { super(c); }

    @Override
    public boolean gatherTransparentRegion(Region region) {
        boolean opaque = super.gatherTransparentRegion(region);
        if (region == null) return opaque;
        for (int i = 0; i < getChildCount(); i++) {
            View v = getChildAt(i);
            if (v instanceof SurfaceView || v instanceof SeeThroughView || v.getVisibility() != VISIBLE || v.getHeight() == 0) continue;
            region.setEmpty();
            break;
        }
        return opaque;
    }
}
