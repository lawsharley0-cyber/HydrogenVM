package com.android.inputmethodcommon;

import android.preference.PreferenceActivity;

/** In Android it adds a list of languages, which here are the iPhone's. */
public abstract class InputMethodSettingsActivity extends PreferenceActivity {
    public void setInputMethodSettingsCategoryTitle(int title) {}
    public void setSubtypeEnablerTitle(int title) {}
}
