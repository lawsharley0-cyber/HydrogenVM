package com.hydrogenvm.android;

import android.content.ComponentName;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.*;
import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;

/** The installed apps. Their manifests are read by Android's own PackageParser. */
final class Packages extends IPackageManagerDefault {
    private final LinkedHashMap<String, PackageParser.Package> all = new LinkedHashMap<String, PackageParser.Package>();

    void add(String folder) {
        final PackageParser parser = new PackageParser(folder);
        final PackageParser.Package p = parser.parsePackage(new File(folder), folder, Phone.metrics(), 0);
        if (p == null) throw new RuntimeException("The manifest in " + folder + " can't be read: " + parser.getParseError());
        final ApplicationInfo app = p.applicationInfo;
        app.sourceDir = app.publicSourceDir = folder;
        app.dataDir = Phone.data + "/" + p.packageName;
        app.nativeLibraryDir = folder + "/lib";
        app.uid = android.os.Process.myUid();
        new File(app.dataDir).mkdirs();
        all.put(p.packageName, p);
    }

    Intent launchIntent(String folder) {
        for (PackageParser.Package p : all.values())
            if (p.applicationInfo.sourceDir.equals(folder))
                for (PackageParser.Activity a : p.activities)
                    for (PackageParser.ActivityIntentInfo filter : a.intents)
                        if (filter.hasAction(Intent.ACTION_MAIN) && (filter.hasCategory(Intent.CATEGORY_LAUNCHER) || filter.hasCategory(Intent.CATEGORY_HOME)))
                            return new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setComponent(a.getComponentName()).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        throw new RuntimeException("Nothing to open in " + folder);
    }

    private PackageParser.Activity find(List<PackageParser.Activity> in, ComponentName name) {
        for (PackageParser.Activity a : in) if (a.getComponentName().equals(name)) return a;
        return null;
    }

    @Override public PackageInfo getPackageInfo(String name, int flags) {
        return PackageParser.generatePackageInfo(all.get(name), null, flags, 0, 0);
    }
    @Override public ApplicationInfo getApplicationInfo(String name, int flags) { return PackageParser.generateApplicationInfo(all.get(name), flags); }
    @Override public int getPackageUid(String name) { return all.containsKey(name) ? android.os.Process.myUid() : -1; }
    @Override public String[] getPackagesForUid(int uid) { return all.keySet().toArray(new String[all.size()]); }
    @Override public ActivityInfo getActivityInfo(ComponentName name, int flags) {
        final PackageParser.Package p = name == null ? null : all.get(name.getPackageName());
        return p == null ? null : PackageParser.generateActivityInfo(find(p.activities, name), flags);
    }
    @Override public ActivityInfo getReceiverInfo(ComponentName name, int flags) {
        final PackageParser.Package p = name == null ? null : all.get(name.getPackageName());
        return p == null ? null : PackageParser.generateActivityInfo(find(p.receivers, name), flags);
    }
    @Override public int checkPermission(String permission, String name) {
        final PackageParser.Package p = all.get(name);
        return p != null && p.requestedPermissions.contains(permission) ? PackageManager.PERMISSION_GRANTED : PackageManager.PERMISSION_DENIED;
    }
    @Override public boolean hasSystemFeature(String name) { return PackageManager.FEATURE_TOUCHSCREEN.equals(name) || PackageManager.FEATURE_TOUCHSCREEN_MULTITOUCH.equals(name); }
    @Override public int getComponentEnabledSetting(ComponentName name) { return PackageManager.COMPONENT_ENABLED_STATE_DEFAULT; }
    @Override public int getApplicationEnabledSetting(String name) { return PackageManager.COMPONENT_ENABLED_STATE_DEFAULT; }

    @Override public List<ResolveInfo> queryIntentActivities(Intent intent, String type, int flags) {
        final ArrayList<ResolveInfo> out = new ArrayList<ResolveInfo>();
        final ComponentName named = intent.getComponent();
        for (PackageParser.Package p : all.values()) {
            if (intent.getPackage() != null && !intent.getPackage().equals(p.packageName)) continue;
            for (PackageParser.Activity a : p.activities) {
                PackageParser.ActivityIntentInfo by = null;
                int match = 0;
                if (named == null) {
                    for (PackageParser.ActivityIntentInfo filter : a.intents) {
                        final int m = filter.match(intent.getAction(), type, intent.getScheme(), intent.getData(), intent.getCategories(), "Packages");
                        if (m < 0 || (flags & PackageManager.MATCH_DEFAULT_ONLY) != 0 && !filter.hasCategory(Intent.CATEGORY_DEFAULT)) continue;
                        by = filter;
                        match = m;
                        break;
                    }
                    if (by == null) continue;
                } else if (!named.equals(a.getComponentName())) continue;
                final ResolveInfo found = new ResolveInfo();
                found.activityInfo = PackageParser.generateActivityInfo(a, flags);
                found.match = match;
                if (by != null) {
                    found.filter = by;
                    found.priority = by.getPriority();
                    found.isDefault = by.hasDefault;
                    found.labelRes = by.labelRes;
                    found.nonLocalizedLabel = by.nonLocalizedLabel;
                    found.icon = by.icon;
                }
                out.add(found);
            }
        }
        return out;
    }
    @Override public ResolveInfo resolveIntent(Intent intent, String type, int flags) {
        ResolveInfo best = null;
        for (ResolveInfo one : queryIntentActivities(intent, type, flags)) if (best == null || one.priority > best.priority) best = one;
        return best;
    }
}
