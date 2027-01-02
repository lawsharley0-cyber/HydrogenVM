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
        if (p == null) {
            final String why = "The manifest in " + folder + " can't be read: " + parser.getParseError();
            if (all.isEmpty()) throw new RuntimeException(why);   // the one that is being opened
            android.util.Log.e("Packages", why);                  // a game that the home screen does without
            return;
        }
        if (all.containsKey(p.packageName)) return;   // the one being opened is among the others too
        final ApplicationInfo app = p.applicationInfo;
        app.sourceDir = app.publicSourceDir = folder;
        app.dataDir = Phone.dataOf(p.packageName, all.isEmpty());
        app.nativeLibraryDir = folder + "/lib";
        for (String kind : new String[] {"/armeabi", "/armeabi-v7a"}) if (new File(folder + "/lib" + kind).isDirectory()) app.nativeLibraryDir = folder + "/lib" + kind;
        app.uid = android.os.Process.myUid();
        new File(app.dataDir).mkdirs();
        all.put(p.packageName, p);
    }

    /** What the icons of the player's games open. */
    List<ActivityInfo> games() {
        final ArrayList<ActivityInfo> out = new ArrayList<ActivityInfo>();
        for (ResolveInfo one : queryIntentActivities(new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER), null, 0))
            if (one.activityInfo.applicationInfo.sourceDir.startsWith("/data/app/")) out.add(one.activityInfo);
        return out;
    }

    /** Whether an app's parts work in this program: its own, and those of Android's apps. The player's games have one of their own. */
    static boolean runs(ApplicationInfo app) { return app.packageName.equals(Phone.own) || app.sourceDir.startsWith("/system/"); }

    String named(String folder) {
        for (PackageParser.Package p : all.values()) if (p.applicationInfo.sourceDir.equals(folder)) return p.packageName;
        throw new RuntimeException("No app in " + folder);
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
        final PackageParser.Package p = all.get(name);
        return p == null ? null : PackageParser.generatePackageInfo(p, null, flags, 0, 0);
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
    @Override public ProviderInfo getProviderInfo(ComponentName name, int flags) {
        final PackageParser.Package p = name == null ? null : all.get(name.getPackageName());
        if (p != null) for (PackageParser.Provider one : p.providers) if (one.getComponentName().equals(name)) return PackageParser.generateProviderInfo(one, flags);
        return null;
    }
    @Override public ServiceInfo getServiceInfo(ComponentName name, int flags) {
        final PackageParser.Package p = name == null ? null : all.get(name.getPackageName());
        if (p != null) for (PackageParser.Service s : p.services) if (s.getComponentName().equals(name)) return PackageParser.generateServiceInfo(s, flags);
        return null;
    }
    /** The service that an intent is for, the first that fits when it names none. */
    ServiceInfo service(Intent intent, String type) {
        final List<ResolveInfo> all = queryIntentServices(intent, type, PackageManager.GET_META_DATA);
        return all.isEmpty() ? null : all.get(0).serviceInfo;
    }
    /** The receivers in the manifests that a broadcast is for. They go into `in` by priority if there is one, else into the answer. */
    List<ActivityInfo> receivers(Intent intent, String type, List<Object> in, List<Integer> places) {
        final ArrayList<Object> out = new ArrayList<Object>();
        final ArrayList<Integer> own = new ArrayList<Integer>();
        for (ResolveInfo one : queryIntentReceivers(intent, type, PackageManager.GET_META_DATA)) Messages.place(in != null ? in : out, in != null ? places : own, one.activityInfo, one.priority);
        final ArrayList<ActivityInfo> answer = new ArrayList<ActivityInfo>();
        for (Object one : out) answer.add((ActivityInfo) one);
        return answer;
    }
    /** What an app's content providers are called. */
    List<ProviderInfo> providers(String name) {
        final ArrayList<ProviderInfo> out = new ArrayList<ProviderInfo>();
        for (PackageParser.Provider one : all.get(name).providers) out.add(PackageParser.generateProviderInfo(one, PackageManager.GET_META_DATA));
        return out;
    }
    ProviderInfo provider(String authority) {
        for (PackageParser.Package p : all.values())
            for (PackageParser.Provider one : p.providers)
                for (String its : one.info.authority.split(";")) if (its.equals(authority)) return PackageParser.generateProviderInfo(one, PackageManager.GET_META_DATA);
        return null;
    }
    @Override public ProviderInfo resolveContentProvider(String authority, int flags) { return provider(authority); }
    /** Whether the program may do this: it is the app that runs and Android's own ones, and those ask in their manifests. */
    boolean may(String permission) {
        for (PackageParser.Package p : all.values()) if (runs(p.applicationInfo) && p.requestedPermissions.contains(permission)) return true;
        return false;
    }
    @Override public int checkPermission(String permission, String name) {
        final PackageParser.Package p = all.get(name);
        return p != null && p.requestedPermissions.contains(permission) ? PackageManager.PERMISSION_GRANTED : PackageManager.PERMISSION_DENIED;
    }
    private static final String[] FEATURES = {PackageManager.FEATURE_TOUCHSCREEN, PackageManager.FEATURE_TOUCHSCREEN_MULTITOUCH};
    @Override public boolean hasSystemFeature(String name) { return java.util.Arrays.asList(FEATURES).contains(name); }
    @Override public FeatureInfo[] getSystemAvailableFeatures() {
        final FeatureInfo[] all = new FeatureInfo[FEATURES.length + 1];
        for (int i = 0; i < all.length; i++) all[i] = new FeatureInfo();
        for (int i = 0; i < FEATURES.length; i++) all[i].name = FEATURES[i];
        all[FEATURES.length].reqGlEsVersion = 0x20000;   // the one without a name, as in Activities
        return all;
    }
    @Override public int getComponentEnabledSetting(ComponentName name) { return PackageManager.COMPONENT_ENABLED_STATE_DEFAULT; }
    @Override public int getApplicationEnabledSetting(String name) { return PackageManager.COMPONENT_ENABLED_STATE_DEFAULT; }

    /** Whether an intent is for a part of an app, and by which of its filters. */
    private static ResolveInfo found(Intent intent, String type, int flags, ComponentName name, List<? extends IntentFilter> filters) {
        if (intent.getPackage() != null && !intent.getPackage().equals(name.getPackageName())) return null;
        final ResolveInfo found = new ResolveInfo();
        if (intent.getComponent() != null) return intent.getComponent().equals(name) ? found : null;
        for (IntentFilter one : filters) {
            final PackageParser.IntentInfo filter = (PackageParser.IntentInfo) one;
            final int m = filter.match(intent.getAction(), type, intent.getScheme(), intent.getData(), intent.getCategories(), "Packages");
            if (m < 0 || (flags & PackageManager.MATCH_DEFAULT_ONLY) != 0 && !filter.hasCategory(Intent.CATEGORY_DEFAULT)) continue;
            found.match = m;
            found.filter = filter;
            found.priority = filter.getPriority();
            found.isDefault = filter.hasDefault;
            found.labelRes = filter.labelRes;
            found.nonLocalizedLabel = filter.nonLocalizedLabel;
            found.icon = filter.icon;
            return found;
        }
        return null;
    }
    private List<ResolveInfo> activities(Intent intent, String type, int flags, boolean receivers) {
        final ArrayList<ResolveInfo> out = new ArrayList<ResolveInfo>();
        for (PackageParser.Package p : all.values())
            for (PackageParser.Activity a : receivers ? p.receivers : p.activities) {
                final ResolveInfo found = a.info.enabled ? found(intent, type, flags, a.getComponentName(), a.intents) : null;
                if (found == null) continue;
                found.activityInfo = PackageParser.generateActivityInfo(a, flags);
                out.add(found);
            }
        return out;
    }
    @Override public List<ResolveInfo> queryIntentActivities(Intent intent, String type, int flags) { return activities(intent, type, flags, false); }
    @Override public List<ResolveInfo> queryIntentReceivers(Intent intent, String type, int flags) { return activities(intent, type, flags, true); }
    @Override public List<ResolveInfo> queryIntentServices(Intent intent, String type, int flags) {
        final ArrayList<ResolveInfo> out = new ArrayList<ResolveInfo>();
        for (PackageParser.Package p : all.values())
            for (PackageParser.Service s : p.services) {
                final ResolveInfo found = s.info.enabled ? found(intent, type, flags, s.getComponentName(), s.intents) : null;
                if (found == null) continue;
                found.serviceInfo = PackageParser.generateServiceInfo(s, flags);
                out.add(found);
            }
        return out;
    }
    @Override public ResolveInfo resolveIntent(Intent intent, String type, int flags) {
        ResolveInfo best = null;
        for (ResolveInfo one : queryIntentActivities(intent, type, flags)) if (best == null || one.priority > best.priority) best = one;
        return best;
    }
}
