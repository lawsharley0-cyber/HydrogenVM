package com.hydrogenvm.android;

import android.graphics.*;
import android.graphics.drawable.Drawable;

/** The launcher's own icons, drawn here in the free shapes and blue light of Android 4. The app has no pictures of anyone else's. */
final class HoloIcon extends Drawable {
    private final String name;
    private final Paint pen = new Paint(Paint.ANTI_ALIAS_FLAG);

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
            case "Apps":
                c.drawCircle(48, 48, 43, flat(0x40000000));
                c.drawCircle(48, 48, 43, line(0xe6ffffff, 3.5f));
                for (int i = 0; i < 6; i++) { float x = 27 + i % 3 * 17, y = 35 + i / 3 * 17; c.drawRect(x, y, x + 9, y + 9, flat(Color.WHITE)); }
                break;
            case "Phone": {
                c.rotate(-45, 48, 48);
                fill(ice, deep);
                c.drawRoundRect(8, 42, 32, 68, 8, 8, pen);
                c.drawRoundRect(64, 42, 88, 68, 8, 8, pen);
                Path back = new Path();
                back.moveTo(8, 50); back.cubicTo(14, 20, 82, 20, 88, 50); back.lineTo(64, 50); back.cubicTo(62, 42, 34, 42, 32, 50); back.close();
                c.drawPath(back, pen);
                break;
            }
            case "Contacts":
                c.drawRoundRect(10, 8, 86, 88, 5, 5, fill(0xff4a4f55, 0xff24282c));
                c.drawCircle(48, 38, 16, fill(ice, deep));
                c.drawRoundRect(20, 58, 76, 88, 14, 14, pen);
                break;
            case "Messages": {
                fill(0xffb8e56a, 0xff5b9a14);
                c.drawRoundRect(6, 14, 90, 70, 12, 12, pen);
                Path tail = new Path();
                tail.moveTo(22, 68); tail.lineTo(20, 90); tail.lineTo(46, 68); tail.close();
                c.drawPath(tail, pen);
                for (int i = 0; i < 3; i++) c.drawCircle(30 + 18 * i, 42, 5, flat(Color.WHITE));
                break;
            }
            case "Lock":
                c.drawArc(28, 8, 68, 64, 180, 180, false, line(0xffd0d4d8, 9));
                c.drawRoundRect(16, 42, 80, 90, 6, 6, fill(ice, deep));
                c.drawCircle(48, 62, 7, flat(0xff07344f));
                c.drawRect(45, 62, 51, 78, pen);
                break;
            case "Camera":
                c.drawCircle(48, 48, 42, fill(0xff5a5f66, 0xff15181b));
                c.drawCircle(48, 48, 41, line(0xffcfd3d6, 4));
                c.drawCircle(48, 48, 25, fill(0xff4aa3dc, 0xff0a1c30));
                c.drawCircle(40, 38, 5, flat(0xccffffff));
                break;
            case "Gallery":
                c.save(); c.rotate(-9, 48, 48); c.drawRect(10, 14, 74, 68, flat(Color.WHITE)); c.restore();
                c.drawRect(18, 24, 90, 84, flat(0x33000000));
                c.drawRect(17, 22, 88, 82, flat(Color.WHITE));
                c.drawRect(22, 27, 83, 77, fill(0xff7fcdf0, 0xff2f8f4a));
                break;
            case "Music":
                c.drawArc(14, 12, 82, 88, 180, 180, false, line(0xffd8dde0, 8));
                fill(0xffffb84d, 0xffe0650c);
                c.drawRoundRect(6, 46, 30, 86, 8, 8, pen);
                c.drawRoundRect(66, 46, 90, 86, 8, 8, pen);
                break;
            case "Browser":
                pen.setShader(new RadialGradient(36, 30, 62, new int[]{0xff9fe0fa, 0xff1275a8, 0xff07344f}, null, Shader.TileMode.CLAMP));
                pen.setStyle(Paint.Style.FILL);
                c.drawCircle(48, 48, 43, pen);
                line(0x99ffffff, 3);
                c.drawOval(30, 5, 66, 91, pen);
                c.drawLine(48, 5, 48, 91, pen); c.drawLine(5, 48, 91, 48, pen);
                c.drawLine(12, 26, 84, 26, pen); c.drawLine(12, 70, 84, 70, pen);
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
            default:   // Settings: three sliders
                c.drawRoundRect(8, 8, 88, 88, 5, 5, fill(0xff55606a, 0xff22282d));
                float[] at = {60, 34, 52};
                for (int i = 0; i < 3; i++) {
                    float x = 27 + 21 * i;
                    c.drawRect(x - 2, 20, x + 2, 76, flat(0xffc0c4c8));
                    c.drawRect(x - 8, at[i] - 6, x + 8, at[i] + 6, flat(0xff33b5e5));
                }
        }
        c.restore();
    }
    @Override public void setAlpha(int alpha) {}
    @Override public void setColorFilter(ColorFilter filter) {}
    @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
}
