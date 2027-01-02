package com.pocketnt.app;

import android.app.AlertDialog;
import android.app.ProgressDialog;
import android.content.Context;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ArrayAdapter;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Programs that are known to work, installed with one tap. Each comes from its maker's own site, in the version that Newest
 * finds, or else in the one that is here; res/raw/get.cmd then installs it inside Windows, in a window the user sees.
 */
final class Programs {
    private static final class Program {
        final String id, name, address, file, exe, sha256;
        final int what;
        final int mb, needs;  // the download, and the space installing takes

        Program(String id, String name, int what, String file, String exe, int mb, int needs, String sha256, String address) {
            this.id = id;
            this.name = name;
            this.what = what;
            this.file = file;
            this.exe = exe;
            this.mb = mb;
            this.needs = needs;
            this.sha256 = sha256;
            this.address = address;
        }
    }

    private static final Program SEVEN_ZIP = new Program("7zip", "7-Zip", R.string.program_archives, SevenZip.FILE, SevenZip.EXE,
            2, 10, SevenZip.SHA256, SevenZip.ADDRESS);

    private static final Program[] BASICS = {
        new Program("chrome", "Google Chrome", R.string.program_browser, "chrome.msi", "Google/Chrome/Application/chrome.exe",
                171, 1500, null, "https://dl.google.com/dl/chrome/install/googlechromestandaloneenterprise_arm64.msi"),  // the newest: always another one
        new Program("vlc", "VLC", R.string.program_video, "vlc.7z", "VideoLAN/VLC/vlc.exe",
                34, 350, "4c448ca4995bafc4954a4c929bc7dad756eb0a234afc9d58946ad05b8fe51389", "https://download.videolan.org/pub/videolan/vlc/3.0.24/winarm64/vlc-3.0.24-winarm64.7z"),
        new Program("notepadpp", "Notepad++", R.string.program_text, "notepadpp.zip", "Notepad++/notepad++.exe",
                8, 60, "de0c5d1f15ccbdeac05421e1c282cb3d7e2da97bac674efa576d8ace04a5f20b", "https://github.com/notepad-plus-plus/notepad-plus-plus/releases/download/v8.9.9.1/npp.8.9.9.1.portable.arm64.zip"),
        SEVEN_ZIP,
    };

    /** OpenSSH for Windows (arm64), the client: unpacked into System32\OpenSSH by get.cmd, where ssh gets it from. */
    private static final Program OPENSSH = new Program("openssh", "OpenSSH", R.string.program_ssh, "openssh.zip", "",
            5, 20, "698c6aec31c1dd0fb996206e8741f4531a97355686b5431ef347d531b07fcd42",
            "https://github.com/PowerShell/Win32-OpenSSH/releases/download/10.0.0.0p2-Preview/OpenSSH-ARM64.zip");

    private static final Program[] EVERYDAY = {
        new Program("everything", "Everything", R.string.program_find, "everything.zip", "Everything/Everything.exe",
                2, 10, "23dca1a64574bf30c9988bbaf5f1d201a0ec7ee9a15e12270ae92a52183cccc8", "https://www.voidtools.com/Everything-1.4.1.1032.ARM64.zip"),
        OPENSSH,
    };

    /** Open-source programs for pictures, films, sound and documents (getartcraft.com), each the portable ARM64 zip of its maker's. */
    private static final Program[] CRAFT = {
        new Program("photocraft", "PhotoCraft", R.string.program_photo, "photocraft.zip", "ArtCraft/photocraft/photocraft.exe",
                245, 1300, "990072fb0c353d342f52153d981f74e5cd97db89eac7570be5fde97f7f90a7d4", "https://github.com/storytold/photocraft/releases/download/v0.25.0/photocraft-0.25.0-windows-arm64-portable.zip"),
        new Program("vectorcraft", "VectorCraft", R.string.program_vector, "vectorcraft.zip", "ArtCraft/vectorcraft/vectorcraft.exe",
                236, 1400, "64127c3a87cf5d1305d20902a9268528304e01a88df22773f2bca3f588752033", "https://github.com/storytold/vectorcraft/releases/download/v0.27.0/vectorcraft-0.27.0-windows-arm64-portable.zip"),
        new Program("lightcraft", "LightCraft", R.string.program_light, "lightcraft.zip", "ArtCraft/lightcraft/lightcraft.exe",
                158, 900, "7fa17a50811e93c92546dfe3834a7413d5bd4dc76ce4fdfe34ccb174da32fdb6", "https://github.com/storytold/lightcraft/releases/download/v0.24.0/lightcraft-0.24.0-windows-arm64-portable.zip"),
        new Program("filmcraft", "FilmCraft", R.string.program_film, "filmcraft.zip", "ArtCraft/filmcraft/filmcraft.exe",
                112, 600, "2b9a8466bf4b1710b3a3729a2426036050f550fac41f2a0481790a37a314484d", "https://github.com/storytold/filmcraft/releases/download/v0.21.1/filmcraft-0.21.1-windows-arm64-portable.zip"),
        new Program("effectcraft", "EffectCraft", R.string.program_effect, "effectcraft.zip", "ArtCraft/effectcraft/effectcraft.exe",
                107, 700, "888bed2ac19c6301531060c3c8d4c932f97a7f34e7bfb7b5f90729a723397a8b", "https://github.com/storytold/effectcraft/releases/download/v0.27.0/effectcraft-0.27.0-windows-arm64-portable.zip"),
        new Program("anicraft", "AniCraft", R.string.program_ani, "anicraft.zip", "ArtCraft/anicraft/anicraft.exe",
                36, 200, "40e38d587c6b3b6f61ac1f64199ca937b2c7c920deeaf8de62b04700be7fd4ce", "https://github.com/storytold/anicraft/releases/download/v0.4.0/anicraft-0.4.0-windows-arm64-portable.zip"),
        new Program("soundcraft", "SoundCraft", R.string.program_sound, "soundcraft.zip", "ArtCraft/soundcraft/soundcraft.exe",
                24, 200, "6c0e6886adcbc5a850fc38db9eca0b1ad5ed502e92dc3092c2e0ecd991ceadb4", "https://github.com/storytold/soundcraft/releases/download/v0.21.0/soundcraft-0.21.0-windows-arm64-portable.zip"),
        new Program("designcraft", "DesignCraft", R.string.program_layout, "designcraft.zip", "ArtCraft/designcraft/designcraft.exe",
                169, 900, "ad6470e9e3d35bf55ab3f0e5b17f9cb631ef3885b40b7274517811b0e7a2adf0", "https://github.com/storytold/designcraft/releases/download/v0.23.0/designcraft-0.23.0-windows-arm64-portable.zip"),
        new Program("figcraft", "FigCraft", R.string.program_interface, "figcraft.zip", "ArtCraft/figcraft/figcraft.exe",
                133, 700, "a8750976bcbec70f668fe59d2e666ce3a68b09e589c1ee3d655f72ce1f3afcd9", "https://github.com/storytold/figcraft/releases/download/v0.21.0/figcraft-0.21.0-windows-arm64-portable.zip"),
        new Program("texturecraft", "TextureCraft", R.string.program_texture, "texturecraft.zip", "ArtCraft/texturecraft/texturecraft.exe",
                66, 400, "7144df9f5b5da53f6a1dd3a596751ca19263d3ec3cbe159681b252014dfe06b7", "https://github.com/storytold/texturecraft/releases/download/v0.7.4/texturecraft-0.7.4-windows-arm64-portable.zip"),
        new Program("materialcraft", "MaterialCraft", R.string.program_material, "materialcraft.zip", "ArtCraft/materialcraft/materialcraft.exe",
                81, 400, "f3dad5f39c19f0823f6188844a209e04212214a9b11962d5a3f13f98b3b735b2", "https://github.com/storytold/materialcraft/releases/download/v0.5.0/materialcraft-0.5.0-windows-arm64-portable.zip"),
        new Program("cadcraft", "CADCraft", R.string.program_cad, "cadcraft.zip", "ArtCraft/cadcraft/cadcraft.exe",
                87, 500, "8d54bfa7f3bf00410ea240326a70a14be22e1ff4ae0c8dfc3ad6b862d5654428", "https://github.com/storytold/cadcraft/releases/download/v0.22.1/cadcraft-0.22.1-windows-arm64-portable.zip"),
        new Program("stencilcraft", "StencilCraft", R.string.program_stencil, "stencilcraft.zip", "ArtCraft/stencilcraft/stencilcraft.exe",
                148, 800, "dbb0017b9c92a326b90f64b572397a9e217b93ddcfd23558bd3bb66518709168", "https://github.com/storytold/stencilcraft/releases/download/v0.1.1/stencilcraft-0.1.1-windows-arm64-portable.zip"),
        new Program("wordcraft", "WordCraft", R.string.program_documents, "wordcraft.zip", "ArtCraft/wordcraft/wordcraft.exe",
                162, 900, "7d6df8417a06d3540eea6ebd4c4ba3a091d9095cf8c2f5b9a8160c0156f0b037", "https://github.com/storytold/wordcraft/releases/download/v0.22.0/wordcraft-0.22.0-windows-arm64-portable.zip"),
        new Program("gridcraft", "GridCraft", R.string.program_tables, "gridcraft.zip", "ArtCraft/gridcraft/gridcraft.exe",
                57, 300, "d938a30165695ae4a632c2bc0cc3ca5e39e43b0e63089879ce097d6415619855", "https://github.com/storytold/gridcraft/releases/download/v0.20.0/gridcraft-0.20.0-windows-arm64-portable.zip"),
        new Program("deckcraft", "DeckCraft", R.string.program_slides, "deckcraft.zip", "ArtCraft/deckcraft/deckcraft.exe",
                124, 700, "e46520d06f6043548d48f807637b474157e99f80f04bcfe40c3a70d4c655e907", "https://github.com/storytold/deckcraft/releases/download/v0.21.0/deckcraft-0.21.0-windows-arm64-portable.zip"),
        new Program("pdfcraft", "PdfCraft", R.string.program_pdf, "pdfcraft.zip", "ArtCraft/pdfcraft/pdfcraft.exe",
                150, 800, "2f9ee816657e644263559555e1b60e68d211f1792ff44b9733aadda7d9430162", "https://github.com/storytold/pdfcraft/releases/download/v0.23.2/pdfcraft-0.23.2-windows-arm64-portable.zip"),
        new Program("craft-anything", "Craft Anything", R.string.program_anything, "craft-anything.zip", "ArtCraft/craft-anything/craft-anything.exe",
                69, 400, "07478ab7fa94bee1c1be917c47931e5217728ee1d1cc786e749c7aa447e2b0b3", "https://github.com/storytold/craft-anything/releases/download/v0.8.0/craft-anything-0.8.0-windows-arm64-portable.zip"),
    };

    /** Microsoft's Office as web pages, where a free account can edit: Edge, or else Chrome, shows each in a window of its own. */
    private static final Program[] WEB = {
        web("Word", R.string.program_documents, "https://word.cloud.microsoft/"),
        web("Excel", R.string.program_tables, "https://excel.cloud.microsoft/"),
        web("PowerPoint", R.string.program_slides, "https://powerpoint.cloud.microsoft/"),
    };

    private static Program web(String name, int what, String address) {
        return new Program(null, name, what, null, null, 0, 0, null, address);
    }

    private static final String[][] BROWSERS = {
        {"Microsoft Edge", "Program Files (x86)/Microsoft/Edge/Application/msedge.exe"},
        {"Google Chrome", "Program Files/Google/Chrome/Application/chrome.exe"},
    };

    private final PanelActivity a;
    private final File root;
    private volatile boolean cancelled;

    private Programs(PanelActivity a, File root) {
        this.a = a;
        this.root = root;
    }

    static void show(MainActivity a, File root) {
        new Programs(a, root).show();
    }

    /** The programs in a 32-bit installer. 7-Zip takes them out, and is asked for if it is not there. */
    static void unpack(PanelActivity a, File root, String installer) {
        Programs all = new Programs(a, root);
        Runnable go = () -> a.launch("pntshell.exe\tunpack\t" + installer);
        if (SevenZip.there(root)) go.run();
        else all.ask(SEVEN_ZIP, go);  // the shell installs what was downloaded (shell/files.cpp)
    }

    private boolean has(Program p) {
        if (p == OPENSSH) return new File(root, "Windows/System32/OpenSSH/ssh.exe").isFile();
        return new File(root, "Program Files/" + p.exe).isFile();
    }

    private void show() {
        List<CharSequence> rows = new ArrayList<>();
        List<Program> of = new ArrayList<>();  // null for a heading
        list(R.string.programs_basics, BASICS, rows, of);
        list(R.string.programs_everyday, EVERYDAY, rows, of);
        list(R.string.programs_web, WEB, rows, of);
        list(R.string.programs_craft, CRAFT, rows, of);
        new AlertDialog.Builder(a).setTitle(R.string.bar_programs).setAdapter(new Rows(a, rows, of), (d, i) -> ask(of.get(i), null))
                .setNegativeButton(R.string.close, null).show();
    }

    private void list(int heading, Program[] programs, List<CharSequence> rows, List<Program> of) {
        rows.add(a.getString(heading));
        of.add(null);
        for (Program p : programs) {
            rows.add(MainActivity.twoLines(a.getString(p.what),
                    p.id == null ? p.name : p.name + " \u00b7 " + (has(p) ? a.getString(R.string.program_there) : a.getString(R.string.program_size, p.mb))));
            of.add(p);
        }
    }

    /** What can be chosen, below headings that cannot. */
    private static final class Rows extends ArrayAdapter<CharSequence> {
        private final List<Program> of;

        Rows(Context ctx, List<CharSequence> rows, List<Program> of) {
            super(ctx, android.R.layout.select_dialog_item, rows);
            this.of = of;
        }

        @Override
        public boolean areAllItemsEnabled() {
            return false;
        }

        @Override
        public boolean isEnabled(int i) {
            return of.get(i) != null;
        }

        @Override
        public int getViewTypeCount() {
            return 2;
        }

        @Override
        public int getItemViewType(int i) {
            return isEnabled(i) ? 0 : 1;
        }

        @Override
        public View getView(int i, View old, ViewGroup parent) {
            TextView t = (TextView) super.getView(i, old, parent);
            if (old != null) return t;
            t.setTextSize(18);
            if (isEnabled(i)) return t;
            t.setTextAppearance(android.R.style.TextAppearance_DeviceDefault_Small);
            t.setTypeface(t.getTypeface(), android.graphics.Typeface.BOLD);
            t.setMinHeight(0);
            t.setPadding(t.getPaddingLeft(), t.getPaddingLeft() / 2, t.getPaddingRight(), 0);
            t.setAccessibilityHeading(true);
            return t;
        }
    }

    private void open(Program p) {
        for (String[] b : BROWSERS) {
            if (!new File(root, b[1]).isFile()) continue;
            new AlertDialog.Builder(a).setTitle(p.name).setMessage(a.getString(R.string.program_web_about, b[0]))
                    .setPositiveButton(R.string.open_button, (d, w) -> a.launch("C:\\" + b[1].replace('/', '\\') + "\t--app=" + p.address))
                    .setNegativeButton(R.string.cancel, null).show();
            return;
        }
        ask(BASICS[0], null);  // Chrome: without a browser there is nothing to show it in
    }

    private void ask(Program p, Runnable then) {
        if (p.id == null) {
            open(p);
            return;
        }
        String from = Newest.host(p.id, p.address);
        new AlertDialog.Builder(a).setTitle(p.name).setMessage(a.getString(R.string.program_about, from, p.mb, p.needs))
                .setPositiveButton(has(p) ? R.string.program_again : R.string.program_get, (d, w) -> get(p, then))
                .setNegativeButton(R.string.cancel, null).show();
    }

    @SuppressWarnings("deprecation")
    private void get(Program p, Runnable then) {
        if (root.getUsableSpace() < (p.needs + p.mb) * 1_000_000L) {
            fail(p, a.getString(R.string.program_space, p.needs + p.mb));
            return;
        }
        ProgressDialog shown = new ProgressDialog(a);
        shown.setTitle(p.name);
        shown.setMessage(a.getString(R.string.program_loading));
        shown.setProgressStyle(ProgressDialog.STYLE_HORIZONTAL);
        shown.setMax(p.mb);
        shown.setProgressNumberFormat("%1d / %2d MB");
        shown.setCancelable(false);
        shown.setButton(AlertDialog.BUTTON_NEGATIVE, a.getString(R.string.cancel), (d, w) -> cancelled = true);
        shown.show();
        cancelled = false;
        Flow flow = new Flow();
        android.os.Handler main = new android.os.Handler(a.getMainLooper());
        main.postDelayed(new Runnable() {
            @Override
            public void run() {
                if (a.isDestroyed() || !shown.isShowing()) return;
                main.postDelayed(this, 1000);
                flow.look();
                Integer wrong = flow.problem(a);
                shown.setMessage(a.getString(wrong != null ? wrong : R.string.program_loading));
            }
        }, 1000);
        new Thread(() -> {
            String wrong = null, line = null;
            try {
                File to = new File(SevenZip.folder(a, root), p.file);
                String first = p == SEVEN_ZIP ? "" : SevenZip.first(a, root, (done, all) -> !cancelled);
                Newest.get(a, p.id, p.address, p.sha256, to, (done, all) -> {
                    flow.at(done);
                    if (all > 0) shown.setMax((int) (all >> 20));
                    shown.setProgress((int) (done >> 20));
                    return !cancelled;
                });
                line = first + SevenZip.install(p.id) + (p.exe.startsWith("ArtCraft/") ? " " + p.name.replace(' ', '_') : "");
            } catch (IOException e) {
                wrong = String.valueOf(e.getMessage());
            }
            String why = wrong, run = line;
            a.runOnUiThread(() -> {
                if (a.isDestroyed()) return;
                shown.dismiss();
                if (cancelled) return;
                if (why != null) {
                    new AlertDialog.Builder(a).setTitle(a.getString(R.string.program_failed, p.name)).setMessage(why)
                            .setPositiveButton(R.string.net_retry, (d, w) -> get(p, then))
                            .setNegativeButton(R.string.close, null).show();
                    return;
                }
                if (then != null) then.run();
                else if (p == OPENSSH) {
                    // The shell gives cmd a visible console. Keep it at the prompt after get.cmd runs ssh.
                    a.launch("pntshell.exe\trun\tC:\\Windows\\System32\\cmd.exe\t/k " + run);
                } else a.launch("C:\\Windows\\System32\\cmd.exe\t/c\t" + run);
            });
        }, "pocketnt-program").start();
    }

    private void fail(Program p, String why) {
        new AlertDialog.Builder(a).setTitle(a.getString(R.string.program_failed, p.name)).setMessage(why)
                .setPositiveButton(R.string.close, null).show();
    }
}
