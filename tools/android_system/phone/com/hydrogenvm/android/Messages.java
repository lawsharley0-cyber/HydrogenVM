package com.hydrogenvm.android;

import android.app.IActivityManagerDefault;
import android.app.IApplicationThread;
import android.app.PendingIntent;
import android.content.IIntentReceiver;
import android.content.IIntentSender;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ActivityInfo;
import android.os.Bundle;
import android.os.IBinder;
import android.os.RemoteException;
import java.util.ArrayList;
import java.util.LinkedList;
import java.util.List;

/** Broadcasts, and the intents that an app hands out for later (PendingIntent). Every app here belongs to the player, so no permission is asked for. */
abstract class Messages extends IActivityManagerDefault {
    IApplicationThread app;

    private static final class Listener {
        final IIntentReceiver to;
        final IntentFilter filter;
        Listener(IIntentReceiver to, IntentFilter filter) { this.to = to; this.filter = filter; }
    }
    private final ArrayList<Listener> listeners = new ArrayList<Listener>();
    private final ArrayList<Intent> sticky = new ArrayList<Intent>();

    /** One after the other: those of the manifests always, all of them when the broadcast is an ordered one. */
    private static final class Round {
        Intent intent;
        final ArrayList<Object> to = new ArrayList<Object>();   // IIntentReceiver or ActivityInfo
        boolean ordered;
        IIntentReceiver last;
        int code;
        String data;
        Bundle extras;
    }
    private final LinkedList<Round> rounds = new LinkedList<Round>();
    private boolean waiting;

    private static int match(IntentFilter filter, Intent intent, String type) {
        return filter.match(intent.getAction(), type, intent.getScheme(), intent.getData(), intent.getCategories(), "Messages");
    }

    @Override public synchronized Intent registerReceiver(IApplicationThread caller, String who, IIntentReceiver receiver, IntentFilter filter, String permission) throws RemoteException {
        if (receiver != null) listeners.add(new Listener(receiver, filter));
        Intent first = null;
        for (Intent one : sticky) {
            if (match(filter, one, one.getType()) < 0) continue;
            if (first == null) first = one;
            if (receiver != null) receiver.performReceive(new Intent(one), 0, null, null, false, true);
        }
        return first;
    }
    @Override public synchronized void unregisterReceiver(IIntentReceiver receiver) {
        for (int i = listeners.size(); --i >= 0; ) if (listeners.get(i).to.asBinder() == receiver.asBinder()) listeners.remove(i);
    }

    @Override public synchronized int broadcastIntent(IApplicationThread caller, Intent what, String type, IIntentReceiver resultTo, int code, String data, Bundle extras,
            String permission, boolean ordered, boolean stays) throws RemoteException {
        final Intent intent = new Intent(what);
        if (stays) {
            unbroadcastIntent(caller, intent);
            sticky.add(intent);
        }
        final Round round = new Round();
        round.intent = intent;
        round.ordered = ordered;
        round.last = resultTo;
        round.code = code;
        round.data = data;
        round.extras = extras;
        final ArrayList<Integer> places = new ArrayList<Integer>();
        final ArrayList<Object> first = new ArrayList<Object>();
        if (intent.getComponent() == null)
            for (Listener one : listeners)
                if (match(one.filter, intent, type) >= 0 && !first.contains(one.to)) place(first, places, one.to, one.filter.getPriority());
        if (ordered) round.to.addAll(first);
        else for (Object one : first) ((IIntentReceiver) one).performReceive(new Intent(intent), code, data, extras, false, false);
        for (ActivityInfo one : Phone.packages.receivers(intent, type, ordered ? round.to : null, places)) round.to.add(one);
        for (int i = round.to.size(); --i >= 0; ) {
            if (!(round.to.get(i) instanceof ActivityInfo) || Packages.runs(((ActivityInfo) round.to.get(i)).applicationInfo)) continue;
            Phone.missing("a broadcast to another app, " + ((ActivityInfo) round.to.get(i)).name);   // it isn't running
            round.to.remove(i);
        }
        if (round.to.isEmpty() && resultTo == null) return BROADCAST_SUCCESS;
        rounds.add(round);
        if (!waiting) next();
        return BROADCAST_SUCCESS;
    }
    @Override public synchronized void unbroadcastIntent(IApplicationThread caller, Intent intent) {
        for (int i = sticky.size(); --i >= 0; ) if (sticky.get(i).filterEquals(intent)) sticky.remove(i);
    }

    /** Into a list with the highest priority first. */
    static void place(List<Object> in, List<Integer> places, Object one, int priority) {
        int at = places.size();
        while (at > 0 && places.get(at - 1) < priority) --at;
        in.add(at, one);
        places.add(at, priority);
    }

    private void next() throws RemoteException {
        waiting = false;
        while (!rounds.isEmpty() && app != null) {
            final Round round = rounds.getFirst();
            if (round.to.isEmpty()) {
                rounds.removeFirst();
                if (round.last != null) round.last.performReceive(new Intent(round.intent), round.code, round.data, round.extras, false, false);
                continue;
            }
            waiting = true;
            final Object to = round.to.remove(0);
            if (to instanceof ActivityInfo) {
                final ActivityInfo info = (ActivityInfo) to;
                app.scheduleReceiver(new Intent(round.intent).setClassName(info.packageName, info.name), info, Phone.compatibility(), round.code, round.data, round.extras, round.ordered);
            } else {
                ((IIntentReceiver) to).performReceive(new Intent(round.intent), round.code, round.data, round.extras, true, false);
            }
            return;
        }
    }
    @Override public synchronized void finishReceiver(IBinder who, int code, String data, Bundle extras, boolean abort) throws RemoteException {
        if (!waiting || rounds.isEmpty()) return;
        final Round round = rounds.getFirst();
        if (round.ordered) {
            round.code = code;
            round.data = data;
            round.extras = extras;
            if (abort) round.to.clear();
        }
        next();
    }
    /** An app is there now: what has been sent before then goes out. */
    synchronized void attached(IApplicationThread thread) throws RemoteException {
        app = thread;
        if (!waiting) next();
    }

    private final ArrayList<Sender> senders = new ArrayList<Sender>();

    private final class Sender extends IIntentSender.Stub {
        int type, request, flags;
        String from, who;
        IBinder token;
        Intent[] intents;
        String[] types;
        boolean cancelled;

        @Override public int send(int code, Intent more, String moreType, IIntentReceiver finished, String permission) throws RemoteException {
            final Intent intent;
            synchronized (Messages.this) {
                if (cancelled) return START_CANCELED;
                if ((flags & PendingIntent.FLAG_ONE_SHOT) != 0) cancelIntentSender(this);
                intent = new Intent(intents[intents.length - 1]);
            }
            if (more != null) intent.fillIn(more, flags);
            final String kind = moreType != null ? moreType : types == null ? null : types[types.length - 1];
            int answer = 0;
            if (type == INTENT_SENDER_ACTIVITY) {
                for (int i = 0; i + 1 < intents.length; ++i) startActivity(null, new Intent(intents[i]), types == null ? null : types[i], null, 0, null, null, -1, false, false, null, null, false);
                answer = startActivity(null, intent, kind, null, 0, null, null, -1, false, false, null, null, false);
            } else if (type == INTENT_SENDER_BROADCAST) {
                broadcastIntent(null, intent, kind, finished, code, null, null, permission, finished != null, false);
                return 0;
            } else if (type == INTENT_SENDER_SERVICE) {
                startService(null, intent, kind);
            } else {
                Phone.missing("a PendingIntent for an activity's result");
            }
            if (finished != null) finished.performReceive(new Intent(intent), code, null, null, false, false);
            return answer;
        }
    }

    @Override public synchronized IIntentSender getIntentSender(int type, String who, IBinder token, String result, int request, Intent[] intents, String[] types, int flags) {
        final int change = flags & (PendingIntent.FLAG_NO_CREATE | PendingIntent.FLAG_CANCEL_CURRENT | PendingIntent.FLAG_UPDATE_CURRENT);
        final Intent last = intents == null ? null : intents[intents.length - 1];
        for (Sender one : senders) {
            final Intent its = one.intents == null ? null : one.intents[one.intents.length - 1];
            if (one.type != type || one.request != request || one.token != token || !one.from.equals(who) || one.flags != (flags & ~change) || (its == null ? last != null : !its.filterEquals(last))) continue;
            if ((change & PendingIntent.FLAG_CANCEL_CURRENT) != 0) {
                cancelIntentSender(one);
                break;
            }
            if ((change & PendingIntent.FLAG_UPDATE_CURRENT) != 0) {
                one.intents = copies(intents);
                one.types = types;
            }
            return one;
        }
        if ((change & PendingIntent.FLAG_NO_CREATE) != 0) return null;
        final Sender made = new Sender();
        made.type = type;
        made.from = who;
        made.token = token;
        made.who = result;
        made.request = request;
        made.intents = copies(intents);
        made.types = types;
        made.flags = flags & ~change;
        senders.add(made);
        return made;
    }
    /** What a PendingIntent does, to be written down. */
    static final class Sent { int type, request; String intent; }
    Sent sent(PendingIntent one) {
        if (one == null || !(one.getTarget() instanceof Sender)) return null;
        final Sender sender = (Sender) one.getTarget();
        final Sent out = new Sent();
        out.type = sender.type;
        out.request = sender.request;
        out.intent = sender.intents[sender.intents.length - 1].toUri(Intent.URI_INTENT_SCHEME);
        return out;
    }
    private static Intent[] copies(Intent[] of) {
        if (of == null) return null;
        final Intent[] out = new Intent[of.length];
        for (int i = 0; i < out.length; ++i) out[i] = new Intent(of[i]);
        return out;
    }
    @Override public synchronized void cancelIntentSender(IIntentSender sender) {
        ((Sender) sender).cancelled = true;
        senders.remove(sender);
    }
    @Override public String getPackageForIntentSender(IIntentSender sender) { return sender instanceof Sender ? ((Sender) sender).from : null; }
    @Override public boolean isIntentSenderTargetedToPackage(IIntentSender sender) {
        if (!(sender instanceof Sender)) return false;
        for (Intent one : ((Sender) sender).intents) if (one.getPackage() != null && one.getComponent() != null) return false;
        return true;
    }
}
