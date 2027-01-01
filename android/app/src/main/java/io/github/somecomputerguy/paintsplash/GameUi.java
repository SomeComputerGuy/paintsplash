package io.github.somecomputerguy.paintsplash;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ColorFilter;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.text.Layout;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.TextView;

import java.util.Random;

final class GameUi {
    static final class Slice3 extends Drawable {
        private final android.graphics.Bitmap art;
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
        private final float cap;
        private final android.graphics.Rect src = new android.graphics.Rect();
        private final RectF dst = new RectF();

        Slice3(android.graphics.Bitmap art, float capOfWidth) {
            this.art = art;
            cap = capOfWidth;
        }

        void bright(boolean on) {
            paint.setColorFilter(on ? new android.graphics.LightingColorFilter(0xFFFFFF, 0x383838) : null);
            invalidateSelf();
        }

        @Override public void draw(Canvas c) {
            android.graphics.Rect r = getBounds();
            int bw = art.getWidth(), bh = art.getHeight(), sc = Math.round(bw * cap);
            float dc = Math.min(r.width() * cap, r.height() / 2f);
            src.set(0, 0, bw, sc);
            dst.set(r.left, r.top, r.right, r.top + dc);
            c.drawBitmap(art, src, dst, paint);
            src.set(0, sc, bw, bh - sc);
            dst.set(r.left, r.top + dc, r.right, r.bottom - dc);
            c.drawBitmap(art, src, dst, paint);
            src.set(0, bh - sc, bw, bh);
            dst.set(r.left, r.bottom - dc, r.right, r.bottom);
            c.drawBitmap(art, src, dst, paint);
        }

        @Override public void setAlpha(int a) { paint.setAlpha(a); }
        @Override public void setColorFilter(ColorFilter f) { paint.setColorFilter(f); }
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    private static float side(Context c) {
        android.util.DisplayMetrics m = c.getResources().getDisplayMetrics();
        return AppDensity.side(c, m.widthPixels, m.heightPixels) / 1080f;
    }

    static int scrollBar(Context c) { return Math.round(16 * side(c)); }

    static int scrollGutter(Context c) { return Math.round(38 * side(c)); }

    static void themeScroll(android.widget.ScrollView v) {
        Context c = v.getContext();
        android.util.DisplayMetrics m = c.getResources().getDisplayMetrics();
        Slice3 thumb = new Slice3(android.graphics.BitmapFactory.decodeResource(c.getResources(), R.drawable.scroll_thumb), 180f / 364f);
        v.setVerticalScrollbarThumbDrawable(thumb);
        v.setVerticalScrollbarTrackDrawable(new Slice3(android.graphics.BitmapFactory.decodeResource(c.getResources(), R.drawable.scroll_track), 180f / 364f));
        int bar = scrollBar(c), gap = scrollGutter(c) - bar;
        v.setScrollBarSize(bar);
        v.setScrollBarStyle(View.SCROLLBARS_OUTSIDE_OVERLAY);
        v.setPadding(v.getPaddingLeft(), v.getPaddingTop(), v.getPaddingRight() + bar + gap, v.getPaddingBottom());
        v.setVerticalScrollBarEnabled(true);
        v.setScrollbarFadingEnabled(false);
        v.setOnTouchListener((x, e) -> {
            int a = e.getActionMasked();
            if (a == android.view.MotionEvent.ACTION_DOWN || a == android.view.MotionEvent.ACTION_MOVE) thumb.bright(true);
            else if (a == android.view.MotionEvent.ACTION_UP || a == android.view.MotionEvent.ACTION_CANCEL) thumb.bright(false);
            return false;
        });
    }

    private GameUi() {}

    static final int SLATE = 0xEE3D5E7C, PAPER = 0xFFEDEAD7, PAPER_EDGE = 0xFFD8D1B4, FRINGE = 0xFFA9DDF0;
    static final int CYAN = 0xFF2FC0F2, CYAN_DARK = 0xFF1C82B6, INK = 0xFF2E3D47, HINT = 0xFF6B7780;
    static final int YELLOW = 0xFFF2D21C, GLOW = 0xFFFFF4AE;

    static final class Palette {
        final int light, mid, dark;

        Palette(int light, int mid, int dark) {
            this.light = light;
            this.mid = mid;
            this.dark = dark;
        }

        Palette muted() { return new Palette(mix(light, 0xFFB4C6CE, 0.6f), mix(mid, 0xFF8FA9B5, 0.6f), mix(dark, 0xFF5E7884, 0.6f)); }

        static int mix(int a, int b, float t) {
            int r = Math.round(((a >> 16) & 0xFF) * (1 - t) + ((b >> 16) & 0xFF) * t);
            int g = Math.round(((a >> 8) & 0xFF) * (1 - t) + ((b >> 8) & 0xFF) * t);
            int bl = Math.round((a & 0xFF) * (1 - t) + (b & 0xFF) * t);
            return 0xFF000000 | (r << 16) | (g << 8) | bl;
        }
    }

    static final Palette GREEN = new Palette(0xFFB4EA86, 0xFF5DBA42, 0xFF2F7A22);
    static final Palette BLUE = new Palette(0xFF6FD8FA, CYAN, CYAN_DARK);
    static final Palette AMBER = new Palette(0xFFFFDA82, 0xFFF0A630, 0xFF9E5A0C);
    static final Palette CORAL = new Palette(0xFFFFA796, 0xFFE5604B, 0xFF94291C);

    static android.content.res.ColorStateList pressTint() {
        return new android.content.res.ColorStateList(new int[][] {{android.R.attr.state_pressed}, {android.R.attr.state_focused}, {}},
                new int[] {0xFF9A9A9A, 0xFFB4B4B4, 0xFFFFFFFF});
    }

    static int px(Context c, float v) { return Math.round(v * c.getResources().getDisplayMetrics().density); }

    static void corners(View v) {
        Context c = v.getContext();
        v.setForeground(new android.graphics.drawable.InsetDrawable(states(new android.graphics.drawable.ColorDrawable(0), new CursorCorners()), px(c, -8), px(c, -5), px(c, -8), px(c, -5)));
        v.setDefaultFocusHighlightEnabled(false);
        v.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
            @Override
            public void onViewAttachedToWindow(View w) {
                android.view.ViewParent p = w.getParent();
                for (int i = 0; i < 2 && p instanceof android.view.ViewGroup; i++, p = p.getParent()) ((android.view.ViewGroup) p).setClipChildren(false);
            }

            @Override public void onViewDetachedFromWindow(View w) {}
        });
    }

    /**
     * For a key nothing else took: moves the focus as Android would do next. Its ViewRootImpl plays a sound for that whatever soundEffectsEnabled says,
     * in stereo beside our 5.1. False: nothing moved, or Android's sounds are on here.
     */
    static boolean moveFocus(android.view.Window w, android.view.KeyEvent e) {
        int to;
        switch (e.getKeyCode()) {
            case android.view.KeyEvent.KEYCODE_DPAD_LEFT: to = View.FOCUS_LEFT; break;
            case android.view.KeyEvent.KEYCODE_DPAD_RIGHT: to = View.FOCUS_RIGHT; break;
            case android.view.KeyEvent.KEYCODE_DPAD_UP: to = View.FOCUS_UP; break;
            case android.view.KeyEvent.KEYCODE_DPAD_DOWN: to = View.FOCUS_DOWN; break;
            case android.view.KeyEvent.KEYCODE_TAB: to = e.isShiftPressed() ? View.FOCUS_BACKWARD : View.FOCUS_FORWARD; break;
            default: return false;
        }
        android.view.ViewGroup all = (android.view.ViewGroup) w.getDecorView();
        View from = all.findFocus();
        if (from == null || from.isSoundEffectsEnabled() || !(to == View.FOCUS_BACKWARD ? e.hasModifiers(android.view.KeyEvent.META_SHIFT_ON) : e.hasNoModifiers())) return false;
        View next = from.focusSearch(to);
        if (next == null || next == from) return false;
        Rect r = new Rect();
        from.getFocusedRect(r);
        all.offsetDescendantRectToMyCoords(from, r);
        all.offsetRectIntoDescendantCoords(next, r);
        return next.requestFocus(to, r);
    }

    static OutlinedText barButton(Context c, String text, View.OnClickListener click) {
        OutlinedText b = new OutlinedText(c);
        b.setText(text);
        gameValue(b);
        corners(b);
        b.setFocusable(true);
        b.setOnClickListener(click);
        return b;
    }

    static final int[] ART_BUTTONS = {R.drawable.setup_btn_main, R.drawable.setup_btn_normal, R.drawable.setup_btn_pressed, R.drawable.setup_btn_selected,
            R.drawable.setup_btn_red, R.drawable.setup_btn_red_pressed};

    static TextView artButton(Context c, CharSequence text, View.OnClickListener click, boolean main) {
        TextView b = new TextView(c);
        b.setText(text);
        b.setOnClickListener(click);
        artButton(b, main);
        return b;
    }

    static void artButton(TextView b, boolean main) {
        artButton(b, main ? R.drawable.setup_btn_main : R.drawable.setup_btn_normal, R.drawable.setup_btn_pressed, main ? 0xFF0B1A0B : 0xFFFFFFFF);
    }

    static TextView redButton(TextView b) {
        artButton(b, R.drawable.setup_btn_red, R.drawable.setup_btn_red_pressed, 0xFFFFFFFF);
        return b;
    }

    private static void artButton(TextView b, int normal, int pressed, int text) {
        Context c = b.getContext();
        b.setGravity(Gravity.CENTER);
        b.setTextSize(17);
        b.setMaxLines(1);
        b.setAutoSizeTextTypeUniformWithConfiguration(10, 17, 1, android.util.TypedValue.COMPLEX_UNIT_SP);
        b.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        b.setFocusable(true);
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[] {android.R.attr.state_pressed}, c.getDrawable(pressed));
        s.addState(new int[] {android.R.attr.state_focused}, c.getDrawable(R.drawable.setup_btn_selected));
        s.addState(new int[0], c.getDrawable(normal));
        b.setBackground(s);
        b.setTextColor(new android.content.res.ColorStateList(
                new int[][] {{android.R.attr.state_pressed}, {android.R.attr.state_focused}, {}},
                new int[] {0xFFFFFFFF, 0xFF0B1A0B, text}));
    }

    static void buttons(View v, java.util.List<TextView> out) {
        if (v instanceof android.view.ViewGroup) {
            android.view.ViewGroup g = (android.view.ViewGroup) v;
            for (int i = 0; i < g.getChildCount(); i++) buttons(g.getChildAt(i), out);
        } else if (v instanceof TextView && v.getContentDescription() == null && (v.hasOnClickListeners()
                || v.getBackground() != null && v.getParent() instanceof View && ((View) v.getParent()).hasOnClickListeners())) {
            out.add((TextView) v);
        }
    }

    static final Object TITLE = new Object();

    static void rowControls(android.view.ViewGroup rows, java.util.List<TextView> out) {
        for (int i = 0; i < rows.getChildCount(); i++) {
            View v = rows.getChildAt(i);
            if (v instanceof android.view.ViewGroup) controls(v, out);
            else if (v instanceof TextView && v.hasOnClickListeners() && v.getTag() != TITLE) out.add((TextView) v);
        }
    }

    private static void controls(View v, java.util.List<TextView> out) {
        if (v instanceof android.view.ViewGroup) {
            android.view.ViewGroup g = (android.view.ViewGroup) v;
            for (int i = 0; i < g.getChildCount(); i++) controls(g.getChildAt(i), out);
        } else if (v instanceof TextView && (v.getBackground() != null || v.hasOnClickListeners())) {
            out.add((TextView) v);
        }
    }

    static boolean hasArtArrows(TextView b) {
        android.view.ViewGroup.LayoutParams lp = b.getLayoutParams();
        for (Drawable d : b.getCompoundDrawables()) {
            if (d == null) continue;
            if (!(d instanceof StateListDrawable || d instanceof android.graphics.drawable.BitmapDrawable)) return false;
            if (lp != null && lp.height > 0 && d.getBounds().height() < lp.height * 0.55f) return false;
        }
        return true;
    }

    static boolean isArtButton(TextView b) {
        if (!(b.getBackground() instanceof StateListDrawable)) return false;
        StateListDrawable s = (StateListDrawable) b.getBackground();
        if (s.getStateCount() == 0) return false;
        for (int i = 0; i < s.getStateCount(); i++) {
            if (s.getStateDrawable(i) instanceof GameButton) continue;
            Drawable.ConstantState cs = s.getStateDrawable(i).getConstantState();
            boolean art = false;
            for (int id : ART_BUTTONS) art |= cs == b.getContext().getDrawable(id).getConstantState();
            if (!art) return false;
        }
        return true;
    }

    static Drawable slot(Context c, int fill, int stroke) {
        GradientDrawable g = new GradientDrawable();
        g.setCornerRadius(px(c, 14));
        g.setColor(fill);
        if (stroke != 0) g.setStroke(px(c, 3), stroke);
        return g;
    }

    static final int VALUE_EDGE = 0xFF1B4F4D, VALUE_FOCUS_INK = 0xFF6E3A00;
    private static final int[][] VALUE_STATES = {{android.R.attr.state_pressed}, {android.R.attr.state_focused}, {}};

    static android.content.res.ColorStateList valueInk() {
        return new android.content.res.ColorStateList(VALUE_STATES, new int[] {Color.WHITE, VALUE_FOCUS_INK, Color.WHITE});
    }

    static android.content.res.ColorStateList valueEdge(boolean on) {
        return new android.content.res.ColorStateList(VALUE_STATES, new int[] {VALUE_FOCUS_INK, Color.WHITE, on ? Color.WHITE : VALUE_EDGE});
    }

    static void gameValue(OutlinedText v) {
        if (!MenuArt.hasButton(MenuArt.get())) {
            gamePill(v, GameIcons.VALUE, GameIcons.VALUE_PRESSED, VALUE_EDGE);
            return;
        }
        v.setBackground(new YellowPill());
        v.setTextColor(MenuArt.FILL);
        v.outlines = null;
        v.outline = MenuArt.LABEL;
        v.setGravity(Gravity.CENTER);
        v.setMaxLines(1);
        v.fit = 0.62f;
    }

    static final float PILL_REST = 0.94f;

    static RectF pillBox(RectF b, boolean focused) {
        float k = focused ? 1f : PILL_REST, w = b.width() * k, h = b.height() * k;
        return new RectF(b.centerX() - w / 2, b.centerY() - h / 2, b.centerX() + w / 2, b.centerY() + h / 2);
    }

    static final class YellowPill extends Drawable {
        private boolean down, focused;

        @Override
        public void draw(Canvas canvas) {
            MenuArt.Art a = MenuArt.get();
            if (!MenuArt.hasButton(a)) return;
            RectF b = pillBox(new RectF(getBounds()), focused);
            drawPill(canvas, a.buttonShadow, b);
            drawPill(canvas, down ? a.buttonDown : a.button, b);
        }

        @Override public boolean isStateful() { return true; }

        @Override
        protected boolean onStateChange(int[] state) {
            boolean d = false, f = false;
            for (int st : state) {
                d |= st == android.R.attr.state_pressed;
                f |= st == android.R.attr.state_focused;
            }
            if (d == down && f == focused) return false;
            down = d;
            focused = f;
            invalidateSelf();
            return true;
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    static final class SliderPill extends Drawable {
        private final Paint faint = new Paint();
        private int level;
        private boolean focused;

        SliderPill() {
            faint.setAlpha(102);
        }

        void level(int to) {
            level = to;
            invalidateSelf();
        }

        @Override
        public void draw(Canvas canvas) {
            RectF b = pillBox(new RectF(getBounds()), focused);
            float x = b.left + b.width() * level / 100;
            canvas.saveLayer(b, faint);
            pill(canvas, b);
            canvas.restore();
            canvas.save();
            canvas.clipRect(b.left, b.top, x, b.bottom);
            pill(canvas, b);
            canvas.restore();
        }

        private void pill(Canvas canvas, RectF b) {
            MenuArt.Art a = MenuArt.get();
            if (!MenuArt.hasButton(a)) {
                Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
                p.setColor(YELLOW);
                canvas.drawRoundRect(b, b.height() / 2, b.height() / 2, p);
                return;
            }
            drawPill(canvas, a.buttonShadow, b);
            drawPill(canvas, a.button, b);
        }

        @Override public boolean isStateful() { return true; }

        @Override
        protected boolean onStateChange(int[] state) {
            boolean f = false;
            for (int st : state) f |= st == android.R.attr.state_focused;
            if (f == focused) return false;
            focused = f;
            invalidateSelf();
            return true;
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    static final String BACK_GLYPH = "\u2190", NEXT_GLYPH = "\u2192";

    static final class Glyph extends Drawable {
        private final String text, font;
        private final int fill, edge;
        private final Paint plain = new Paint(Paint.ANTI_ALIAS_FLAG);

        Glyph(String font, String text, int fill, int edge) {
            this.font = font;
            this.text = text;
            this.fill = fill;
            this.edge = edge;
            plain.setColor(fill);
            plain.setTypeface(Typeface.DEFAULT_BOLD);
            plain.setTextAlign(Paint.Align.CENTER);
        }

        @Override
        public void draw(Canvas canvas) {
            RectF b = new RectF(getBounds());
            GameFont.Font f = MenuArt.usable(GameFont.get(font), text);
            if (f == null) {
                plain.setTextSize(b.height() * 0.8f);
                canvas.drawText(text, b.centerX(), b.centerY() - (plain.descent() + plain.ascent()) / 2, plain);
                return;
            }
            int[] box = GameFont.box(f, text, 0);
            float k = Math.min(b.height() / box[1], b.width() / box[0]);
            if (k > 0) GameFont.draw(canvas, GameFont.label(f, text, fill, edge, 0, k), b.centerX() - inkCentre(f, text) * k, b.centerY() - box[1] * k / 2, ART);
        }

        static float inkCentre(GameFont.Font f, String text) {
            int[] box = GameFont.box(f, text, 0);
            int lo = Integer.MAX_VALUE, hi = Integer.MIN_VALUE, x = box[2];
            for (int i = 0; i < text.length(); i++) {
                GameFont.Glyph g = f.glyphs.get(text.charAt(i));
                if (g.ink0 >= 0) {
                    lo = Math.min(lo, x + g.left + g.ink0);
                    hi = Math.max(hi, x + g.left + g.ink1 + 1);
                }
                x += g.advance;
            }
            return lo <= hi ? (lo + hi) / 2f : box[0] / 2f;
        }

        @Override public int getIntrinsicWidth() { return 100; }
        @Override public int getIntrinsicHeight() { return 100; }
        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    static void gamePill(OutlinedText v, String art, String down, int edge) {
        Context c = v.getContext();
        StateListDrawable s = new StateListDrawable();
        s.addState(VALUE_STATES[0], new GameButton(c, down, R.drawable.setup_btn_pressed));
        s.addState(VALUE_STATES[1], new GameButton(c, GameIcons.VALUE_FOCUS, R.drawable.setup_btn_selected));
        s.addState(VALUE_STATES[2], new GameButton(c, art, R.drawable.setup_btn_normal));
        v.setBackground(s);
        v.setTextColor(valueInk());
        v.outlines = new android.content.res.ColorStateList(VALUE_STATES, new int[] {VALUE_FOCUS_INK, Color.WHITE, edge});
        v.setGravity(Gravity.CENTER);
        v.setMaxLines(1);
        v.fit = 0.62f;
    }

    static final int STRIP_EDGE = 0xFF0D1A3A;

    static void stripButton(OutlinedText v) {
        v.setBackground(new GameBand(v.getContext(), GameIcons.HEADER));
        v.setTextColor(Color.WHITE);
        v.outline = STRIP_EDGE;
        v.setGravity(Gravity.CENTER);
        v.setMaxLines(1);
        v.fit = 0.5f;
    }

    static final class InfoIcon extends Drawable {
        private final Drawable fallback;

        InfoIcon(Context c) { fallback = c.getDrawable(R.drawable.setup_info); }

        @Override
        public void draw(Canvas canvas) {
            android.graphics.Bitmap plate = GameIcons.get(GameIcons.INFO), mark = GameIcons.get(GameIcons.INFO_MARK);
            Rect b = getBounds();
            if (plate == null || mark == null) {
                fallback.setBounds(b);
                fallback.draw(canvas);
                return;
            }
            float size = Math.min(b.width(), b.height());
            drawFit(canvas, plate, b.exactCenterX(), b.exactCenterY(), size, ART);
            drawFit(canvas, mark, b.exactCenterX(), b.exactCenterY(), size * 0.62f, ART);
        }

        @Override public int getIntrinsicWidth() { return fallback.getIntrinsicWidth(); }
        @Override public int getIntrinsicHeight() { return fallback.getIntrinsicHeight(); }
        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    static final class MusicIcon extends Drawable {
        private final java.util.function.BooleanSupplier playing;

        MusicIcon() { this(SetupMusic::playing); }

        MusicIcon(java.util.function.BooleanSupplier playing) { this.playing = playing; }

        @Override
        public void draw(Canvas canvas) {
            boolean on = playing.getAsBoolean();
            android.graphics.Bitmap plate = GameIcons.get(on ? GameIcons.INFO : GameIcons.INFO_OFF), disc = GameIcons.get(on ? GameIcons.MUSIC : GameIcons.MUSIC_OFF);
            if (plate == null || disc == null) return;
            Rect b = getBounds();
            float size = Math.min(b.width(), b.height());
            drawFit(canvas, plate, b.exactCenterX(), b.exactCenterY(), size, ART);
            drawFit(canvas, disc, b.exactCenterX(), b.exactCenterY(), size * 0.85f, ART);
        }

        @Override public int getIntrinsicWidth() { return 100; }
        @Override public int getIntrinsicHeight() { return 100; }
        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    static final class GameBand extends Drawable {
        private final String art;

        GameBand(Context c, String art) { this.art = art; }

        @Override
        public void draw(Canvas canvas) {
            android.graphics.Bitmap tex = GameIcons.get(art);
            if (tex != null) drawCapped(canvas, tex, new RectF(getBounds()));
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    static void sizeValue(OutlinedText v, int h) {
        v.setTextSize(TypedValue.COMPLEX_UNIT_PX, h * 0.4f);
        int pad = Math.round(h * 0.45f);
        v.setPadding(pad, 0, pad, 0);
        v.setMinWidth(Math.round(h * 1.6f));
    }

    static final class GameButton extends Drawable {
        private final Context c;
        private final String art;
        private final int fallback;

        GameButton(Context c, String art, int fallback) {
            this.c = c;
            this.art = art;
            this.fallback = fallback;
        }

        @Override
        public void draw(Canvas canvas) {
            RectF b = new RectF(getBounds());
            android.graphics.Bitmap tex = GameIcons.get(art);
            if (tex != null) {
                drawPill(canvas, tex, b);
                return;
            }
            Drawable d = c.getDrawable(fallback);
            float k = Math.min(1f, b.height() / d.getIntrinsicHeight());
            d.setBounds(0, 0, Math.round(b.width() / k), Math.round(b.height() / k));
            canvas.save();
            canvas.translate(b.left, b.top);
            canvas.scale(k, k);
            d.draw(canvas);
            canvas.restore();
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    private static final java.util.Map<android.graphics.Bitmap, android.graphics.Rect> opaque = new java.util.WeakHashMap<>();

    static synchronized android.graphics.Rect opaque(android.graphics.Bitmap tex) {
        android.graphics.Rect r = opaque.get(tex);
        if (r != null) return r;
        int w = tex.getWidth(), h = tex.getHeight();
        int[] row = new int[w];
        r = new android.graphics.Rect(w, h, 0, 0);
        for (int y = 0; y < h; y++) {
            tex.getPixels(row, 0, w, 0, y, w, 1);
            for (int x = 0; x < w; x++) {
                if (row[x] >>> 24 < 64) continue;
                r.union(x, y, x + 1, y + 1);
            }
        }
        if (r.isEmpty()) r.set(0, 0, w, h);
        opaque.put(tex, r);
        return r;
    }

    static void drawPill(Canvas canvas, android.graphics.Bitmap tex, RectF b) {
        android.graphics.Rect o = opaque(tex);
        int cap = Math.min(o.height() / 2, o.width() / 2);
        float dc = Math.min(b.height() / 2, b.width() / 2);
        canvas.drawBitmap(tex, new android.graphics.Rect(o.left, o.top, o.left + cap, o.bottom), new RectF(b.left, b.top, b.left + dc, b.bottom), ART);
        canvas.drawBitmap(tex, new android.graphics.Rect(o.left + cap, o.top, o.right - cap, o.bottom), new RectF(b.left + dc, b.top, b.right - dc, b.bottom), ART);
        canvas.drawBitmap(tex, new android.graphics.Rect(o.right - cap, o.top, o.right, o.bottom), new RectF(b.right - dc, b.top, b.right, b.bottom), ART);
    }

    static Drawable slotStates(Context c) { return states(slot(c, 0x1F000000, 0), slot(c, GLOW, YELLOW)); }

    static StateListDrawable states(Drawable normal, Drawable lit) {
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[] {android.R.attr.state_pressed}, lit);
        s.addState(new int[] {android.R.attr.state_focused}, lit);
        s.addState(new int[] {}, normal);
        return s;
    }

    static OutlinedText pill(Context c, boolean on) {
        OutlinedText b = new OutlinedText(c);
        b.setText(on ? R.string.opt_on : R.string.opt_off);
        gameValue(b);
        b.setTextSize(15);
        b.setDuplicateParentStateEnabled(true);
        return b;
    }

    static final class Parchment extends Drawable {
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Context c;

        Parchment(Context c) { this.c = c; }

        private Path edge(RectF r, float jitter, long seed) {
            Random rnd = new Random(seed);
            Path path = new Path();
            float step = px(c, 16);
            path.moveTo(r.left, r.top);
            for (float x = r.left + step; x < r.right; x += step) path.lineTo(x, r.top + (rnd.nextFloat() - 0.5f) * jitter);
            path.lineTo(r.right, r.top);
            for (float y = r.top + step; y < r.bottom; y += step) path.lineTo(r.right + (rnd.nextFloat() - 0.5f) * jitter, y);
            path.lineTo(r.right, r.bottom);
            for (float x = r.right - step; x > r.left; x -= step) path.lineTo(x, r.bottom + (rnd.nextFloat() - 0.5f) * jitter);
            path.lineTo(r.left, r.bottom);
            for (float y = r.bottom - step; y > r.top; y -= step) path.lineTo(r.left + (rnd.nextFloat() - 0.5f) * jitter, y);
            path.close();
            return path;
        }

        @Override
        public void draw(Canvas canvas) {
            RectF b = new RectF(getBounds());
            RectF outer = new RectF(b), inner = new RectF(b);
            inner.inset(px(c, 7), px(c, 7));
            p.setStyle(Paint.Style.FILL);
            p.setColor(FRINGE);
            canvas.drawPath(edge(outer, px(c, 6), 1), p);
            p.setShader(new LinearGradient(0, inner.top, 0, inner.bottom, PAPER, 0xFFE4E0CA, Shader.TileMode.CLAMP));
            canvas.drawPath(edge(inner, px(c, 5), 2), p);
            p.setShader(null);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(px(c, 1.5f));
            p.setColor(PAPER_EDGE);
            canvas.drawPath(edge(inner, px(c, 5), 2), p);
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    static final class WoodFrame extends Drawable {
        static final float THICK_DP = 20;
        private static final int[] WOODS = {0xFFAE7140, 0xFFB97C49, 0xFFA2663A, 0xFFB37645};
        private final Context c;
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);

        WoodFrame(Context c) { this.c = c; }

        private void side(Canvas cv, RectF r, boolean horizontal, long seed) {
            Random rnd = new Random(seed);
            float len = horizontal ? r.width() : r.height(), t = horizontal ? r.height() : r.width();
            float pos = -rnd.nextFloat() * px(c, 120);
            while (pos < len) {
                float plank = px(c, 150) + rnd.nextFloat() * px(c, 130);
                float a = Math.max(0, pos), b = Math.min(len, pos + plank);
                RectF pr = horizontal ? new RectF(r.left + a, r.top, r.left + b, r.bottom) : new RectF(r.left, r.top + a, r.right, r.top + b);
                int base = WOODS[rnd.nextInt(WOODS.length)];
                p.setStyle(Paint.Style.FILL);
                p.setColor(0xFFFFFFFF);
                p.setShader(horizontal
                        ? new LinearGradient(0, pr.top, 0, pr.bottom, lighten(base, 1.18f), lighten(base, 0.82f), Shader.TileMode.CLAMP)
                        : new LinearGradient(pr.left, 0, pr.right, 0, lighten(base, 1.18f), lighten(base, 0.82f), Shader.TileMode.CLAMP));
                cv.drawRect(pr, p);
                p.setShader(null);
                p.setStyle(Paint.Style.STROKE);
                p.setStrokeWidth(px(c, 1));
                p.setColor(0x665A3418);
                for (int g = 0; g < 3; g++) {
                    float off = t * (0.25f + 0.25f * g) + (rnd.nextFloat() - 0.5f) * px(c, 2);
                    float phase = rnd.nextFloat() * 6f, amp = px(c, 0.6f + rnd.nextFloat());
                    Path path = new Path();
                    for (float u = a; u <= b; u += px(c, 6)) {
                        float v = off + (float) Math.sin(u / px(c, 30) + phase) * amp;
                        float x = horizontal ? r.left + u : r.left + v, y = horizontal ? r.top + v : r.top + u;
                        if (u == a) path.moveTo(x, y);
                        else path.lineTo(x, y);
                    }
                    cv.drawPath(path, p);
                }
                if (b < len) {
                    p.setStrokeWidth(px(c, 2));
                    p.setColor(0xFF4A2E17);
                    if (horizontal) cv.drawLine(r.left + b, r.top, r.left + b, r.bottom, p);
                    else cv.drawLine(r.left, r.top + b, r.right, r.top + b, p);
                }
                for (float n : new float[] {a + px(c, 9), b - px(c, 9)}) {
                    if (n - a < px(c, 6) || b - n < px(c, 6)) continue;
                    float x = horizontal ? r.left + n : r.centerX(), y = horizontal ? r.centerY() : r.top + n;
                    p.setStyle(Paint.Style.FILL);
                    p.setColor(0xFF3E2A1C);
                    cv.drawCircle(x, y, px(c, 2.6f), p);
                    p.setColor(0x99D8C0A0);
                    cv.drawCircle(x - px(c, 0.8f), y - px(c, 0.8f), px(c, 0.9f), p);
                }
                pos += plank;
            }
        }

        private static int lighten(int color, float f) {
            int r = Math.min(255, Math.round(((color >> 16) & 0xFF) * f));
            int g = Math.min(255, Math.round(((color >> 8) & 0xFF) * f));
            int b = Math.min(255, Math.round((color & 0xFF) * f));
            return 0xFF000000 | (r << 16) | (g << 8) | b;
        }

        @Override
        public void draw(Canvas cv) {
            RectF b = new RectF(getBounds());
            float t = px(c, THICK_DP);
            RectF paper = new RectF(b.left + t - 1, b.top + t - 1, b.right - t + 1, b.bottom - t + 1);
            p.setStyle(Paint.Style.FILL);
            p.setColor(0xFFFFFFFF);
            p.setShader(new LinearGradient(0, paper.top, 0, paper.bottom, PAPER, 0xFFE4E0CA, Shader.TileMode.CLAMP));
            cv.drawRect(paper, p);
            p.setShader(null);
            side(cv, new RectF(b.left, b.top, b.right, b.top + t), true, 11);
            side(cv, new RectF(b.left, b.bottom - t, b.right, b.bottom), true, 12);
            side(cv, new RectF(b.left, b.top + t, b.left + t, b.bottom - t), false, 13);
            side(cv, new RectF(b.right - t, b.top + t, b.right, b.bottom - t), false, 14);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(px(c, 2));
            p.setColor(0xFF4A2E17);
            cv.drawLine(b.left, b.top + t, b.left + t, b.top + t, p);
            cv.drawLine(b.right - t, b.top + t, b.right, b.top + t, p);
            cv.drawLine(b.left, b.bottom - t, b.left + t, b.bottom - t, p);
            cv.drawLine(b.right - t, b.bottom - t, b.right, b.bottom - t, p);
            p.setColor(0x553A2412);
            p.setStrokeWidth(px(c, 3));
            cv.drawRect(paper, p);
            p.setColor(0xFF3A2412);
            p.setStrokeWidth(px(c, 2.5f));
            RectF outer = new RectF(b);
            outer.inset(px(c, 1.25f), px(c, 1.25f));
            cv.drawRoundRect(outer, px(c, 4), px(c, 4), p);
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    static final class TabPlate extends Drawable {
        private final boolean on;
        private final Context c;
        private final Palette pal;
        private final String art;
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        boolean flip;

        TabPlate(Context c, boolean on) { this(c, on, BLUE); }

        TabPlate(Context c, boolean on, Palette pal) {
            this.c = c;
            this.on = on;
            this.pal = on ? pal : pal.muted();
            String set = pal == AMBER ? "Item" : pal == BLUE ? "Panel" : pal == CORAL ? "Status" : null;
            art = set == null ? null : set + (on ? ".00" : ".03");
        }

        @Override
        public void draw(Canvas canvas) {
            RectF b = new RectF(getBounds());
            canvas.save();
            if (flip) canvas.scale(1, -1, b.centerX(), b.centerY());
            drawPlate(canvas, b);
            canvas.restore();
        }

        private void drawPlate(Canvas canvas, RectF b) {
            android.graphics.Bitmap tex = art == null ? null : GameIcons.get(art);
            if (tex != null) {
                drawCapped(canvas, tex, b);
                return;
            }
            float s = px(c, 10);
            Path path = new Path();
            path.moveTo(b.left + s, b.top);
            path.lineTo(b.right, b.top);
            path.lineTo(b.right - s, b.bottom);
            path.lineTo(b.left, b.bottom);
            path.close();
            p.setStyle(Paint.Style.FILL);
            p.setColor(0xFFFFFFFF);
            p.setShader(new LinearGradient(0, b.top, 0, b.bottom, pal.light, pal.mid, Shader.TileMode.CLAMP));
            canvas.drawPath(path, p);
            p.setShader(null);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(px(c, 3));
            p.setColor(on ? 0xFFFFFFFF : 0xCCFFFFFF);
            canvas.drawPath(path, p);
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    private static final Paint ART = new Paint(Paint.FILTER_BITMAP_FLAG);

    static void drawCapped(Canvas canvas, android.graphics.Bitmap tex, RectF b) {
        int tw = tex.getWidth(), th = tex.getHeight(), cap = th / 4;
        float k = b.height() / th, dc = Math.min(cap * k, b.width() / 2);
        canvas.drawBitmap(tex, new android.graphics.Rect(0, 0, cap, th), new RectF(b.left, b.top, b.left + dc, b.bottom), ART);
        canvas.drawBitmap(tex, new android.graphics.Rect(cap, 0, tw - cap, th), new RectF(b.left + dc, b.top, b.right - dc, b.bottom), ART);
        canvas.drawBitmap(tex, new android.graphics.Rect(tw - cap, 0, tw, th), new RectF(b.right - dc, b.top, b.right, b.bottom), ART);
    }

    static final class GameSheet extends Drawable {
        static final int TOP = 36, MIDDLE = 368, BOTTOM = 640;
        private final Parchment plain;

        GameSheet(Context c) { plain = new Parchment(c); }

        @Override
        public void draw(Canvas canvas) {
            android.graphics.Bitmap tex = GameIcons.get(GameIcons.SHEET);
            RectF b = new RectF(getBounds());
            if (tex == null) {
                plain.setBounds(getBounds());
                plain.draw(canvas);
                return;
            }
            int tw = tex.getWidth(), th = tex.getHeight();
            float k = b.width() / tw, top = b.top + TOP * k, bottom = b.bottom - (th - BOTTOM) * k;
            canvas.drawBitmap(tex, new android.graphics.Rect(0, 0, tw, TOP), new RectF(b.left, b.top, b.right, top), ART);
            canvas.drawBitmap(tex, new android.graphics.Rect(0, MIDDLE, tw, BOTTOM), new RectF(b.left, top, b.right, bottom), ART);
            canvas.drawBitmap(tex, new android.graphics.Rect(0, BOTTOM, tw, th), new RectF(b.left, bottom, b.right, b.bottom), ART);
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    static final float PLAIN_SIZE = 0.72f;

    static float shrunk(OutlinedText t, float size, int room) {
        TextPaint p = new TextPaint(t.getPaint());
        p.setTextSize(size);
        float w = p.measureText(t.getText().toString());
        return w > room ? size * Math.max(0, room - 1) / w : size;
    }

    static final class ButtonRows extends android.view.ViewGroup {
        private final int gap;
        static final int ONE_ROW = 3;
        boolean centre;
        private boolean wrapped, stacked;

        ButtonRows(android.content.Context c, int gap) {
            super(c);
            this.gap = gap;
        }

        private boolean oneRow() {
            int texts = 0;
            for (int i = 0; i < getChildCount(); i++) if (!art(getChildAt(i))) texts++;
            return texts <= ONE_ROW && !wrapped && !stacked;
        }

        @Override
        protected void onMeasure(int wSpec, int hSpec) {
            for (int i = 0; i < getChildCount(); i++) {
                if (!label(getChildAt(i))) continue;
                OutlinedText t = (OutlinedText) getChildAt(i);
                t.setAutoSizeTextTypeWithDefaults(TextView.AUTO_SIZE_TEXT_TYPE_NONE);
                t.setTextSize(TypedValue.COMPLEX_UNIT_PX, baseSize(t));
                t.gameFontScale = 0;
            }
            measureRows(wSpec, hSpec);
            sameSize();
        }

        private void measureRows(int wSpec, int hSpec) {
            int w = MeasureSpec.getSize(wSpec);
            wrapped = stacked = false;
            if (oneRow()) {
                int n = getChildCount(), sum = 0, fixed = 0, rowH = 0;
                int[] nat = new int[n], least = new int[n];
                for (int i = 0; i < n; i++) {
                    View v = getChildAt(i);
                    LayoutParams lp = v.getLayoutParams();
                    if (v instanceof TextView && v.getTag() instanceof Float) {
                        ((TextView) v).setTextSize(TypedValue.COMPLEX_UNIT_PX, (Float) v.getTag());
                        ((TextView) v).setMaxLines(1);
                    }
                    v.measure(MeasureSpec.UNSPECIFIED, lp.height > 0 ? MeasureSpec.makeMeasureSpec(lp.height, MeasureSpec.EXACTLY) : MeasureSpec.UNSPECIFIED);
                    nat[i] = v.getMeasuredWidth();
                    if (art(v)) fixed += nat[i];
                    else sum += nat[i];
                }
                int room = w - gap * Math.max(0, n - 1) - fixed;
                boolean squeeze = MeasureSpec.getMode(wSpec) != MeasureSpec.UNSPECIFIED && sum > room;
                int[] even = squeeze ? evenWidths(room) : null;
                int total = 0;
                boolean fits = true;
                for (int i = 0; i < n; i++) {
                    View v = getChildAt(i);
                    LayoutParams lp = v.getLayoutParams();
                    int cw = !squeeze || art(v) ? nat[i] : even != null ? even[i] : (int) ((long) nat[i] * Math.max(0, room) / sum);
                    if (squeeze && !art(v) && v instanceof TextView) {
                        TextView t = (TextView) v;
                        least[i] = t.getMinWidth();
                        t.setMinWidth(0);
                        fits &= fitLabel(t, cw, lp.height > 0 ? lp.height : Integer.MAX_VALUE);
                    }
                    v.measure(MeasureSpec.makeMeasureSpec(cw, MeasureSpec.EXACTLY),
                            lp.height > 0 ? MeasureSpec.makeMeasureSpec(lp.height, MeasureSpec.EXACTLY) : MeasureSpec.UNSPECIFIED);
                    total += cw;
                    rowH = Math.max(rowH, v.getMeasuredHeight());
                }
                if (fits && !cut()) {
                    total += gap * Math.max(0, n - 1);
                    int mode = MeasureSpec.getMode(wSpec);
                    setMeasuredDimension(mode == MeasureSpec.EXACTLY ? w : mode == MeasureSpec.UNSPECIFIED ? total : Math.min(total, w), rowH);
                    return;
                }
                wrapped = true;
                int texts = 0, textW = 0, artW = 0, textH = 0, artH = 0;
                for (int i = 0; i < n; i++) if (!art(getChildAt(i))) texts++;
                int textRoom = w - gap * Math.max(0, texts - 1);
                for (int i = 0; i < n; i++) {
                    View v = getChildAt(i);
                    LayoutParams lp = v.getLayoutParams();
                    if (art(v)) {
                        artW += (artW > 0 ? gap : 0) + v.getMeasuredWidth();
                        artH = Math.max(artH, v.getMeasuredHeight());
                        continue;
                    }
                    int cw = (int) Math.min(nat[i], (long) nat[i] * Math.max(0, textRoom) / sum);
                    if (v instanceof TextView) fitLabel((TextView) v, cw, lp.height > 0 ? lp.height : Integer.MAX_VALUE);
                    v.measure(MeasureSpec.makeMeasureSpec(cw, MeasureSpec.EXACTLY),
                            lp.height > 0 ? MeasureSpec.makeMeasureSpec(lp.height, MeasureSpec.EXACTLY) : MeasureSpec.UNSPECIFIED);
                    textW += (textW > 0 ? gap : 0) + cw;
                    textH = Math.max(textH, v.getMeasuredHeight());
                }
                if (!cut()) {
                    setMeasuredDimension(MeasureSpec.getMode(wSpec) == MeasureSpec.EXACTLY ? w : Math.min(w, Math.max(textW, artW)),
                            textH + (artH > 0 ? gap + artH : 0));
                    return;
                }
                wrapped = false;
                stacked = true;
                stack(nat, least, w);
                return;
            }
            boolean free = MeasureSpec.getMode(wSpec) == MeasureSpec.UNSPECIFIED;
            int x = 0, rowH = 0, h = 0;
            for (int i = 0; i < getChildCount(); i++) {
                View v = getChildAt(i);
                LayoutParams lp = v.getLayoutParams();
                v.measure(free ? MeasureSpec.UNSPECIFIED : MeasureSpec.makeMeasureSpec(w, MeasureSpec.AT_MOST),
                        lp.height > 0 ? MeasureSpec.makeMeasureSpec(lp.height, MeasureSpec.EXACTLY) : MeasureSpec.UNSPECIFIED);
                int cw = v.getMeasuredWidth();
                if (!free && x > 0 && x + gap + cw > w) {
                    h += rowH + gap;
                    x = 0;
                    rowH = 0;
                }
                x += (x > 0 ? gap : 0) + cw;
                rowH = Math.max(rowH, v.getMeasuredHeight());
            }
            setMeasuredDimension(free ? x : w, h + rowH);
        }

        private void stack(int[] nat, int[] least, int w) {
            int n = nat.length, high = 0;
            float[] text = new float[n], pad = new float[n];
            for (int i = 0; i < n; i++) {
                pad[i] = nat[i];
                if (!label(getChildAt(i))) continue;
                OutlinedText t = (OutlinedText) getChildAt(i);
                t.setMinWidth(least[i]);
                t.setTextSize(TypedValue.COMPLEX_UNIT_PX, baseSize(t));
                pad[i] = t.getCompoundPaddingLeft() + t.getCompoundPaddingRight();
                text[i] = 2 + textWidth(t, gameFont(t), base(t));
            }
            for (int[] row : ButtonGrid.rows(text, pad, ONE_ROW, w, gap)) {
                int gaps = gap * (row[1] - row[0] - 1), wide = gaps, rowH = 0;
                float texts = 0, pads = 0;
                for (int i = row[0]; i < row[1]; i++) {
                    wide += nat[i];
                    texts += text[i];
                    pads += pad[i];
                }
                for (int i = row[0]; i < row[1]; i++) {
                    View v = getChildAt(i);
                    int cw = wide <= w ? nat[i] : (int) (pad[i] + text[i] * (w - gaps - pads) / Math.max(1, texts)), h = v.getLayoutParams().height;
                    v.measure(MeasureSpec.makeMeasureSpec(cw, MeasureSpec.EXACTLY), h > 0 ? MeasureSpec.makeMeasureSpec(h, MeasureSpec.EXACTLY) : MeasureSpec.UNSPECIFIED);
                    rowH = Math.max(rowH, v.getMeasuredHeight());
                }
                high += (high > 0 ? gap : 0) + rowH;
            }
            setMeasuredDimension(w, high);
        }

        static boolean fitLabel(TextView t, int w, int h) {
            if (!(t.getTag() instanceof Float)) t.setTag(t.getTextSize());
            float base = (Float) t.getTag(), step = Math.max(0.5f, base / 40);
            float min = Math.min(base, TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, 12, t.getResources().getDisplayMetrics()));
            int room = Math.max(1, w - t.getCompoundPaddingLeft() - t.getCompoundPaddingRight());
            int high = h - t.getCompoundPaddingTop() - t.getCompoundPaddingBottom();
            TextPaint p = new TextPaint(t.getPaint());
            for (float s = base; s >= min; s -= step) {
                p.setTextSize(s);
                StaticLayout l = StaticLayout.Builder.obtain(t.getText(), 0, t.getText().length(), p, room).build();
                if (l.getLineCount() <= 1 && l.getHeight() <= high) {
                    t.setMaxLines(1);
                    t.setTextSize(TypedValue.COMPLEX_UNIT_PX, s);
                    return true;
                }
            }
            return false;
        }

        private boolean label(View v) { return v instanceof OutlinedText && !art(v); }

        private boolean gameFont(OutlinedText t) { return t.fit > 0 && GameFont.covers(t.getText().toString()); }

        private float baseSize(OutlinedText t) {
            if (!(t.getTag() instanceof Float)) t.setTag(t.getTextSize());
            return (Float) t.getTag();
        }

        private float textWidth(OutlinedText t, boolean game, float size) {
            String s = t.getText().toString();
            if (game) return GameFont.width(s) * size;
            TextPaint p = new TextPaint(t.getPaint());
            p.setTextSize(size);
            return p.measureText(s);
        }

        private int[] evenWidths(int room) {
            int n = getChildCount();
            float[] text = new float[n];
            int[] pad = new int[n];
            for (int i = 0; i < n; i++) {
                View v = getChildAt(i);
                if (art(v)) continue;
                if (!label(v)) return null;
                OutlinedText t = (OutlinedText) v;
                boolean game = gameFont(t);
                text[i] = textWidth(t, game, game ? t.getMeasuredHeight() * t.fit / GameFont.cellHeight() : baseSize(t));
                pad[i] = t.getCompoundPaddingLeft() + t.getCompoundPaddingRight();
            }
            return DialogLook.widths(text, pad, room);
        }

        private float base(OutlinedText t) { return gameFont(t) ? t.getMeasuredHeight() * t.fit / GameFont.cellHeight() : baseSize(t); }

        private int room(OutlinedText t) { return t.getMeasuredWidth() - t.getCompoundPaddingLeft() - t.getCompoundPaddingRight() - 1; }

        private boolean cut() {
            for (int i = 0; i < getChildCount(); i++) {
                if (!label(getChildAt(i))) continue;
                OutlinedText t = (OutlinedText) getChildAt(i);
                float least = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, 12, getResources().getDisplayMetrics());
                if (textWidth(t, gameFont(t), base(t)) * Math.min(1, least / baseSize(t)) > room(t)) return true;
            }
            return false;
        }

        private void sameSize() {
            float game = Float.MAX_VALUE, sys = Float.MAX_VALUE;
            float least = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, 12, getResources().getDisplayMetrics());
            boolean[] games = new boolean[getChildCount()];
            for (int i = 0; i < getChildCount(); i++) {
                if (!label(getChildAt(i))) continue;
                OutlinedText t = (OutlinedText) getChildAt(i);
                games[i] = gameFont(t);
                float base = base(t);
                float size = DialogLook.labelSize(base, room(t), textWidth(t, games[i], base), least / baseSize(t));
                while (!games[i] && size > least && textWidth(t, false, size) > room(t)) size -= 0.5f;
                if (games[i]) game = Math.min(game, size);
                else sys = Math.min(sys, size);
            }
            if (game < Float.MAX_VALUE && sys < Float.MAX_VALUE) {
                float same = game * GameFont.cellHeight() * PLAIN_SIZE;
                for (int i = 0; i < getChildCount(); i++)
                    if (label(getChildAt(i)) && !games[i]) same = shrunk((OutlinedText) getChildAt(i), same, room((OutlinedText) getChildAt(i)));
                sys = Math.max(sys, same);
            }
            for (int i = 0; i < getChildCount(); i++) {
                if (!label(getChildAt(i))) continue;
                OutlinedText t = (OutlinedText) getChildAt(i);
                if (games[i]) t.gameFontScale = game;
                else {
                    t.setTextSize(TypedValue.COMPLEX_UNIT_PX, sys);
                    t.setMaxLines(1);
                    t.setEllipsize(android.text.TextUtils.TruncateAt.END);
                    t.measure(MeasureSpec.makeMeasureSpec(t.getMeasuredWidth(), MeasureSpec.EXACTLY),
                            MeasureSpec.makeMeasureSpec(t.getMeasuredHeight(), MeasureSpec.EXACTLY));
                }
            }
        }

        private static boolean art(View v) { return v instanceof TextView && ((TextView) v).getText().length() == 0; }

        @Override
        protected void onLayout(boolean changed, int l, int t, int r, int b) {
            if (wrapped) {
                layoutRow(true, layoutRow(false, 0, r - l), r - l);
                return;
            }
            int w = r - l, i = 0, y = 0;
            while (i < getChildCount()) {
                int j = i, rowW = 0, rowH = 0;
                while (j < getChildCount()) {
                    int cw = getChildAt(j).getMeasuredWidth();
                    if (j > i && !oneRow() && rowW + gap + cw > w) break;
                    rowW += (j > i ? gap : 0) + cw;
                    rowH = Math.max(rowH, getChildAt(j).getMeasuredHeight());
                    j++;
                }
                int x = centre ? (w - rowW) / 2 : w - rowW;
                for (int k = i; k < j; k++) {
                    View v = getChildAt(k);
                    v.layout(x, y, x + v.getMeasuredWidth(), y + v.getMeasuredHeight());
                    x += v.getMeasuredWidth() + gap;
                }
                y += rowH + gap;
                i = j;
            }
        }

        private int layoutRow(boolean arts, int y, int w) {
            int rowW = 0, rowH = 0;
            for (int i = 0; i < getChildCount(); i++) {
                View v = getChildAt(i);
                if (art(v) != arts) continue;
                rowW += (rowW > 0 ? gap : 0) + v.getMeasuredWidth();
                rowH = Math.max(rowH, v.getMeasuredHeight());
            }
            int x = centre ? (w - rowW) / 2 : w - rowW;
            for (int i = 0; i < getChildCount(); i++) {
                View v = getChildAt(i);
                if (art(v) != arts) continue;
                v.layout(x, y, x + v.getMeasuredWidth(), y + v.getMeasuredHeight());
                x += v.getMeasuredWidth() + gap;
            }
            return y + rowH + gap;
        }
    }

    static final int OPTION_TEXT = 0xFF2E3D47, OPTION_HINT = 0xFF5E6B73;

    private static final java.util.Map<Integer, android.graphics.Bitmap> bitmaps = new java.util.HashMap<>();

    static synchronized android.graphics.Bitmap bitmap(Context c, int id) {
        return bitmaps.computeIfAbsent(id, k -> android.graphics.BitmapFactory.decodeResource(c.getResources(), k));
    }

    static void drawFit(Canvas canvas, android.graphics.Bitmap b, float cx, float cy, float size, Paint p) {
        float k = size / Math.max(b.getWidth(), b.getHeight()), w = b.getWidth() * k / 2, h = b.getHeight() * k / 2;
        canvas.drawBitmap(b, null, new RectF(cx - w, cy - h, cx + w, cy + h), p);
    }

    static Drawable optionArrow(boolean left) { return new Glyph(GameFont.POP, left ? BACK_GLYPH : NEXT_GLYPH, MenuArt.LABEL, MenuArt.LABEL); }

    static float cursorOut(float seconds) { return 0.5f + 0.5f * (float) Math.sin(seconds * 2 * Math.PI / CURSOR_PERIOD); }

    static final float CURSOR_PERIOD = 0.8f, CURSOR_SIZE = 0.42f, CURSOR_SWING = 0.12f;

    static final class CursorCorners extends Drawable {
        private final MenuArt.Pacer pacer = new MenuArt.Pacer(this::invalidateSelf);

        @Override
        public void draw(Canvas canvas) {
            RectF b = new RectF(getBounds());
            float size = (b.width() < 2 * b.height() ? 0.7f * b.height() : Math.min(b.height(), b.width() / 3)) * CURSOR_SIZE, out = size * CURSOR_SWING * cursorOut(android.os.SystemClock.uptimeMillis() / 1000f);
            for (int i = 0; i < 4; i++) {
                android.graphics.Bitmap tex = GameIcons.get(GameIcons.CURSOR[i]);
                if (tex == null) continue;
                float in = size * CURSOR_SWING - out, x = i % 2 == 0 ? b.left + in : b.right - size - in, y = i < 2 ? b.top + in : b.bottom - size - in;
                canvas.drawBitmap(tex, null, new RectF(x, y, x + size, y + size), ART);
            }
            pacer.next();
        }

        @Override public void setAlpha(int alpha) {}
        @Override public void setColorFilter(ColorFilter cf) {}
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    static boolean textCut(TextView t) {
        if (t instanceof OutlinedText && ((OutlinedText) t).fontScale() > 0) return false;
        Layout l = t.getLayout();
        int max = t.getMaxLines();
        return l != null && t.getText().length() > 0 && (max > 0 && l.getLineCount() > max || l.getEllipsisCount(l.getLineCount() - 1) > 0
                || t.getHeight() > 0 && l.getHeight() > t.getHeight() - t.getExtendedPaddingTop() - t.getExtendedPaddingBottom());
    }

    static final class OutlinedText extends TextView implements TextAhead.Text {
        int outline = CYAN_DARK;
        android.content.res.ColorStateList outlines;
        float gameFontScale, fit;

        OutlinedText(Context c) { super(c); }

        private float fitScale(int h) {
            return fit > 0 && getText().length() > 0 && GameFont.covers(getText().toString()) ? h * fit / GameFont.cellHeight() : 0;
        }

        @Override
        protected void onMeasure(int wSpec, int hSpec) {
            super.onMeasure(wSpec, hSpec);
            float k = fitScale(getMeasuredHeight());
            if (k <= 0 || MeasureSpec.getMode(wSpec) == MeasureSpec.EXACTLY) return;
            int want = Math.round(GameFont.width(getText().toString()) * k) + getCompoundPaddingLeft() + getCompoundPaddingRight();
            setMeasuredDimension(resolveSize(Math.min(getMaxWidth(), Math.max(want, getSuggestedMinimumWidth())), wSpec), getMeasuredHeight());
        }

        float textWidth(String s, int h) {
            float k = fit > 0 && !s.isEmpty() && GameFont.covers(s) ? h * fit / GameFont.cellHeight() : 0;
            return k > 0 ? GameFont.width(s) * k : getPaint().measureText(s);
        }

        String shown() {
            String s = getText().toString();
            if (gameFontScale <= 0) return s;
            boolean ja = getResources().getConfiguration().getLocales().get(0).getLanguage().equals("ja");
            String dots = ja && GameFont.covers("\u2026") ? "\u2026" : GameFont.covers("...") ? "..." : "";
            return DialogLook.cut(s, (getWidth() - getCompoundPaddingLeft() - getCompoundPaddingRight()) / gameFontScale, dots, GameFont::width);
        }

        float fontScale() {
            float scale = gameFontScale > 0 ? gameFontScale : fitScale(getHeight());
            if (scale > 0 && gameFontScale <= 0)
                scale = Math.min(scale, (getWidth() - getCompoundPaddingLeft() - getCompoundPaddingRight()) / GameFont.width(getText().toString()));
            return scale;
        }

        private float textTop(Layout layout) {
            int room = getHeight() - getExtendedPaddingTop() - getExtendedPaddingBottom() - layout.getHeight();
            int g = getGravity() & Gravity.VERTICAL_GRAVITY_MASK;
            return getExtendedPaddingTop() + (room <= 0 || g == Gravity.TOP ? 0 : g == Gravity.BOTTOM ? room : room / 2f);
        }

        RectF[] parts() {
            RectF[] p = new RectF[3];
            Drawable[] d = getCompoundDrawables();
            for (int i = 0; i <= 2; i += 2) {
                if (d[i] == null) continue;
                android.graphics.Rect r = d[i].getBounds();
                float x = i == 0 ? getPaddingLeft() : getWidth() - getPaddingRight() - r.width(), y = (getHeight() - r.height()) / 2f;
                p[i] = new RectF(x, y, x + r.width(), y + r.height());
            }
            if (getText().length() == 0) return p;
            int l = getCompoundPaddingLeft(), r = getCompoundPaddingRight();
            float scale = fontScale();
            if (scale > 0) {
                float w = GameFont.width(shown()) * scale, h = GameFont.cellHeight() * scale;
                float x = l + (getWidth() - l - r - w) / 2, y = (getHeight() - h) / 2;
                p[1] = new RectF(x, y, x + w, y + h);
            } else if (getLayout() != null) {
                Layout layout = getLayout();
                float top = textTop(layout);
                p[1] = new RectF(l + layout.getLineLeft(0), top + layout.getLineTop(0), l + layout.getLineRight(0), top + layout.getLineBottom(0));
            }
            return p;
        }

        private int edge() { return outlines != null ? outlines.getColorForState(getDrawableState(), outline) : outline; }

        @Override
        public void ahead(java.util.List<Runnable> work) {
            if (getText().length() == 0 || getWidth() == 0) return;
            float k = fontScale();
            if (!(k > 0)) return;
            String s = shown();
            int ink = getCurrentTextColor(), edge = edge();
            if (GameFont.kept(GameFont.shown(s), s, ink, edge, 0, k) == null) work.add(() -> GameFont.label(s, ink, edge, k));
        }

        @Override
        protected void onDraw(Canvas canvas) {
            canvas.save();
            canvas.translate(getScrollX(), getScrollY());
            int edge = edge();
            RectF[] p = parts();
            Drawable[] d = getCompoundDrawables();
            for (int i = 0; i <= 2; i += 2) {
                if (p[i] == null) continue;
                canvas.save();
                canvas.translate(p[i].left, p[i].top);
                d[i].draw(canvas);
                canvas.restore();
            }
            float scale = fontScale();
            Layout layout = getLayout();
            if (scale > 0) {
                String text = shown();
                GameFont.draw(canvas, GameFont.label(text, getCurrentTextColor(), edge, scale), p[1].left - GameFont.labelLeft(text) * scale, p[1].top, ART);
            } else if (layout != null) {
                TextPaint tp = getPaint();
                canvas.translate(getCompoundPaddingLeft(), textTop(layout));
                tp.setStyle(Paint.Style.STROKE);
                tp.setStrokeJoin(Paint.Join.ROUND);
                tp.setStrokeWidth(getTextSize() * 0.16f);
                tp.setColor(edge);
                layout.draw(canvas);
                tp.setStyle(Paint.Style.FILL);
                tp.setColor(getCurrentTextColor());
                layout.draw(canvas);
            }
            canvas.restore();
        }
    }
}
