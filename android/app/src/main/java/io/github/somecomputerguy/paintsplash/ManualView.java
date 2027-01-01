package io.github.somecomputerguy.paintsplash;

import android.annotation.SuppressLint;
import android.app.Dialog;
import android.content.Context;
import android.graphics.Color;
import android.net.Uri;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.FrameLayout;

import java.io.ByteArrayInputStream;
import java.nio.charset.StandardCharsets;

/**
 * The game's own electronic manual over the game, on the GamePad's display when it has one. The pages come out of the
 * game copy (ManualBook) and nothing else is loaded: no network, no files. Touch works as on the GamePad; with a
 * controller the d-pad picks a link or scrolls, the sticks scroll, and the menus' two buttons select and go back.
 */
final class ManualView {
    private static final String HOST = "manual.invalid", ROOT = "https://" + HOST + "/";
    private static final int PAGE_WIDTH = 854;
    private static final String KEYS = """
            (function () {
              if (window.psMove) return;
              var at = null, W = innerWidth, H = innerHeight;
              function box(e) { return e.getBoundingClientRect(); }
              function links() {
                return [].filter.call(document.querySelectorAll('a[href], [onclick], [tabindex], [id^="touch"]'), function (e) {
                  var b = box(e), s = getComputedStyle(e);
                  return b.width > 0 && b.height > 0 && s.visibility != 'hidden' && s.opacity != 0;
                });
              }
              function mark(e) {
                if (at) at.style.outline = '';
                at = e;
                e.style.outline = '5px solid #1ea0e6';
                e.scrollIntoView({block: 'nearest'});
              }
              window.psMove = function (dx, dy) {
                var a = at && at.isConnected ? box(at) : null, best = null, least = 1e9;
                if (!a || a.width == 0 || a.bottom <= 0 || a.top >= H)
                  a = {left: dx < 0 ? W : 0, right: dx < 0 ? W : 0, top: dy < 0 ? H : 0, bottom: dy < 0 ? H : 0};
                links().forEach(function (e) {
                  if (e == at) return;
                  var b = box(e), x = (b.left + b.right - a.left - a.right) / 2, y = (b.top + b.bottom - a.top - a.bottom) / 2;
                  var along = dx ? x * dx : y * dy, off = Math.abs(dx ? y : x);
                  if (along < 4 || off > along * 3 + (dx ? 20 : W) || b.top > H + 120 || b.bottom < -120) return;
                  if (along + off * 2 < least) { least = along + off * 2; best = e; }
                });
                if (best) mark(best);
                else if (dy) scrollBy(0, dy * 160);
              };
              window.psPress = function () { if (at && at.isConnected) at.click(); };
            })();""";

    private final MainActivity activity;
    private final ManualBook book;
    private final FrameLayout root;
    private final Dialog dialog;
    private final WebView web;
    private boolean backDown, scrolling;
    private float speed;
    private int hatX, hatY;

    /** Opens over `drc`, the window of the GamePad's own display, else (null) over the main one. `closed`
     *  runs once it is gone, also with its display. Throws a RuntimeException on a device without a WebView */
    ManualView(MainActivity a, ManualBook b, String page, FrameLayout drc, Runnable closed) {
        activity = a;
        book = b;
        Context c = drc != null ? drc.getContext() : a;
        web = new WebView(c);
        setUp();
        root = new FrameLayout(c) {
            @Override public boolean dispatchKeyEvent(KeyEvent e) { return key(e) || super.dispatchKeyEvent(e); }
            @Override public boolean dispatchGenericMotionEvent(MotionEvent e) { return motion(e) || super.dispatchGenericMotionEvent(e); }
        };
        root.setBackgroundColor(Color.BLACK);
        root.addView(web, new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER_HORIZONTAL));
        root.addOnLayoutChangeListener((v, l, t, r, bottom, ol, ot, or, ob) -> {
            int w = Math.min(r - l, (bottom - t) * 16 / 9);
            if (web.getLayoutParams().width == w) return;
            web.getLayoutParams().width = w;
            v.post(web::requestLayout);
        });
        GameUi.OutlinedText close = GameUi.barButton(c, a.getString(R.string.receiver_close), v -> {
            MenuSounds.play(a, MenuSounds.CANCEL);
            close();
        });
        close.setSoundEffectsEnabled(false);
        web.setSoundEffectsEnabled(false);
        close.setTextSize(15);
        FrameLayout.LayoutParams at = new FrameLayout.LayoutParams(GameUi.px(c, 88), GameUi.px(c, 36), Gravity.RIGHT | Gravity.TOP);
        at.setMargins(0, GameUi.px(c, 8), GameUi.px(c, 8), 0);
        root.addView(close, at);
        root.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
            @Override public void onViewAttachedToWindow(View v) {}

            @Override
            public void onViewDetachedFromWindow(View v) {
                if (dialog != null) MainActivity.dialogGone(dialog);
                closed.run();
                web.destroy();
            }
        });
        web.loadUrl(ROOT + page);
        dialog = drc != null ? null : new Dialog(a, android.R.style.Theme_Black_NoTitleBar_Fullscreen);
        if (drc != null) drc.addView(root, new FrameLayout.LayoutParams(-1, -1));
        else open();
    }

    private void open() {
        dialog.setContentView(root);
        Window w = dialog.getWindow();
        w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        WindowInsetsController bars = w.getInsetsController();
        if (bars != null) {
            bars.hide(WindowInsets.Type.systemBars());
            bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
        dialog.show();
        MainActivity.dialogShown(dialog);
    }

    void close() {
        if (dialog != null) dialog.dismiss();
        else if (root.getParent() != null) ((ViewGroup) root.getParent()).removeView(root);
    }

    @SuppressLint("SetJavaScriptEnabled")
    private void setUp() {
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setUseWideViewPort(true);
        s.setLoadWithOverviewMode(true);
        s.setTextZoom(100);
        s.setAllowContentAccess(false);
        s.setBlockNetworkLoads(true);
        s.setSafeBrowsingEnabled(false);
        s.setCacheMode(WebSettings.LOAD_NO_CACHE);
        web.setNetworkAvailable(false);
        web.setFocusable(false);
        web.setBackgroundColor(Color.BLACK);
        web.setWebViewClient(new WebViewClient() {
            @Override
            public WebResourceResponse shouldInterceptRequest(WebView v, WebResourceRequest r) { return answer(r.getUrl()); }

            @Override
            public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) { return !HOST.equals(r.getUrl().getHost()); }

            @Override
            public void onPageFinished(WebView v, String url) { v.evaluateJavascript(KEYS, null); }

            @Override
            public boolean onRenderProcessGone(WebView v, android.webkit.RenderProcessGoneDetail d) {
                close();
                return true;
            }
        });
    }

    private WebResourceResponse answer(Uri u) {
        String path = HOST.equals(u.getHost()) && u.getPath() != null ? u.getPath().substring(1) : "";
        byte[] b = book.get(path);
        if (b == null) return new WebResourceResponse("text/plain", null, 404, "Not Found", java.util.Map.of(), new ByteArrayInputStream(new byte[0]));
        String type = ManualBook.type(path);
        boolean text = type.startsWith("text/");
        if (type.equals("text/html"))
            b = new String(b, StandardCharsets.UTF_8).replaceFirst("(<meta name=\"viewport\" content=)\"[^\"]*\"", "$1\"width=" + PAGE_WIDTH + "\"")
                    .getBytes(StandardCharsets.UTF_8);
        return new WebResourceResponse(type, text ? "utf-8" : null, new ByteArrayInputStream(b));
    }

    boolean key(KeyEvent e) {
        int code = e.getKeyCode();
        if (code == KeyEvent.KEYCODE_VOLUME_UP || code == KeyEvent.KEYCODE_VOLUME_DOWN || code == KeyEvent.KEYCODE_VOLUME_MUTE) return false;
        boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        KeyEvent k = InputMapper.pageKey(activity.prefs, e, true);
        if (k == null) return true;
        switch (k.getKeyCode()) {
            case KeyEvent.KEYCODE_BACK, KeyEvent.KEYCODE_ESCAPE -> {
                if (!down && backDown) back();
                backDown = down;
            }
            case KeyEvent.KEYCODE_DPAD_CENTER, KeyEvent.KEYCODE_ENTER -> {
                if (down && e.getRepeatCount() == 0) web.evaluateJavascript("psPress()", null);
            }
            case KeyEvent.KEYCODE_DPAD_UP -> move(down, 0, -1);
            case KeyEvent.KEYCODE_DPAD_DOWN -> move(down, 0, 1);
            case KeyEvent.KEYCODE_DPAD_LEFT -> move(down, -1, 0);
            case KeyEvent.KEYCODE_DPAD_RIGHT -> move(down, 1, 0);
            default -> {}
        }
        return true;
    }

    private void back() {
        if (web.canGoBack()) web.goBack();
        else close();
    }

    private void move(boolean go, int dx, int dy) { if (go) web.evaluateJavascript("psMove(" + dx + "," + dy + ")", null); }

    boolean motion(MotionEvent e) {
        if (!e.isFromSource(InputDevice.SOURCE_JOYSTICK)) return false;
        int x = Math.round(e.getAxisValue(MotionEvent.AXIS_HAT_X)), y = Math.round(e.getAxisValue(MotionEvent.AXIS_HAT_Y));
        if (x != hatX) move(x != 0, x, 0);
        if (y != hatY) move(y != 0, 0, y);
        hatX = x;
        hatY = y;
        float left = e.getAxisValue(MotionEvent.AXIS_Y), right = e.getAxisValue(MotionEvent.AXIS_RZ);
        speed = Math.abs(left) > Math.abs(right) ? left : right;
        if (Math.abs(speed) < 0.25f) speed = 0;
        if (speed != 0 && !scrolling) {
            scrolling = true;
            scroll();
        }
        return true;
    }

    private void scroll() {
        scrolling = speed != 0 && root.isAttachedToWindow();
        if (!scrolling) return;
        web.evaluateJavascript("scrollBy(0," + Math.round(speed * 14) + ")", null);
        web.postOnAnimation(this::scroll);
    }
}
