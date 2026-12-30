package com.hydrogenvm.android;

import android.graphics.*;
import android.graphics.drawable.Drawable;

/** Icons of the launcher that Android 4 had none for, drawn in its manner. */
final class HoloIcon extends Drawable {
    private final String name;
    private final Paint pen = new Paint(Paint.ANTI_ALIAS_FLAG);

    /** Android 4's own icon where it had one (see AndroidArt/android-NOTICE.txt), else one of these. */
    static Drawable of(android.content.Context context, String name) {
        int id;
        switch (name) {
            case "Apps": id = R.drawable.holo_allapps; break;
            case "Phone": id = R.drawable.holo_phone; break;
            case "Contacts": id = R.drawable.holo_contacts; break;
            case "Messages": id = R.drawable.holo_messages; break;
            case "Browser": id = R.drawable.holo_browser; break;
            case "Camera": id = R.drawable.holo_camera; break;
            case "Gallery": id = R.drawable.holo_photos; break;
            case "Music": id = R.drawable.holo_music; break;
            case "Settings": id = R.drawable.holo_settings; break;
            default: return new HoloIcon(name);
        }
        return context.getDrawable(id);
    }

    HoloIcon(String name) { this.name = name; }

    private Paint fill(int top, int bottom) {
        pen.setStyle(Paint.Style.FILL);
        pen.setShader(new LinearGradient(0, 6, 0, 90, top, bottom, Shader.TileMode.CLAMP));
        return pen;
    }
    private Paint flat(int color) { pen.setShader(null); pen.setStyle(Paint.Style.FILL); pen.setColor(color); return pen; }
    private Paint line(int color, float width) {
        flat(color); pen.setStyle(Paint.Style.STROKE); pen.setStrokeWidth(width); pen.setStrokeCap(Paint.Cap.ROUND); return pen;
    }

    @Override public void draw(Canvas c) {
        Rect box = getBounds();
        c.save();
        c.translate(box.left, box.top);
        c.scale(box.width() / 96f, box.height() / 96f);   // everything below is on a sheet of 96 by 96
        final int ice = 0xff8adcf7, deep = 0xff1487b4;
        switch (name) {
            case "Lock":
                c.drawArc(28, 8, 68, 64, 180, 180, false, line(0xffd0d4d8, 9));
                c.drawRoundRect(16, 42, 80, 90, 6, 6, fill(ice, deep));
                c.drawCircle(48, 62, 7, flat(0xff07344f));
                c.drawRect(45, 62, 51, 78, pen);
                break;
            case "Import": {
                fill(0xffb8e56a, 0xff4f8a10);
                Path arrow = new Path();
                arrow.moveTo(37, 8); arrow.lineTo(59, 8); arrow.lineTo(59, 38); arrow.lineTo(78, 38); arrow.lineTo(48, 68); arrow.lineTo(18, 38); arrow.lineTo(37, 38); arrow.close();
                c.drawPath(arrow, pen);
                c.drawRect(12, 78, 84, 88, pen);
                break;
            }
            case "Recent":
                c.drawCircle(48, 48, 40, fill(0xff2b3136, 0xff0e1113));
                c.drawCircle(48, 48, 40, line(0xff33b5e5, 5));
                c.drawLine(48, 48, 48, 24, line(Color.WHITE, 5)); c.drawLine(48, 48, 64, 56, pen);
                break;
            case "Tools":
                c.drawRoundRect(8, 30, 88, 84, 5, 5, fill(0xff7a8792, 0xff343c43));
                c.drawRoundRect(32, 16, 64, 38, 5, 5, line(0xffaab4bc, 6));
                c.drawRect(8, 52, 88, 57, flat(0xff20262a));
                c.drawRect(41, 47, 55, 64, flat(0xff33b5e5));
                break;
        }
        c.restore();
    }
    @Override public void setAlpha(int alpha) {}
    @Override public void setColorFilter(ColorFilter filter) {}
    @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
}
