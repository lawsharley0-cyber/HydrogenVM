package com.hydrogenvm.android;

import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.*;
import android.graphics.drawable.Drawable;
import android.media.AudioAttributes;
import android.media.AudioManager;
import android.media.MediaPlayer;
import android.net.Uri;
import android.provider.Settings;
import android.widget.ImageView;
import java.io.*;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** Private launcher assets. Picker request numbers identify the target even after rotation. */
final class HomeStyle {
    private static final int WALL = 100, FIRST_ICON = 110, FIRST_SOUND = 150;
    private static final String[] ICONS = {"Phone","Contacts","Messages","Lock","Camera","Gallery",
            "Music","Browser","Import","Recent","Settings","Tools","Apps"};
    private static final String[] EFFECTS = {"Touch","Lock","Unlock","Import finished"};
    static final int TOUCH = 0, LOCK = 1, UNLOCK = 2, IMPORT = 3;
    private static final ExecutorService IO = Executors.newSingleThreadExecutor();
    private final MainActivity owner;
    private final Map<String, ImageView> tiles = new LinkedHashMap<>();
    private final Map<Integer, MediaPlayer> sounds = new LinkedHashMap<>();
    private final File folder;
    private Drawable wall;
    private boolean closed;

    HomeStyle(MainActivity owner) {
        this.owner = owner;
        folder = new File(owner.getFilesDir(), "appearance");
    }

    void remember(String name, ImageView tile) { tiles.put(name, tile); }

    private File file(int slot) {
        String name = slot == WALL ? "wall" : slot >= FIRST_SOUND ? "sound-" + (slot - FIRST_SOUND)
                : "icon-" + ICONS[slot - FIRST_ICON];
        return new File(folder, name);
    }

    private AlertDialog.Builder dialog() {
        return new AlertDialog.Builder(owner, AlertDialog.THEME_HOLO_DARK);
    }

    void customize() {
        dialog().setTitle("Personalize Hydrogen")
            .setItems(new String[]{"Wallpaper","Shortcut icons","Launcher sounds","Help"}, (d,i) -> {
                if (i == 0) edit(WALL, "Wallpaper");
                else if (i == 3) owner.help();
                else {
                    String[] labels = i == 1 ? ICONS : EFFECTS;
                    int first = i == 1 ? FIRST_ICON : FIRST_SOUND;
                    dialog().setTitle(i == 1 ? "Shortcut icons" : "Launcher sounds")
                            .setItems(labels, (menu,index) -> edit(first + index, labels[index])).show();
                }
            }).show();
    }

    private void edit(int slot, String title) {
        boolean audio = slot >= FIRST_SOUND;
        String hint = audio ? "Choose a sound up to 2 MB and " + (slot == FIRST_SOUND ? "1 second." : "5 seconds.")
                : "Choose a picture up to 24 MB. Transparent PNGs keep their shape.";
        AlertDialog.Builder menu = dialog().setTitle(title).setMessage(hint)
                .setPositiveButton("Choose file", (d,w) -> {
                    Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                            .setType(audio ? "audio/*" : "image/*");
                    try { owner.startActivityForResult(pick, slot); }
                    catch (android.content.ActivityNotFoundException e) { owner.flash("Files unavailable"); }
                });
        if (file(slot).isFile()) {
            menu.setNegativeButton("Restore default", (d,w) -> {
                if (file(slot).delete()) {
                    if (audio) removeSound(slot - FIRST_SOUND);
                    if (slot == WALL) { wall = null; owner.appearance(); }
                    else if (!audio) owner.recreate();
                    owner.flash("Default restored");
                } else owner.flash("Couldn’t restore default");
            });
            if (audio) menu.setNeutralButton("Preview", (d,w) -> play(slot - FIRST_SOUND));
        }
        menu.show();
    }

    boolean hasWallpaper() { return wall != null; }

    Drawable background(Drawable fallback) {
        return wall != null && owner.option("customWallpaper") ? wall : fallback;
    }

    void load() {
        if (!folder.isDirectory()) return;
        IO.execute(() -> {
            loadOne(WALL, null);
            for (int i = 0; i < ICONS.length; i++) loadOne(FIRST_ICON + i, null);
            for (int i = 0; i < EFFECTS.length; i++) loadOne(FIRST_SOUND + i, null);
        });
    }

    boolean importChoice(int slot, Uri uri) {
        if (!(slot == WALL || slot >= FIRST_ICON && slot < FIRST_ICON + ICONS.length ||
                slot >= FIRST_SOUND && slot < FIRST_SOUND + EFFECTS.length)) return false;
        IO.execute(() -> loadOne(slot, uri));
        return true;
    }

    private void loadOne(int slot, Uri uri) {
        File target = file(slot);
        if (uri == null && !target.isFile()) return;
        boolean audio = slot >= FIRST_SOUND;
        File temp = null;
        MediaPlayer pending = null;
        try {
            if (uri != null) {
                if (!folder.isDirectory() && !folder.mkdirs()) throw new IOException();
                temp = File.createTempFile("pick", ".tmp", folder);
                try (InputStream in = owner.getContentResolver().openInputStream(uri);
                     OutputStream out = new FileOutputStream(temp)) {
                    if (in == null) throw new IOException();
                    byte[] buffer = new byte[32768];
                    int left = (audio ? 2 : 24) << 20;
                    for (int n; (n = in.read(buffer)) != -1;) {
                        left -= n;
                        if (left < 0) throw new IOException();
                        out.write(buffer, 0, n);
                    }
                }
            }
            File source = temp == null ? target : temp;
            Bitmap picture = null;
            if (audio) {
                pending = new MediaPlayer();
                pending.setAudioAttributes(new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_ASSISTANCE_SONIFICATION)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build());
                pending.setDataSource(source.getPath());
                pending.prepare();
                if (pending.getDuration() <= 0 || pending.getDuration() > (slot == FIRST_SOUND ? 1000 : 5000))
                    throw new IOException();
            } else {
                int limit = slot == WALL ? 2400 : 256;
                picture = ImageDecoder.decodeBitmap(ImageDecoder.createSource(source), (decoder, info, src) -> {
                    int w = info.getSize().getWidth(), h = info.getSize().getHeight();
                    double scale = Math.min(1.0, limit / (double)Math.max(w,h));
                    decoder.setTargetSize(Math.max(1,(int)(w*scale)), Math.max(1,(int)(h*scale)));
                    decoder.setAllocator(ImageDecoder.ALLOCATOR_SOFTWARE);
                });
                if (temp != null) {
                    try (OutputStream out = new FileOutputStream(temp)) {
                        if (!picture.compress(Bitmap.CompressFormat.PNG, 100, out)) throw new IOException();
                    }
                }
            }
            if (temp != null) Files.move(temp.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            Bitmap image = picture;
            MediaPlayer sound = pending;
            pending = null;
            owner.runOnUiThread(() -> {
                if (closed) { if (sound != null) sound.release(); return; }
                if (sound != null) {
                    int cue = slot - FIRST_SOUND;
                    removeSound(cue);
                    sounds.put(cue, sound);
                    if (uri != null) play(cue);
                } else if (slot == WALL) {
                    if (uri != null) owner.getPreferences(0).edit().putBoolean("customWallpaper", true).apply();
                    wall = new Cover(image);
                    owner.appearance();
                } else {
                    ImageView icon = tiles.get(ICONS[slot - FIRST_ICON]);
                    if (icon != null) {
                        icon.setBackground(null);
                        icon.setPadding(0,0,0,0);
                        icon.clearColorFilter();
                        icon.setImageBitmap(image);
                    }
                }
                if (uri != null) owner.flash("Saved");
            });
        } catch (IOException | RuntimeException error) {
            if (uri != null) owner.runOnUiThread(() -> { if (!closed) owner.flash("Cannot use that file"); });
        } finally {
            if (temp != null) temp.delete();
            if (pending != null) pending.release();
        }
    }

    void play(int cue) {
        if (closed || !owner.option("click") ||
                Settings.System.getInt(owner.getContentResolver(), Settings.System.SOUND_EFFECTS_ENABLED,1) == 0) return;
        AudioManager audio = owner.getSystemService(AudioManager.class);
        if (audio == null || audio.getRingerMode() != AudioManager.RINGER_MODE_NORMAL) return;
        MediaPlayer player = sounds.get(cue);
        if (player == null) {
            if (cue == TOUCH) audio.playSoundEffect(AudioManager.FX_KEY_CLICK);
            return;
        }
        try { player.seekTo(0); player.start(); }
        catch (IllegalStateException e) { removeSound(cue); }
    }

    private void removeSound(int key) {
        MediaPlayer old = sounds.remove(key);
        if (old != null) old.release();
    }

    void close() {
        closed = true;
        for (MediaPlayer sound : sounds.values()) sound.release();
        sounds.clear();
    }

    private static final class Cover extends Drawable {
        private final Bitmap image;
        private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);
        Cover(Bitmap image) { this.image = image; }
        @Override public void draw(Canvas canvas) {
            Rect bounds = getBounds();
            float scale = Math.max((float)bounds.width()/image.getWidth(), (float)bounds.height()/image.getHeight());
            float w = image.getWidth()*scale/2, h = image.getHeight()*scale/2;
            float x = bounds.exactCenterX(), y = bounds.exactCenterY();
            canvas.drawBitmap(image,null,new RectF(x-w,y-h,x+w,y+h),paint);
        }
        @Override public void setAlpha(int alpha) { paint.setAlpha(alpha); }
        @Override public void setColorFilter(ColorFilter filter) { paint.setColorFilter(filter); }
        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }
}
