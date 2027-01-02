package android.content;

import android.content.res.AssetManager;
import android.content.res.Configuration;
import android.content.res.Resources;

/** An app's resources as they are with another configuration (Context.createConfigurationContext). */
final class ConfigurationContext extends ContextWrapper {
    private final Resources resources;
    private Resources.Theme theme;
    private int themeId;

    ConfigurationContext(Context base, Configuration overrides) {
        super(base);
        final Resources now = base.getResources();
        final Configuration wanted = new Configuration(now.getConfiguration());
        wanted.updateFrom(overrides);
        if (wanted.equals(now.getConfiguration())) {
            resources = now;
            return;
        }
        final AssetManager assets = new AssetManager();
        assets.addAssetPath(base.getPackageResourcePath());
        resources = new Resources(assets, now.getDisplayMetrics(), wanted);
    }
    @Override public Resources getResources() { return resources; }
    @Override public AssetManager getAssets() { return resources.getAssets(); }
    @Override public void setTheme(int id) { themeId = id; theme = null; }
    @Override public Resources.Theme getTheme() {
        if (theme == null) {
            theme = resources.newTheme();
            theme.applyStyle(Resources.selectDefaultTheme(themeId, getApplicationInfo().targetSdkVersion), true);
        }
        return theme;
    }
}
