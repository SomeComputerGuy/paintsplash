// SPDX-License-Identifier: MPL-2.0
package io.github.somecomputerguy.paintsplash;

import android.app.PendingIntent;
import android.appwidget.AppWidgetManager;
import android.appwidget.AppWidgetProvider;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.widget.RemoteViews;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;

public class GameWidget extends AppWidgetProvider {
    @Override
    public void onUpdate(Context context, AppWidgetManager manager, int[] ids) {
        PendingResult pending = goAsync();
        new Thread(() -> {
            try { manager.updateAppWidget(ids, views(context)); } finally { pending.finish(); }
        }, "game-widget").start();
    }

    static void refresh(Context context) {
        int[] ids = AppWidgetManager.getInstance(context).getAppWidgetIds(new ComponentName(context, GameWidget.class));
        if (ids.length > 0) AppWidgetManager.getInstance(context).updateAppWidget(ids, views(context));
    }

    private static RemoteViews views(Context context) {
        RemoteViews views = new RemoteViews(context.getPackageName(), R.layout.game_widget);
        Folders.loadOnce(context);
        File base = context.getExternalFilesDir(null);
        Bitmap art = icon(new File(Folders.game(base != null ? base : context.getFilesDir()), "meta/iconTex.tga"));
        if (art != null) views.setImageViewBitmap(R.id.game_widget_icon, rounded(art));
        Intent play = new Intent(Intent.ACTION_MAIN).setClass(context, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        views.setOnClickPendingIntent(R.id.game_widget_root, PendingIntent.getActivity(context, 0, play,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT));
        return views;
    }

    private static Bitmap rounded(Bitmap art) {
        final int size = 192;
        Bitmap out = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(out);
        Path round = new Path();
        round.addRoundRect(0, 0, size, size, size * 0.3f, size * 0.3f, Path.Direction.CW);
        canvas.clipPath(round);
        canvas.drawBitmap(art, null, new Rect(0, 0, size, size), new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG));
        return out;
    }

    private static Bitmap icon(File tga) {
        try {
            byte[] data = Files.readAllBytes(tga.toPath());
            if (data.length < 18) return null;
            int idLength = data[0] & 255, colourMapType = data[1] & 255, type = data[2] & 255;
            int width = (data[12] & 255) | (data[13] & 255) << 8, height = (data[14] & 255) | (data[15] & 255) << 8;
            int bits = data[16] & 255, descriptor = data[17] & 255;
            if (colourMapType != 0 || type != 2 || (bits != 24 && bits != 32) || width <= 0 || height <= 0 || width > 1024 || height > 1024)
                return null;
            int bytes = bits / 8, start = 18 + idLength;
            if (data.length < start + width * height * bytes) return null;
            boolean topFirst = (descriptor & 0x20) != 0;
            int[] argb = new int[width * height];
            for (int row = 0; row < height; row++) {
                int target = (topFirst ? row : height - 1 - row) * width;
                for (int x = 0; x < width; x++) {
                    int at = start + (row * width + x) * bytes;
                    int a = bytes == 4 ? data[at + 3] & 255 : 255;
                    argb[target + x] = a << 24 | (data[at + 2] & 255) << 16 | (data[at + 1] & 255) << 8 | data[at] & 255;
                }
            }
            return Bitmap.createBitmap(argb, width, height, Bitmap.Config.ARGB_8888);
        } catch (IOException e) {
            return null;
        }
    }
}
