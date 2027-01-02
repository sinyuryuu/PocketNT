package com.pocketnt.app;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.os.Environment;
import android.os.storage.StorageManager;
import android.os.storage.StorageVolume;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/**
 * SD cards and USB drives, which Android has mounted, as drives from F: on. E: is for discs. A card keeps its letter, since programs
 * may be installed on it. A session has a folder for each letter (kernel/src/fs.hpp, add_card), which leads to the card that has the
 * letter now: one that is plugged in while Windows runs is there at once.
 * "All files access" covers them from Android 11 on; before, apps may not write to them.
 */
final class Cards {
    private static final String LETTERS = "FGH";  // the kernel has no numbers for more (add_drive)

    static final class Card {
        final char letter;
        final String id, label;
        final File folder;
        boolean here;  // mounted, and not about to go

        Card(char letter, String id, File folder, String label) {
            this.letter = letter;
            this.id = id;
            this.folder = folder;
            this.label = label;
        }
    }

    private Cards() { }

    /** The folder of each letter for the kernel, by the letter, as the cards are now. */
    static synchronized Map<Character, File> folders(Context ctx) {
        Map<Character, File> folders = new TreeMap<>();
        if (Build.VERSION.SDK_INT < 30) return folders;
        for (char letter : LETTERS.toCharArray()) {
            File folder = new File(ctx.getFilesDir(), "drives/" + letter);
            folder.mkdirs();
            folders.put(letter, folder);
        }
        for (Card c : all(ctx)) {
            File folder = folders.get(c.letter), at = new File(folder, "at"), fresh = new File(folder, "new");
            try {
                if (!c.here) {
                    if (Files.isSymbolicLink(at.toPath())) at.renameTo(new File(folder, "gone"));
                    continue;
                }
                Path to = c.folder.toPath();
                if (Files.isSymbolicLink(at.toPath()) && Files.readSymbolicLink(at.toPath()).equals(to)) continue;
                Files.write(new File(folder, "label").toPath(), c.label.getBytes(StandardCharsets.UTF_8));
                Files.deleteIfExists(fresh.toPath());
                Files.createSymbolicLink(fresh.toPath(), to);
                if (!fresh.renameTo(at)) throw new IOException("rename");
            } catch (IOException e) {
                Log.w("PocketNT", "drive " + c.letter + ":", e);
            }
        }
        return folders;
    }

    /** All that are known, by their letters. */
    static synchronized List<Card> all(Context ctx) {
        Card[] known = new Card[LETTERS.length()];
        List<Card> cards = new ArrayList<>();
        if (Build.VERSION.SDK_INT < 30) return cards;
        SharedPreferences prefs = ctx.getSharedPreferences("app", Context.MODE_PRIVATE);
        for (int i = 0; i < known.length; i++) {
            String[] card = prefs.getString("drive " + LETTERS.charAt(i), "").split("\n");
            if (card.length == 3) known[i] = new Card(LETTERS.charAt(i), card[0], new File(card[1]), card[2]);
        }
        boolean[] here = new boolean[known.length];
        List<Card> fresh = new ArrayList<>();
        for (StorageVolume v : ctx.getSystemService(StorageManager.class).getStorageVolumes()) {
            String state = v.getState(), id = v.getUuid();
            File folder = v.getDirectory();
            if (v.isPrimary() || id == null || folder == null
                    || !state.equals(Environment.MEDIA_MOUNTED) && !state.equals(Environment.MEDIA_MOUNTED_READ_ONLY)) continue;
            String label = String.valueOf(v.getDescription(ctx)).replaceAll("\\p{Cntrl}", " ").trim();
            if (label.length() > 32) label = label.substring(0, 32).trim();
            int at = 0;
            while (at < known.length && (known[at] == null || !known[at].id.equals(id))) at++;
            if (at == known.length) fresh.add(new Card(' ', id, folder, label.isEmpty() ? id : label));
            else here[at] = known[at].here = true;
        }
        for (Card c : fresh) {
            // A letter that nobody has, else that of a card that is not here.
            int at = 0;
            while (at < known.length && known[at] != null) at++;
            if (at == known.length) for (at = 0; at < known.length && here[at]; at++) { }
            if (at == known.length) break;
            here[at] = true;
            known[at] = new Card(LETTERS.charAt(at), c.id, c.folder, c.label);
            known[at].here = true;
            prefs.edit().putString("drive " + LETTERS.charAt(at), c.id + "\n" + c.folder + "\n" + c.label).apply();
        }
        for (Card c : known) if (c != null) cards.add(c);
        return cards;
    }
}
