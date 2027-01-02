package android.webkit;

import java.util.HashMap;
import java.util.Map;

/** HydrogenVM: what a program sets is there until it ends. No page reads it: see WebView. */
public class CookieManager {
    private static final CookieManager ONE = new CookieManager();
    private final Map<String, String> cookies = new HashMap<String, String>();
    private boolean accept = true;

    public static CookieManager getInstance() { return ONE; }
    public synchronized void setAcceptCookie(boolean on) { accept = on; }
    public synchronized boolean acceptCookie() { return accept; }
    public void setAcceptThirdPartyCookies(WebView view, boolean on) {}
    public synchronized void setCookie(String url, String value) {
        if (!accept) return;
        final int end = value.indexOf(';');
        final String one = end < 0 ? value : value.substring(0, end), was = cookies.get(url);
        cookies.put(url, was == null ? one : was + "; " + one);
    }
    public synchronized String getCookie(String url) { return cookies.get(url); }
    public synchronized boolean hasCookies() { return !cookies.isEmpty(); }
    public synchronized void removeAllCookie() { cookies.clear(); }
    public void removeSessionCookie() {}
    public void removeExpiredCookie() {}
    public void flush() {}
}
