package android.webkit;

/** HydrogenVM: what a program asks of its pages. Nothing reads it: see WebView. */
public class WebSettings {
    public static final int LOAD_DEFAULT = -1, LOAD_NORMAL = 0, LOAD_CACHE_ELSE_NETWORK = 1, LOAD_NO_CACHE = 2, LOAD_CACHE_ONLY = 3;
    public enum LayoutAlgorithm { NORMAL, SINGLE_COLUMN, NARROW_COLUMNS, TEXT_AUTOSIZING }

    private boolean script, zoom, file = true, content = true, storage, images = true, windows, database;
    private String agent = "Mozilla/5.0 (Linux; Android 4.0.4; HydrogenVM)";
    private int cache = LOAD_DEFAULT, textZoom = 100;

    public void setJavaScriptEnabled(boolean on) { script = on; }
    public boolean getJavaScriptEnabled() { return script; }
    public void setJavaScriptCanOpenWindowsAutomatically(boolean on) { windows = on; }
    public boolean getJavaScriptCanOpenWindowsAutomatically() { return windows; }
    public void setSupportMultipleWindows(boolean on) { windows = on; }
    public void setBuiltInZoomControls(boolean on) { zoom = on; }
    public boolean getBuiltInZoomControls() { return zoom; }
    public void setDisplayZoomControls(boolean on) {}
    public void setSupportZoom(boolean on) { zoom = on; }
    public void setAllowFileAccess(boolean on) { file = on; }
    public boolean getAllowFileAccess() { return file; }
    public void setAllowContentAccess(boolean on) { content = on; }
    public boolean getAllowContentAccess() { return content; }
    public void setAllowFileAccessFromFileURLs(boolean on) {}
    public void setAllowUniversalAccessFromFileURLs(boolean on) {}
    public void setBlockNetworkLoads(boolean on) {}
    public void setBlockNetworkImage(boolean on) {}
    public void setLoadsImagesAutomatically(boolean on) { images = on; }
    public boolean getLoadsImagesAutomatically() { return images; }
    public void setDomStorageEnabled(boolean on) { storage = on; }
    public boolean getDomStorageEnabled() { return storage; }
    public void setDatabaseEnabled(boolean on) { database = on; }
    public boolean getDatabaseEnabled() { return database; }
    public void setDatabasePath(String path) {}
    public void setAppCacheEnabled(boolean on) {}
    public void setAppCachePath(String path) {}
    public void setGeolocationEnabled(boolean on) {}
    public void setMediaPlaybackRequiresUserGesture(boolean on) {}
    public void setMixedContentMode(int mode) {}
    public void setCacheMode(int mode) { cache = mode; }
    public int getCacheMode() { return cache; }
    public void setTextZoom(int percent) { textZoom = percent; }
    public int getTextZoom() { return textZoom; }
    public void setDefaultTextEncodingName(String name) {}
    public void setDefaultFontSize(int size) {}
    public void setUseWideViewPort(boolean on) {}
    public void setLoadWithOverviewMode(boolean on) {}
    public void setLayoutAlgorithm(LayoutAlgorithm how) {}
    public void setSaveFormData(boolean on) {}
    public void setSavePassword(boolean on) {}
    public void setNeedInitialFocus(boolean on) {}
    public void setUserAgentString(String text) { agent = text; }
    public String getUserAgentString() { return agent; }
}
