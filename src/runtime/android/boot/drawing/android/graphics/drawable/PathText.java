package android.graphics.drawable;

import android.graphics.Path;

/** HydrogenVM: a path from the letters and numbers of SVG ("M4,4h16v16z"), as <vector> has them. */
public final class PathText {
    private final String text;
    private int at;
    private PathText(String text) { this.text = text; }

    public static Path read(String text) {
        final Path path = new Path();
        if (text != null) new PathText(text).into(path);
        return path;
    }

    private boolean more() {   // is a number next?
        while (at < text.length() && (text.charAt(at) <= ' ' || text.charAt(at) == ',')) at++;
        if (at >= text.length()) return false;
        final char c = text.charAt(at);
        return c >= '0' && c <= '9' || c == '-' || c == '+' || c == '.';
    }

    private float number() {
        if (!more()) throw new IllegalArgumentException("Path data: a number is missing at " + at + " of " + text);
        final int from = at++;
        boolean dot = text.charAt(from) == '.', power = false;
        for (; at < text.length(); at++) {
            final char c = text.charAt(at);
            if (c >= '0' && c <= '9') continue;
            if (c == '.' && !dot && !power) dot = true;
            else if ((c == 'e' || c == 'E') && !power) power = true;
            else if (!((c == '-' || c == '+') && (text.charAt(at - 1) | 32) == 'e')) break;
        }
        return Float.parseFloat(text.substring(from, at));
    }

    private boolean flag() {   // one digit, also without a space after it
        if (!more()) throw new IllegalArgumentException("Path data: a flag is missing at " + at + " of " + text);
        return text.charAt(at++) != '0';
    }

    private void into(Path path) {
        float x = 0, y = 0, startX = 0, startY = 0, lastX = 0, lastY = 0;   // the pen, where its line began, the last control point
        char before = 0;
        while (true) {
            final boolean again = more();
            if (at >= text.length()) return;
            char letter = before;
            if (!again) letter = text.charAt(at++);
            else if (before == 'M') letter = 'L';
            else if (before == 'm') letter = 'l';
            final char kind = Character.toUpperCase(letter);
            final boolean near = letter != kind;
            final float fromX = near ? x : 0, fromY = near ? y : 0;
            final char last = Character.toUpperCase(before);
            if (kind != 'Z' && last == 'Z') path.moveTo(x, y);
            switch (kind) {
                case 'M':
                    startX = x = number() + fromX;
                    startY = y = number() + fromY;
                    path.moveTo(x, y);
                    break;
                case 'L':
                    x = number() + fromX;
                    y = number() + fromY;
                    path.lineTo(x, y);
                    break;
                case 'H': path.lineTo(x = number() + fromX, y); break;
                case 'V': path.lineTo(x, y = number() + fromY); break;
                case 'C': case 'S': {
                    float x1 = last == 'C' || last == 'S' ? 2 * x - lastX : x, y1 = last == 'C' || last == 'S' ? 2 * y - lastY : y;
                    if (kind == 'C') {
                        x1 = number() + fromX;
                        y1 = number() + fromY;
                    }
                    lastX = number() + fromX;
                    lastY = number() + fromY;
                    x = number() + fromX;
                    y = number() + fromY;
                    path.cubicTo(x1, y1, lastX, lastY, x, y);
                    break;
                }
                case 'Q': case 'T':
                    if (kind == 'Q') {
                        lastX = number() + fromX;
                        lastY = number() + fromY;
                    } else {
                        final boolean goesOn = last == 'Q' || last == 'T';
                        lastX = goesOn ? 2 * x - lastX : x;
                        lastY = goesOn ? 2 * y - lastY : y;
                    }
                    x = number() + fromX;
                    y = number() + fromY;
                    path.quadTo(lastX, lastY, x, y);
                    break;
                case 'A': {
                    final float rx = number(), ry = number(), turn = number();
                    final boolean large = flag(), sweep = flag();
                    final float toX = number() + fromX, toY = number() + fromY;
                    arc(path, x, y, toX, toY, rx, ry, turn, large, sweep);
                    x = toX;
                    y = toY;
                    break;
                }
                case 'Z':
                    path.close();
                    x = startX;
                    y = startY;
                    break;
                default: throw new IllegalArgumentException("Path data: " + letter + " at " + (at - 1) + " of " + text);
            }
            before = letter;
        }
    }

    /** By the formulas of SVG 1.1, appendix F.6, in curves of a quarter turn at most. */
    private static void arc(Path path, double x0, double y0, double x1, double y1, double a, double b, double degrees, boolean large, boolean sweep) {
        if (x0 == x1 && y0 == y1) return;
        a = Math.abs(a);
        b = Math.abs(b);
        if (a == 0 || b == 0) {
            path.lineTo((float) x1, (float) y1);
            return;
        }
        final double turn = Math.toRadians(degrees), cos = Math.cos(turn), sin = Math.sin(turn);
        final double dx = (x0 - x1) / 2, dy = (y0 - y1) / 2, px = cos * dx + sin * dy, py = cos * dy - sin * dx;
        final double small = px * px / (a * a) + py * py / (b * b);
        if (small > 1) {
            a *= Math.sqrt(small);
            b *= Math.sqrt(small);
        }
        final double under = a * a * py * py + b * b * px * px;
        final double k = Math.sqrt(Math.max(0, (a * a * b * b - under) / under)) * (large == sweep ? -1 : 1);
        final double cx = k * a * py / b, cy = -k * b * px / a;
        final double middleX = cos * cx - sin * cy + (x0 + x1) / 2, middleY = sin * cx + cos * cy + (y0 + y1) / 2;
        final double from = Math.atan2((py - cy) / b, (px - cx) / a);
        double by = Math.atan2((-py - cy) / b, (-px - cx) / a) - from;
        if (sweep && by < 0) by += 2 * Math.PI;
        if (!sweep && by > 0) by -= 2 * Math.PI;
        final int pieces = Math.max(1, (int) Math.ceil(Math.abs(by) / (Math.PI / 2) - 1e-9));
        final double step = by / pieces, pull = 4.0 / 3 * Math.tan(step / 4);
        for (int i = 0; i < pieces; i++) {
            final double one = from + i * step, two = one + step;
            final double ax = a * (Math.cos(one) - pull * Math.sin(one)), ay = b * (Math.sin(one) + pull * Math.cos(one));
            final double bx = a * (Math.cos(two) + pull * Math.sin(two)), by2 = b * (Math.sin(two) - pull * Math.cos(two));
            final double ex = a * Math.cos(two), ey = b * Math.sin(two);
            final boolean end = i == pieces - 1;
            path.cubicTo((float) (cos * ax - sin * ay + middleX), (float) (sin * ax + cos * ay + middleY),
                         (float) (cos * bx - sin * by2 + middleX), (float) (sin * bx + cos * by2 + middleY),
                         (float) (end ? x1 : cos * ex - sin * ey + middleX), (float) (end ? y1 : sin * ex + cos * ey + middleY));
        }
    }
}
