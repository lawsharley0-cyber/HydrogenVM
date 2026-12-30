package com.hydrogenvm.android;

import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.*;
import android.graphics.drawable.Drawable;
import android.net.Uri;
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
    private static final int WALL = 100, FIRST_ICON = 110;
    private static final String[] ICONS = {"Phone","Contacts","Messages","Lock","Camera","Gallery",
            "Music","Browser","Import","Recent","Settings","Tools","Apps"};
    private static final ExecutorService IO = Executors.newSingleThreadExecutor();
    private final MainActivity owner;
    private final Map<String, ImageView> tiles = new LinkedHashMap<>();
    private final File folder;
    private Drawable wall;
    private boolean closed;

    HomeStyle(MainActivity owner) {
        this.owner = owner;
        folder = new File(owner.getFilesDir(), "appearance");
    }

    void remember(String name, ImageView tile) { tiles.put(name, tile); }

    private File file(int slot) {
        String name = slot == WALL ? "wall" : "icon-" + ICONS[slot - FIRST_ICON];
        return new File(folder, name);
    }

    private AlertDialog.Builder dialog() {
        return new AlertDialog.Builder(owner, AlertDialog.THEME_HOLO_DARK);
    }

    void customize() {
        dialog().setTitle("Personalize Hydrogen")
            .setItems(new String[]{"Wallpaper","Shortcut icons","Help"}, (d,i) -> {
                if (i == 0) edit(WALL, "Wallpaper");
                else if (i == 2) owner.help();
                else dialog().setTitle("Shortcut icons").setItems(ICONS, (menu,index) -> edit(FIRST_ICON + index, ICONS[index])).show();
            }).show();
    }

    private void edit(int slot, String title) {
        String hint = "Choose a picture up to 24 MB. Transparent PNGs keep their shape.";
        AlertDialog.Builder menu = dialog().setTitle(title).setMessage(hint)
                .setPositiveButton("Choose file", (d,w) -> {
                    Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                            .setType("image/*");
                    try { owner.startActivityForResult(pick, slot); }
                    catch (android.content.ActivityNotFoundException e) { owner.flash("Files unavailable"); }
                });
        if (file(slot).isFile()) {
            menu.setNegativeButton("Restore default", (d,w) -> {
                if (file(slot).delete()) {
                    if (slot == WALL) { wall = null; owner.appearance(); }
                    else owner.recreate();
                    owner.flash("Default restored");
                } else owner.flash("Couldn’t restore default");
            });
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
        });
    }

    boolean importChoice(int slot, Uri uri) {
        if (!(slot == WALL || slot >= FIRST_ICON && slot < FIRST_ICON + ICONS.length)) return false;
        IO.execute(() -> loadOne(slot, uri));
        return true;
    }

    private void loadOne(int slot, Uri uri) {
        File target = file(slot);
        if (uri == null && !target.isFile()) return;
        File temp = null;
        try {
            if (uri != null) {
                if (!folder.isDirectory() && !folder.mkdirs()) throw new IOException();
                temp = File.createTempFile("pick", ".tmp", folder);
                try (InputStream in = owner.getContentResolver().openInputStream(uri);
                     OutputStream out = new FileOutputStream(temp)) {
                    if (in == null) throw new IOException();
                    byte[] buffer = new byte[32768];
                    int left = 24 << 20;
                    for (int n; (n = in.read(buffer)) != -1;) {
                        left -= n;
                        if (left < 0) throw new IOException();
                        out.write(buffer, 0, n);
                    }
                }
            }
            File source = temp == null ? target : temp;
            int limit = slot == WALL ? 2400 : 256;
            Bitmap picture = ImageDecoder.decodeBitmap(ImageDecoder.createSource(source), (decoder, info, src) -> {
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
            if (temp != null) Files.move(temp.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
            owner.runOnUiThread(() -> {
                if (closed) return;
                if (slot == WALL) {
                    if (uri != null) owner.getPreferences(0).edit().putBoolean("customWallpaper", true).apply();
                    wall = new Cover(picture);
                    owner.appearance();
                } else {
                    ImageView icon = tiles.get(ICONS[slot - FIRST_ICON]);
                    if (icon != null) {
                        icon.setBackground(null);
                        icon.setPadding(0,0,0,0);
                        icon.clearColorFilter();
                        icon.setImageBitmap(picture);
                    }
                }
                if (uri != null) owner.flash("Saved");
            });
        } catch (IOException | RuntimeException error) {
            if (uri != null) owner.runOnUiThread(() -> { if (!closed) owner.flash("Cannot use that file"); });
        } finally {
            if (temp != null) temp.delete();
        }
    }

    void close() {
        closed = true;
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
