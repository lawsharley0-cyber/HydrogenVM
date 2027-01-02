package com.hydrogenvm.leave;

import android.app.Activity;
import android.os.Bundle;

/** HydrogenVM's app never gets here: it closes Android instead. On the bench there is nowhere to go but back. */
public class Leave extends Activity {
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        finish();
    }
}
