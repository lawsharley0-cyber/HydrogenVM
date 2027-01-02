package com.hydrogenvm.android;

import android.content.IContentServiceDefault;
import android.database.IContentObserver;
import android.net.Uri;
import android.os.RemoteException;
import java.util.ArrayList;
import java.util.List;

/** Who wants to know when something that a content provider holds changes. */
final class Observers extends IContentServiceDefault {
    private static final class One {
        Uri uri;
        boolean below;
        IContentObserver to;
    }
    private final ArrayList<One> all = new ArrayList<One>();

    @Override public synchronized void registerContentObserver(Uri uri, boolean below, IContentObserver to) {
        final One one = new One();
        one.uri = uri;
        one.below = below;
        one.to = to;
        all.add(one);
    }
    @Override public synchronized void unregisterContentObserver(IContentObserver to) {
        for (int i = all.size(); --i >= 0; ) if (all.get(i).to.asBinder() == to.asBinder()) all.remove(i);
    }
    @Override public void notifyChange(Uri uri, IContentObserver from, boolean alsoItself, boolean sync) throws RemoteException {
        final ArrayList<IContentObserver> told = new ArrayList<IContentObserver>();
        synchronized (this) {
            for (One one : all) {
                final boolean itself = from != null && one.to.asBinder() == from.asBinder();
                if (concerns(one, uri) && (!itself || alsoItself)) told.add(one.to);
            }
        }
        for (IContentObserver to : told) to.onChange(from != null && to.asBinder() == from.asBinder());
    }
    /** What is changed is what they asked for, above it, or below it if they want that too. */
    private static boolean concerns(One one, Uri changed) {
        if (one.uri.getAuthority() == null || !one.uri.getAuthority().equals(changed.getAuthority())) return false;
        final List<String> wanted = one.uri.getPathSegments(), now = changed.getPathSegments();
        final int both = Math.min(wanted.size(), now.size());
        return wanted.subList(0, both).equals(now.subList(0, both)) && (now.size() <= wanted.size() || one.below);
    }
}
