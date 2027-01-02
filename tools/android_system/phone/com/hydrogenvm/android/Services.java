package com.hydrogenvm.android;

import android.app.IApplicationThread;
import android.app.IServiceConnection;
import android.app.Notification;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Binder;
import android.os.IBinder;
import android.os.RemoteException;
import java.util.ArrayList;
import java.util.HashMap;

/** The parts of apps that work without a screen (android.app.Service). */
abstract class Services extends Messages {
    private static final class Record extends Binder {
        ServiceInfo info;
        ComponentName name;
        boolean started;
        int count;   // of the starts
        final ArrayList<Binding> bindings = new ArrayList<Binding>();
    }
    private static final class Binding {
        Intent intent;
        IBinder given;
        boolean published;
        final ArrayList<IServiceConnection> to = new ArrayList<IServiceConnection>();
    }
    private final HashMap<ComponentName, Record> running = new HashMap<ComponentName, Record>();

    private Record running(Intent intent, String type, boolean make) throws RemoteException {
        final ServiceInfo info = Phone.packages.service(intent, type);
        if (info == null) return null;
        final ComponentName name = new ComponentName(info.packageName, info.name);
        Record r = running.get(name);
        if (r == null && make) {
            r = new Record();
            r.info = info;
            r.name = name;
            running.put(name, r);
            app.scheduleCreateService(r, info, Phone.compatibility());
        }
        return r;
    }
    private void endUnlessNeeded(Record r) throws RemoteException {
        if (r.started || !r.bindings.isEmpty()) return;
        running.remove(r.name);
        app.scheduleStopService(r);
    }

    @Override public synchronized ComponentName startService(IApplicationThread caller, Intent service, String type) throws RemoteException {
        final Record r = running(service, type, true);
        if (r == null) return null;
        r.started = true;
        app.scheduleServiceArgs(r, false, ++r.count, 0, new Intent(service));
        return r.name;
    }
    @Override public synchronized int stopService(IApplicationThread caller, Intent service, String type) throws RemoteException {
        final Record r = running(service, type, false);
        if (r == null) return 0;
        r.started = false;
        endUnlessNeeded(r);
        return 1;
    }
    @Override public synchronized boolean stopServiceToken(ComponentName name, IBinder token, int start) throws RemoteException {
        final Record r = running.get(name);
        if (r == null || r != token || start >= 0 && start != r.count) return false;
        r.started = false;
        endUnlessNeeded(r);
        return true;
    }
    @Override public synchronized int bindService(IApplicationThread caller, IBinder token, Intent service, String type, IServiceConnection connection, int flags) throws RemoteException {
        final Record r = running(service, type, (flags & Context.BIND_AUTO_CREATE) != 0);
        if (r == null) return 0;
        for (Binding one : r.bindings) {
            if (!one.intent.filterEquals(service)) continue;
            one.to.add(connection);
            if (one.published) connection.connected(r.name, one.given);
            return 1;
        }
        final Binding made = new Binding();
        made.intent = new Intent(service);
        made.to.add(connection);
        r.bindings.add(made);
        app.scheduleBindService(r, made.intent, false);
        return 1;
    }
    @Override public synchronized void publishService(IBinder token, Intent intent, IBinder service) throws RemoteException {
        final Record r = (Record) token;
        for (Binding one : r.bindings) {
            if (!one.intent.filterEquals(intent)) continue;
            one.given = service;
            one.published = true;
            if (service != null) for (IServiceConnection to : one.to) to.connected(r.name, service);
        }
    }
    @Override public synchronized boolean unbindService(IServiceConnection connection) throws RemoteException {
        for (Record r : new ArrayList<Record>(running.values()))
            for (Binding one : r.bindings) {
                boolean found = false;
                for (int i = one.to.size(); --i >= 0; ) if (one.to.get(i).asBinder() == connection.asBinder()) { one.to.remove(i); found = true; }
                if (!found) continue;
                if (one.to.isEmpty()) {
                    r.bindings.remove(one);
                    app.scheduleUnbindService(r, one.intent);
                    endUnlessNeeded(r);
                }
                return true;
            }
        return false;
    }
    @Override public synchronized IBinder peekService(Intent service, String type) throws RemoteException {
        final Record r = running(service, type, false);
        if (r != null) for (Binding one : r.bindings) if (one.intent.filterEquals(service)) return one.given;
        return null;
    }
    @Override public void unbindFinished(IBinder token, Intent service, boolean again) {}
    @Override public void serviceDoneExecuting(IBinder token, int type, int start, int result) {}
    @Override public void setServiceForeground(ComponentName name, IBinder token, int id, Notification notification, boolean keep) {}   // nothing here is ever stopped for want of memory
}
