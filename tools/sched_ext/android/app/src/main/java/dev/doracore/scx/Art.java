// SPDX-License-Identifier: GPL-2.0-only
package dev.doracore.scx;

import android.content.Context;
import android.graphics.*;
import android.view.View;

/** Scalable line icons and the dashboard illustration. */
final class Art extends View {
    private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final String kind;
    private final int color;
    private final RectF r = new RectF();
    private final Path path = new Path();

    Art(Context c) {
        this(c, "logo", Color.WHITE);
    }

    Art(Context c, String kind, int color) {
        super(c);
        this.kind = kind;
        this.color = color;
    }

    private void line(Canvas c, float... a) {
        for (int i = 2; i < a.length; i += 2) c.drawLine(a[i - 2], a[i - 1], a[i], a[i + 1], p);
    }

    private void rect(Canvas c, float a, float b, float x, float y, float rad) {
        r.set(a, b, x, y);
        c.drawRoundRect(r, rad, rad, p);
    }

    private void chip(Canvas c) {
        rect(c, 5, 5, 19, 19, 3);
        rect(c, 9, 9, 15, 15, 1);
        for (int i = 8; i <= 16; i += 4) {
            line(c, i, 2, i, 5);
            line(c, i, 19, i, 22);
            line(c, 2, i, 5, i);
            line(c, 19, i, 22, i);
        }
    }

    @Override
    protected void onDraw(Canvas c) {
        float scale = Math.min(getWidth(), getHeight()) / 24f;
        c.translate(getWidth() * .5f, getHeight() * .5f);
        c.scale(scale, scale);
        c.translate(-12, -12);
        p.setStyle(Paint.Style.STROKE);
        p.setStrokeCap(Paint.Cap.ROUND);
        p.setStrokeJoin(Paint.Join.ROUND);
        p.setStrokeWidth(1.75f);
        p.setColor(color);
        switch (kind) {
            case "home" -> {
                rect(c, 3, 3, 10, 10, 2);
                rect(c, 14, 3, 21, 10, 2);
                rect(c, 3, 14, 10, 21, 2);
                rect(c, 14, 14, 21, 21, 2);
            }
            case "cpu" -> chip(c);
            case "gpu" -> {
                line(c, 2, 8, 12, 3, 22, 8, 12, 13, 2, 8);
                line(c, 3, 13, 12, 17.5f, 21, 13);
                line(c, 3, 17, 12, 21.5f, 21, 17);
            }
            case "display" -> {
                rect(c, 2, 4, 22, 18, 3);
                line(c, 12, 18, 12, 21);
                line(c, 8, 21, 16, 21);
            }
            case "battery" -> {
                rect(c, 2, 6, 19, 18, 3);
                line(c, 22, 10, 22, 14);
                line(c, 6, 10, 6, 14);
                line(c, 10, 10, 10, 14);
            }
            case "system" -> {
                for (int i = 0; i < 3; i++) {
                    int y = 5 + 7 * i, x = i == 1 ? 8 : 16;
                    line(c, 3, y, x - 3, y);
                    line(c, x + 3, y, 21, y);
                    c.drawCircle(x, y, 2.5f, p);
                }
            }
            case "scx" -> {
                line(c, 2, 13, 6, 13, 9, 4, 14, 20, 17, 11, 22, 11);
            }
            case "arrow" -> line(c, 9, 6, 15, 12, 9, 18);
            case "back" -> {
                line(c, 20, 12, 4, 12);
                line(c, 11, 5, 4, 12, 11, 19);
            }
            case "info" -> {
                c.drawCircle(12, 12, 9, p);
                line(c, 12, 11, 12, 16);
                c.drawPoint(12, 7.5f, p);
            }
            case "refresh" -> {
                c.drawArc(4, 4, 20, 20, -56, 284, false, p);
                line(c, 6, 2, 6, 7, 11, 7);
            }
            case "check" -> line(c, 4, 12, 10, 18, 20, 6);
            case "night" -> {
                Path a = path;
                a.reset();
                a.moveTo(11, 3);
                a.cubicTo(0, 4, 1, 21, 12, 21);
                a.quadTo(19, 21, 21, 13);
                a.cubicTo(15, 17, 7, 10, 11, 3);
                c.drawPath(a, p);
            }
            case "sun" -> {
                c.drawCircle(12, 12, 4, p);
                for (int i = 0; i < 8; i++) {
                    line(c, 12, 2, 12, 4);
                    c.rotate(45, 12, 12);
                }
            }
            case "ram" -> {
                rect(c, 2, 6, 22, 17, 2);
                for (int i = 6; i <= 18; i += 4) {
                    line(c, i, 10, i, 13);
                    line(c, i, 17, i, 20);
                }
            }
            case "key" -> {
                c.drawCircle(8, 9, 5, p);
                line(c, 12, 12, 21, 21, 22, 18);
                line(c, 17, 17, 19, 15);
            }
            case "clock" -> {
                c.drawCircle(12, 12, 9, p);
                line(c, 12, 6, 12, 12, 16, 14);
            }
            case "thermo" -> {
                rect(c, 10, 3, 14, 16, 2);
                c.drawCircle(12, 17, 4, p);
                line(c, 12, 10, 12, 17);
            }
            case "logo" -> {
                p.setStyle(Paint.Style.FILL);
                path.reset();
                path.moveTo(5, 3);
                path.lineTo(13, 3);
                path.cubicTo(26, 3, 22, 21, 10, 21);
                path.lineTo(1, 21);
                path.lineTo(6, 9);
                path.lineTo(11, 9);
                path.lineTo(8, 17);
                path.lineTo(11, 17);
                path.cubicTo(17, 17, 20, 7, 12, 7);
                path.lineTo(3, 7);
                c.drawPath(path, p);
            }
            default -> c.drawCircle(12, 12, 7, p);
        }
    }
}
