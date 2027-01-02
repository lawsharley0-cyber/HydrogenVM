package android.webkit;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.util.AttributeSet;
import android.view.Gravity;
import android.widget.AbsoluteLayout;
import android.widget.TextView;
import java.util.Map;

/**
 * HydrogenVM has no browser. A program that holds a page beside its game runs; where it shows the page, this says so, and
 * loading one ends with an error, as it does on a phone without a connection.
 */
public class WebView extends AbsoluteLayout {
    private static final String WHY = "Web pages don't open in HydrogenVM.";
    private final WebSettings settings = new WebSettings();
    private WebViewClient client = new WebViewClient();
    private String url;

    public WebView(Context context) { this(context, null); }
    public WebView(Context context, AttributeSet attrs) { this(context, attrs, 0); }
    public WebView(Context context, AttributeSet attrs, int style) {
        super(context, attrs, style);
        setBackgroundColor(Color.WHITE);
        final TextView text = new TextView(context);
        text.setText(WHY);
        text.setTextColor(Color.DKGRAY);
        text.setGravity(Gravity.CENTER);
        addView(text, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT, 0, 0));
    }

    public WebSettings getSettings() { return settings; }
    public void setWebViewClient(WebViewClient client) { this.client = client == null ? new WebViewClient() : client; }
    public void setWebChromeClient(WebChromeClient client) {}
    public void setDownloadListener(DownloadListener listener) {}
    public void addJavascriptInterface(Object object, String name) {}
    public void removeJavascriptInterface(String name) {}

    public void loadUrl(final String url) {
        if (url == null || url.startsWith("javascript:")) return;   // for a page, and there is none
        this.url = url;
        post(new Runnable() { public void run() { client.onReceivedError(WebView.this, WebViewClient.ERROR_CONNECT, WHY, url); } });
    }
    public void loadUrl(String url, Map<String, String> headers) { loadUrl(url); }
    public void postUrl(String url, byte[] data) { loadUrl(url); }
    public void loadData(String data, String type, String encoding) { loadUrl("about:blank"); }
    public void loadDataWithBaseURL(String base, String data, String type, String encoding, String history) { loadUrl(base == null ? "about:blank" : base); }
    public void evaluateJavascript(String script, final ValueCallback<String> result) {
        if (result != null) post(new Runnable() { public void run() { result.onReceiveValue("null"); } });
    }
    public void reload() { loadUrl(url); }
    public void stopLoading() {}
    public boolean canGoBack() { return false; }
    public boolean canGoForward() { return false; }
    public void goBack() {}
    public void goForward() {}
    public void clearHistory() {}
    public void clearCache(boolean files) {}
    public void clearFormData() {}
    public void clearView() {}
    public String getUrl() { return url; }
    public String getOriginalUrl() { return url; }
    public String getTitle() { return null; }
    public Bitmap getFavicon() { return null; }
    public int getProgress() { return 100; }
    public int getContentHeight() { return 0; }
    public void setInitialScale(int percent) {}
    public void setVerticalScrollbarOverlay(boolean on) {}
    public void setHorizontalScrollbarOverlay(boolean on) {}
    public void onPause() {}
    public void onResume() {}
    public void pauseTimers() {}
    public void resumeTimers() {}
    public void destroy() {}
    public static String findAddress(String text) { return null; }   // a street in a text: none is recognized
    public static void setWebContentsDebuggingEnabled(boolean on) {}
}
