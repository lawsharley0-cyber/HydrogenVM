// HydrogenVM's own: what Throwable.printStackTrace writes into a stream or a writer, line by line as Android's.
package libcore.io;

import java.io.PrintStream;
import java.io.PrintWriter;

public final class Traces {
    private static void append(StringBuilder out, Throwable t, StackTraceElement[] above) {
        StackTraceElement[] places = t.getStackTrace();
        out.append(t).append('\n');
        int common = 0;
        if (above != null)
            while (common < above.length && common < places.length
                    && places[places.length - 1 - common].toString().equals(above[above.length - 1 - common].toString())) common++;
        for (int i = 0; i < places.length - common; i++) out.append("\tat ").append(places[i]).append('\n');
        if (common > 0) out.append("\t... ").append(common).append(" more\n");
        Throwable cause = t.getCause();
        if (cause != null && cause != t) append(out.append("Caused by: "), cause, places);
    }

    private static String text(Throwable t) {
        StringBuilder out = new StringBuilder();
        append(out, t, null);
        return out.toString();
    }

    public static void print(Throwable t, PrintWriter to) { to.print(text(t)); }
    public static void print(Throwable t, PrintStream to) { to.print(text(t)); }
}
