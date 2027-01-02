package com.hydrogenvm.android;

import android.os.Environment;
import android.os.Parcelable;
import android.os.storage.IMountServiceDefault;
import android.os.storage.StorageVolume;

/** The memory card: the same folder that games have for theirs. */
final class Storage extends IMountServiceDefault {
    @Override public Parcelable[] getVolumeList() {
        return new Parcelable[] {new StorageVolume(Environment.getExternalStorageDirectory().getPath(), "Memory card", false, true, 0, false, 0)};
    }
    @Override public String getVolumeState(String folder) { return folder.equals(Environment.getExternalStorageDirectory().getPath()) ? Environment.MEDIA_MOUNTED : Environment.MEDIA_REMOVED; }
    @Override public boolean isExternalStorageEmulated() { return true; }
}
