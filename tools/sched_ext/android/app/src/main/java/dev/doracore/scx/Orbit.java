// SPDX-License-Identifier: GPL-2.0-only
package dev.doracore.scx;

import android.content.Context;
import android.graphics.*;
import android.view.View;

/** The large dial represents actual occupied memory, not CPU load. */
final class Orbit extends View {
    private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();
    private float ratio;

    Orbit(Context context) {
        super(context);
    }

    void used(float f) {
        ratio = Math.max(0, Math.min(f, 1));
        invalidate();
    }

    @Override
    protected void onDraw(Canvas c) {
        float u = Math.min(getWidth(), getHeight()) / 132f;
        c.translate(getWidth() / 2f, getHeight() / 2f);
        c.scale(u, u);
        p.setStrokeCap(Paint.Cap.ROUND);
        p.setStyle(Paint.Style.STROKE);
        for (int i = 0; i < 60; i++) {
            p.setColor(i < 60 * ratio ? 0xffbaf5e3 : 0x42ffffff);
            p.setStrokeWidth(2.25f);
            c.drawLine(0, -58, 0, i % 5 == 0 ? -48 : -52, p);
            c.rotate(6);
        }
        rect.set(-43, -43, 43, 43);
        p.setColor(0x45ffffff);
        p.setStrokeWidth(1);
        c.drawOval(rect, p);
        p.setStyle(Paint.Style.FILL);
        p.setTextAlign(Paint.Align.CENTER);
        p.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        p.setTextSize(23);
        p.setColor(Color.WHITE);
        c.drawText(Math.round(100 * ratio) + "%", 0, 3, p);
        p.setTextSize(10);
        p.setColor(0xffc4d3f8);
        c.drawText("RAM", 0, 19, p);
    }
}
