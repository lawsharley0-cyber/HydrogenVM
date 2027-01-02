package android.os;

import java.util.Arrays;
import java.util.Locale;

/** The player's languages, the liked ones first (Android 7). This phone has one. */
public final class LocaleList implements Parcelable {
    private static final LocaleList NONE = new LocaleList();
    private final Locale[] list;

    public LocaleList(Locale... list) {
        this.list = list.clone();
        for (Locale one : this.list) if (one == null) throw new NullPointerException("a language is null");
    }

    public static LocaleList getEmptyLocaleList() { return NONE; }
    public static LocaleList getDefault() { return new LocaleList(Locale.getDefault()); }
    public static LocaleList getAdjustedDefault() { return getDefault(); }
    public static void setDefault(LocaleList locales) { Locale.setDefault(locales.get(0)); }

    public static LocaleList forLanguageTags(String tags) {
        if (tags == null || tags.isEmpty()) return NONE;
        String[] parts = tags.split(",");
        Locale[] made = new Locale[parts.length];
        for (int i = 0; i < parts.length; i++) {
            String[] words = parts[i].split("-");
            made[i] = new Locale(words[0], words.length > 1 ? words[words.length - 1] : "");
        }
        return new LocaleList(made);
    }

    public Locale get(int index) { return index >= 0 && index < list.length ? list[index] : null; }
    public boolean isEmpty() { return list.length == 0; }
    public int size() { return list.length; }
    public int indexOf(Locale locale) { return Arrays.asList(list).indexOf(locale); }

    /** The first of the languages that `supported` has too, else the first. */
    public Locale getFirstMatch(String[] supported) {
        for (Locale one : list)
            for (String tag : supported)
                if (tag.split("[-_]")[0].equals(one.getLanguage())) return one;
        return get(0);
    }

    public String toLanguageTags() {
        StringBuilder text = new StringBuilder();
        for (Locale one : list) {
            if (text.length() > 0) text.append(',');
            text.append(one.toString().replace('_', '-'));
        }
        return text.toString();
    }

    @Override public boolean equals(Object other) { return other instanceof LocaleList && Arrays.equals(list, ((LocaleList) other).list); }
    @Override public int hashCode() { return Arrays.hashCode(list); }
    @Override public String toString() { return Arrays.toString(list); }
    @Override public int describeContents() { return 0; }
    @Override public void writeToParcel(Parcel to, int flags) { to.writeString(toLanguageTags()); }

    public static final Parcelable.Creator<LocaleList> CREATOR = new Parcelable.Creator<LocaleList>() {
        @Override public LocaleList createFromParcel(Parcel from) { return forLanguageTags(from.readString()); }
        @Override public LocaleList[] newArray(int size) { return new LocaleList[size]; }
    };
}
