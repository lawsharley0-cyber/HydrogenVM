package android.hardware.input;

import android.os.Handler;
import android.view.InputDevice;

/** What the player holds: the screen. */
public final class InputManager {
    public interface InputDeviceListener {
        void onInputDeviceAdded(int id);
        void onInputDeviceRemoved(int id);
        void onInputDeviceChanged(int id);
    }
    public InputDevice getInputDevice(int id) { return InputDevice.getDevice(id); }
    public int[] getInputDeviceIds() { return InputDevice.getDeviceIds(); }
    public void registerInputDeviceListener(InputDeviceListener listener, Handler handler) {}   // it stays the same
    public void unregisterInputDeviceListener(InputDeviceListener listener) {}
}
