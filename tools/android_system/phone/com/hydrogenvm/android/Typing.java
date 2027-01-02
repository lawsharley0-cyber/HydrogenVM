package com.hydrogenvm.android;

import android.app.IServiceConnection;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.os.Binder;
import android.os.IBinder;
import android.os.RemoteException;
import android.os.ResultReceiver;
import android.view.WindowManager.LayoutParams;
import android.view.inputmethod.*;
import com.android.internal.view.*;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;

/** Between text fields and the keyboard, which is one of Android's own apps and starts when something is typed for the first time
 *  (Android's InputMethodManagerService, for one keyboard). */
final class Typing extends IInputMethodManagerDefault {
    private final IBinder token = new Binder();
    private List<InputMethodInfo> keyboards;
    private IInputMethod keyboard;
    private IInputMethodSession session;
    private boolean starting, wanted, clear, forced;   // clear: asked for by name, not only because a field was touched
    private int count = 1;
    private ResultReceiver answer;

    private IInputMethodClient client;
    private IInputContext connection, context;
    private EditorInfo field;
    private IBinder window;

    @Override public synchronized List<InputMethodInfo> getInputMethodList() {
        if (keyboards != null) return keyboards;
        keyboards = new ArrayList<InputMethodInfo>();
        for (ResolveInfo one : Phone.packages.queryIntentServices(new Intent(InputMethod.SERVICE_INTERFACE), null, PackageManager.GET_META_DATA)) {
            if (!Packages.runs(one.serviceInfo.applicationInfo)) continue;
            try {
                keyboards.add(new InputMethodInfo(Phone.context(), one));
            } catch (Exception bad) { android.util.Log.w("Typing", "not a keyboard: " + one.serviceInfo.name, bad); }
        }
        return keyboards;
    }
    @Override public List<InputMethodInfo> getEnabledInputMethodList() { return getInputMethodList(); }

    /** Its layout for the phone's language, or the English one. */
    private static InputMethodSubtype layout(InputMethodInfo of) {
        final String full = Locale.getDefault().toString(), language = Locale.getDefault().getLanguage();
        InputMethodSubtype best = null;
        int how = 0;
        for (int i = 0; i < of.getSubtypeCount(); ++i) {
            final InputMethodSubtype one = of.getSubtypeAt(i);
            if (!one.getMode().equals("keyboard")) continue;
            final int fits = one.getLocale().equals(full) ? 4 : one.getLocale().equals(language) ? 3 : one.getLocale().startsWith(language + "_") ? 2 : one.getLocale().equals("en_US") ? 1 : 0;
            if (fits <= how) continue;
            how = fits;
            best = one;
        }
        return best;
    }
    @Override public List<InputMethodSubtype> getEnabledInputMethodSubtypeList(InputMethodInfo of, boolean implicit) {
        final InputMethodInfo which = of != null ? of : getInputMethodList().isEmpty() ? null : getInputMethodList().get(0);
        final InputMethodSubtype one = which == null ? null : layout(which);
        return one == null ? Collections.<InputMethodSubtype>emptyList() : Collections.singletonList(one);
    }
    @Override public InputMethodSubtype getCurrentInputMethodSubtype() { return getInputMethodList().isEmpty() ? null : layout(getInputMethodList().get(0)); }
    @Override public List getShortcutInputMethodsAndSubtypes() { return Collections.emptyList(); }

    /** The program on the screen; there is one. */
    synchronized void client(IInputMethodClient one, IInputContext its) {
        client = one;
        connection = its;
        try {
            client.setActive(true);
        } catch (RemoteException itself) {}
    }

    /** The keyboard, started if it isn't there yet. */
    private boolean start() throws RemoteException {
        if (session != null) return true;
        if (starting || getInputMethodList().isEmpty()) return false;
        starting = true;
        ++count;   // who asks now gets this number, and InputMethodManager takes only the keyboard that comes with the same
        final ComponentName name = keyboards.get(0).getComponent();
        Phone.activities.bindService(null, null, new Intent(InputMethod.SERVICE_INTERFACE).setComponent(name), null, new IServiceConnection.Stub() {
            @Override public void connected(ComponentName its, IBinder service) throws RemoteException {
                keyboard = IInputMethod.Stub.asInterface(service);
                keyboard.attachToken(token);
                keyboard.createSession(new IInputMethodCallback.Stub() {
                    @Override public void finishedEvent(int number, boolean handled) {}
                    @Override public void sessionCreated(IInputMethodSession made) throws RemoteException { ready(made); }
                });
            }
        }, Context.BIND_AUTO_CREATE);
        return false;
    }
    private synchronized void ready(IInputMethodSession made) throws RemoteException {
        session = made;
        keyboard.setSessionEnabled(made, true);
        keyboard.bindInput(new InputBinding(null, connection.asBinder(), android.os.Process.myUid(), android.os.Process.myPid()));
        if (field != null) keyboard.startInput(context, field);
        client.onBindMethod(new InputBindResult(made, keyboards.get(0).getId(), count));
        if (wanted) keyboard.showSoftInput(0, answer);
        answer = null;
    }

    @Override public synchronized InputBindResult startInput(IInputMethodClient from, IInputContext to, EditorInfo its, int control) throws RemoteException {
        context = to;
        field = its;
        if (to == null && session == null || getInputMethodList().isEmpty()) return null;
        final String id = keyboards.get(0).getId();
        if (!start()) return new InputBindResult(null, id, count);
        if ((control & InputMethodManager.CONTROL_START_INITIAL) != 0) keyboard.startInput(to, its);
        else keyboard.restartInput(to, its);
        return new InputBindResult(session, id, count);
    }
    @Override public synchronized void finishInput(IInputMethodClient from) {}   // the next field starts anew

    @Override public synchronized InputBindResult windowGainedFocus(IInputMethodClient from, IBinder its, int control, int mode, int flags, EditorInfo editor, IInputContext to) throws RemoteException {
        if (window == its) return editor == null ? null : startInput(from, to, editor, control);
        window = its;
        final boolean forward = (mode & LayoutParams.SOFT_INPUT_IS_FORWARD_NAVIGATION) != 0, text = (control & InputMethodManager.CONTROL_WINDOW_IS_TEXT_EDITOR) != 0;
        boolean show = false;
        switch (mode & LayoutParams.SOFT_INPUT_MASK_STATE) {
            case LayoutParams.SOFT_INPUT_STATE_UNSPECIFIED:
                if (!text || (mode & LayoutParams.SOFT_INPUT_MASK_ADJUST) != LayoutParams.SOFT_INPUT_ADJUST_RESIZE) {
                    if (LayoutParams.mayUseInputMethod(flags)) hide(InputMethodManager.HIDE_NOT_ALWAYS, null);
                } else show = forward;
                break;
            case LayoutParams.SOFT_INPUT_STATE_HIDDEN: if (forward) hide(0, null); break;
            case LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN: hide(0, null); break;
            case LayoutParams.SOFT_INPUT_STATE_VISIBLE: show = forward; break;
            case LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE: show = true; break;
        }
        final InputBindResult out = editor == null ? null : startInput(from, to, editor, control);
        if (show) show(InputMethodManager.SHOW_IMPLICIT, null);
        return out;
    }

    private boolean show(int flags, ResultReceiver told) throws RemoteException {
        wanted = true;
        if ((flags & InputMethodManager.SHOW_IMPLICIT) == 0) clear = true;
        if ((flags & InputMethodManager.SHOW_FORCED) != 0) clear = forced = true;
        if (start()) keyboard.showSoftInput(0, told);
        else answer = told;
        return true;
    }
    private boolean hide(int flags, ResultReceiver told) throws RemoteException {
        if ((flags & InputMethodManager.HIDE_IMPLICIT_ONLY) != 0 && (clear || forced) || forced && (flags & InputMethodManager.HIDE_NOT_ALWAYS) != 0) return false;
        final boolean was = wanted;
        wanted = clear = forced = false;
        if (was && session != null) keyboard.hideSoftInput(0, told);
        return was;
    }
    @Override public synchronized boolean showSoftInput(IInputMethodClient from, int flags, ResultReceiver told) throws RemoteException { return show(flags, told); }
    @Override public synchronized boolean hideSoftInput(IInputMethodClient from, int flags, ResultReceiver told) throws RemoteException { return hide(flags, told); }
    @Override public synchronized void showMySoftInput(IBinder its, int flags) throws RemoteException { show(flags, null); }
    @Override public synchronized void hideMySoftInput(IBinder its, int flags) throws RemoteException { hide(flags, null); }
    @Override public void setImeWindowStatus(IBinder its, int state, int back) throws RemoteException { Phone.bar.setImeWindowStatus(its, state, back); }
    @Override public void updateStatusIcon(IBinder its, String from, int icon) {}
    @Override public boolean setInputMethodEnabled(String id, boolean enabled) { return true; }   // there is one, and it stays
}
