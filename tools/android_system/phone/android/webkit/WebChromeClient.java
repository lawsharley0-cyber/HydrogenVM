package android.webkit;

import android.graphics.Bitmap;
import android.view.View;

public class WebChromeClient {
    public interface CustomViewCallback { void onCustomViewHidden(); }

    public void onProgressChanged(WebView view, int percent) {}
    public void onReceivedTitle(WebView view, String title) {}
    public void onReceivedIcon(WebView view, Bitmap icon) {}
    public void onShowCustomView(View view, CustomViewCallback callback) {}
    public void onHideCustomView() {}
    public void onCloseWindow(WebView view) {}
}
