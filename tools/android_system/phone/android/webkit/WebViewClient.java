package android.webkit;

import android.graphics.Bitmap;
import android.view.KeyEvent;

public class WebViewClient {
    public static final int ERROR_UNKNOWN = -1, ERROR_HOST_LOOKUP = -2, ERROR_CONNECT = -6, ERROR_UNSUPPORTED_SCHEME = -10;

    public boolean shouldOverrideUrlLoading(WebView view, String url) { return false; }
    public void onPageStarted(WebView view, String url, Bitmap icon) {}
    public void onPageFinished(WebView view, String url) {}
    public void onLoadResource(WebView view, String url) {}
    public void onReceivedError(WebView view, int code, String description, String url) {}
    public void onScaleChanged(WebView view, float was, float now) {}
    public boolean shouldOverrideKeyEvent(WebView view, KeyEvent event) { return false; }
}
