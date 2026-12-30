#include "emulator.h"
#include "joystick.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <thread>
#include <ncurses.h>

std::ofstream debugLog;


static Emulator* g_emu = nullptr;
static HostJoystick g_joystick;

static double wallClockSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Read the Linux joystick and hand its state to the emulated game port
static void pollJoystick(Emulator& e) {
    g_joystick.poll();
    e.joyConnected = g_joystick.connected();
    for (int i = 0; i < 4; i++) e.joyPaddle[i] = g_joystick.paddle[i];
    for (int i = 0; i < 3; i++) e.joyButton[i] = g_joystick.button[i];
}

// ---------------------------------------------------------------------------
// GTK frontend

#ifdef WITH_GTK
#include <gtk/gtk.h>

static GtkWidget* g_window = nullptr;
static GtkWidget* g_drawing = nullptr;
static std::set<guint16> g_keysHeld;
static std::chrono::steady_clock::time_point g_lastTick;
static std::string g_lastTitle;
static bool g_paused = false;       // a save-state or rewind dialog is open
static std::string g_notice;        // shown in the title bar for a moment
static std::chrono::steady_clock::time_point g_noticeUntil;
static double g_imgX = 0, g_imgY = 0, g_imgW = 1, g_imgH = 1;

static gboolean on_draw(GtkWidget* widget, cairo_t* cr, gpointer) {
    Emulator& e = *g_emu;
    e.video.render(e.frameCount());

    int w = gtk_widget_get_allocated_width(widget);
    int h = gtk_widget_get_allocated_height(widget);
    cairo_set_source_rgb(cr, 0, 0, 0);
    cairo_paint(cr);

    cairo_surface_t* surf = cairo_image_surface_create_for_data(
        (unsigned char*)e.video.framebuffer, CAIRO_FORMAT_RGB24, AppleIIVideo::FB_WIDTH,
        AppleIIVideo::FB_HEIGHT, AppleIIVideo::FB_WIDTH * 4);

    double sx = (double)w / AppleIIVideo::FB_WIDTH, sy = (double)h / AppleIIVideo::FB_HEIGHT;
    double s = std::min(sx, sy);
    g_imgW = AppleIIVideo::FB_WIDTH * s;
    g_imgH = AppleIIVideo::FB_HEIGHT * s;
    g_imgX = (w - g_imgW) / 2;
    g_imgY = (h - g_imgH) / 2;

    cairo_save(cr);
    cairo_translate(cr, g_imgX, g_imgY);
    cairo_scale(cr, s, s);
    cairo_set_source_surface(cr, surf, 0, 0);
    bool integer = (s == (int)s);
    cairo_pattern_set_filter(cairo_get_source(cr), integer ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_GOOD);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_surface_destroy(surf);
    return FALSE;
}

static void notice(const std::string& s) {
    g_notice = s;
    g_noticeUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
}

static void update_title() {
    std::string t = g_emu->statusText();
    if (!g_notice.empty() && std::chrono::steady_clock::now() < g_noticeUntil) t = g_notice + "  |  " + t;
    if (t != g_lastTitle) {
        gtk_window_set_title(GTK_WINDOW(g_window), t.c_str());
        g_lastTitle = t;
    }
}

static void show_error(const std::string& title, const std::string& text);
static void end_dialog();

static gboolean cpu_tick(gpointer) {
    Emulator& e = *g_emu;
    if (!e.running) return FALSE;
    auto now = std::chrono::steady_clock::now();
    double elapsed = std::chrono::duration<double>(now - g_lastTick).count();
    g_lastTick = now;
    pollJoystick(e);
    if (!g_paused) e.advance(elapsed, 0.008);  // in warp, spend at most ~8 ms per tick
    if (!g_paused) {
        std::string w = e.disk.takeWarning();
        if (!w.empty()) {
            // (shown from the main loop, not from inside this tick)
            g_idle_add(+[](gpointer p) -> gboolean {
                std::string* msg = (std::string*)p;
                g_paused = true;
                show_error("Disk not fully saved", *msg);
                delete msg;
                end_dialog();
                return FALSE;
            }, new std::string(w));
        }
    }
    gtk_widget_queue_draw(g_drawing);
    update_title();
    return TRUE;
}

static void insert_disk_dialog(int drive) {
    GtkWidget* dlg = gtk_file_chooser_dialog_new(
        drive == 0 ? "Insert Disk in Drive 1" : "Insert Disk in Drive 2", GTK_WINDOW(g_window),
        GTK_FILE_CHOOSER_ACTION_OPEN, "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, NULL);
    GtkFileFilter* f = gtk_file_filter_new();
    gtk_file_filter_set_name(f, "Disk images (*.dsk, *.do, *.po, *.nib, *.woz)");
    for (const char* p : {"*.dsk", "*.DSK", "*.do", "*.DO", "*.po", "*.PO", "*.nib", "*.NIB", "*.woz", "*.WOZ"})
        gtk_file_filter_add_pattern(f, p);
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), f);
    GtkFileFilter* all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, "All files");
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), all);

    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        if (!g_emu->insertDisk(drive, fn)) {
            GtkWidget* m = gtk_message_dialog_new(GTK_WINDOW(g_window), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
                                                  GTK_BUTTONS_OK, "Could not load disk image:\n%s", fn);
            gtk_dialog_run(GTK_DIALOG(m));
            gtk_widget_destroy(m);
        }
        g_free(fn);
    }
    gtk_widget_destroy(dlg);
    g_keysHeld.clear();
    g_emu->keyboard.setKeyHeld(false);
    g_lastTick = std::chrono::steady_clock::now();
}

static std::string file_name(const std::string& path) { return path.substr(path.find_last_of('/') + 1); }

// Shift+F3 / Shift+F4: the next side or disk of the game in the drive
static void next_disk(int drive) {
    Emulator& e = *g_emu;
    std::string d = "Drive " + std::to_string(drive + 1);
    if (!e.disk.drive(drive).loaded) {
        notice(d + " is empty");
        return;
    }
    std::vector<std::string> names;
    if (GDir* dir = g_dir_open(e.diskFolder(drive).c_str(), 0, nullptr)) {
        while (const char* n = g_dir_read_name(dir)) names.push_back(n);
        g_dir_close(dir);
    }
    std::string next = e.nextDiskPath(drive, names);
    if (next.empty()) {
        g_paused = true;
        show_error("No other side found",
                   "No other side or disk of " + file_name(e.disk.drive(drive).path) +
                       " was found in its folder. Its name needs to end in a side or disk number or letter, "
                       "like \"Game side A\" or \"Game (Disk 2 of 4)\".");
        end_dialog();
        return;
    }
    if (e.insertDisk(drive, next)) notice(d + ": " + file_name(next));
    else notice("Couldn't load " + next);
}

// Ctrl+F3
static void swap_drives() {
    Emulator& e = *g_emu;
    e.disk.swapDrives();
    auto name = [&](int d) { return e.disk.drive(d).loaded ? file_name(e.disk.drive(d).path) : std::string("empty"); };
    notice("Drive 1: " + name(0) + ", drive 2: " + name(1));
}

static void save_screenshot_dialog() {
    GtkWidget* dlg = gtk_file_chooser_dialog_new("Save Screenshot", GTK_WINDOW(g_window), GTK_FILE_CHOOSER_ACTION_SAVE,
                                                 "_Cancel", GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dlg), TRUE);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dlg), "screenshot.png");
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        cairo_surface_t* surf = cairo_image_surface_create_for_data(
            (unsigned char*)g_emu->video.framebuffer, CAIRO_FORMAT_RGB24, AppleIIVideo::FB_WIDTH,
            AppleIIVideo::FB_HEIGHT, AppleIIVideo::FB_WIDTH * 4);
        cairo_surface_write_to_png(surf, fn);
        cairo_surface_destroy(surf);
        g_free(fn);
    }
    gtk_widget_destroy(dlg);
    g_lastTick = std::chrono::steady_clock::now();
}

static void paste_clipboard() {
    gchar* text = gtk_clipboard_wait_for_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD));
    if (text) {
        g_emu->typeText(text);
        g_free(text);
    }
}

// ---- save states and rewind

static void show_error(const std::string& title, const std::string& text) {
    GtkWidget* m = gtk_message_dialog_new(GTK_WINDOW(g_window), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
                                          "%s", title.c_str());
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(m), "%s", text.c_str());
    gtk_dialog_run(GTK_DIALOG(m));
    gtk_widget_destroy(m);
}

// A rewind / save-state picture (RGB565) at w x h
static GdkPixbuf* thumb_pixbuf(const std::vector<uint16_t>& t, int w, int h) {
    const int TW = RewindHistory::THUMB_W, TH = RewindHistory::THUMB_H;
    GdkPixbuf* pb = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, TW, TH);
    int stride = gdk_pixbuf_get_rowstride(pb);
    guchar* px = gdk_pixbuf_get_pixels(pb);
    for (int y = 0; y < TH; y++)
        for (int x = 0; x < TW; x++) {
            uint16_t c = (int)t.size() >= TW * TH ? t[y * TW + x] : 0;
            guchar* p = px + y * stride + x * 3;
            int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
            p[0] = (guchar)(r << 3 | r >> 2);
            p[1] = (guchar)(g << 2 | g >> 4);
            p[2] = (guchar)(b << 3 | b >> 2);
        }
    GdkPixbuf* scaled = gdk_pixbuf_scale_simple(pb, w, h, GDK_INTERP_NEAREST);
    g_object_unref(pb);
    return scaled;
}

static void end_dialog() {
    g_paused = false;
    g_keysHeld.clear();
    g_emu->keyboard.setKeyHeld(false);
    g_lastTick = std::chrono::steady_clock::now();
}

// The four slots, each a button with its picture and when it was saved
static void state_slots_dialog(bool save) {
    Emulator& e = *g_emu;
    g_paused = true;
    std::string title = std::string(save ? "Save State" : "Load State") + " - " + e.slotName();
    GtkWidget* dlg = gtk_dialog_new_with_buttons(title.c_str(), GTK_WINDOW(g_window), GTK_DIALOG_MODAL,
                                                 "_Cancel", GTK_RESPONSE_CANCEL, NULL);
    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_container_set_border_width(GTK_CONTAINER(grid), 8);
    GtkWidget* first = nullptr;
    int64_t newest = -1;
    for (int i = 0; i < 4; i++) {
        std::vector<uint16_t> thumb;
        int64_t when = 0;
        bool used = e.slotInfo(i + 1, thumb, when);
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        GtkWidget* img;
        if (used) {
            GdkPixbuf* pb = thumb_pixbuf(thumb, 210, 144);
            img = gtk_image_new_from_pixbuf(pb);
            g_object_unref(pb);
        } else {
            img = gtk_label_new("Empty");
            gtk_widget_set_size_request(img, 210, 144);
        }
        gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 0);
        std::string label = "Slot " + std::to_string(i + 1) + (used ? "  -  " + Emulator::savedAtText(when) : "");
        gtk_box_pack_start(GTK_BOX(box), gtk_label_new(label.c_str()), FALSE, FALSE, 0);
        GtkWidget* button = gtk_button_new();
        gtk_container_add(GTK_CONTAINER(button), box);
        gtk_widget_set_sensitive(button, save || used);
        g_object_set_data(G_OBJECT(button), "slot", GINT_TO_POINTER(i + 1));
        g_signal_connect(button, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer d) {
                             gtk_dialog_response(GTK_DIALOG(d), GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "slot")));
                         }), dlg);
        gtk_grid_attach(GTK_GRID(grid), button, i & 1, i >> 1, 1, 1);
        // Loading starts on the newest; saving on the first empty slot
        if (save ? (!used && !first) : (used && when > newest)) {
            first = button;
            if (used) newest = when;
        }
    }
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), grid, TRUE, TRUE, 0);
    gtk_widget_show_all(dlg);
    if (first) gtk_widget_grab_focus(first);
    int slot = gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    if (slot >= 1 && slot <= 4) {
        std::string err;
        if (save ? e.saveSlot(slot, err) : e.loadSlot(slot, err))
            notice(std::string(save ? "Saved to slot " : "Loaded slot ") + std::to_string(slot));
        else
            show_error(std::string(save ? "Couldn't save to slot " : "Couldn't load slot ") + std::to_string(slot), err);
    }
    end_dialog();
}

static std::string age_text(int secs) {
    if (secs <= 0) return "Now";
    char b[32];
    if (secs < 60) snprintf(b, sizeof(b), "%d second%s ago", secs, secs == 1 ? "" : "s");
    else snprintf(b, sizeof(b), "%d:%02d ago", secs / 60, secs % 60);
    return b;
}

static std::string back_text(int secs) {
    char b[32];
    if (secs < 60) snprintf(b, sizeof(b), "Back %d second%s", secs, secs == 1 ? "" : "s");
    else snprintf(b, sizeof(b), "Back %d:%02d", secs / 60, secs % 60);
    return b;
}

struct RewindUi {
    GtkWidget* image;
    GtkWidget* label;
    std::vector<uint16_t> now;
};

static void rewind_show(GtkRange* range, gpointer data) {
    RewindUi* ui = (RewindUi*)data;
    const RewindHistory& r = g_emu->rewind;
    int i = (int)gtk_range_get_value(range);
    bool isNow = i >= (int)r.count();
    GdkPixbuf* pb = thumb_pixbuf(isNow ? ui->now : r.at(i).thumb, 420, 288);
    gtk_image_set_from_pixbuf(GTK_IMAGE(ui->image), pb);
    g_object_unref(pb);
    gtk_label_set_text(GTK_LABEL(ui->label), age_text(isNow ? 0 : r.ageSeconds(i)).c_str());
}

// Pick a point to go back to: a picture, how long ago, and a slider
static void rewind_dialog() {
    Emulator& e = *g_emu;
    if (e.rewind.count() == 0) {
        notice(e.rewind.enabled ? "Nothing to rewind to yet" : "Rewind history is off (Machine menu)");
        return;
    }
    g_paused = true;
    RewindUi ui;
    e.makeThumb(ui.now);
    GtkWidget* dlg = gtk_dialog_new_with_buttons("Rewind", GTK_WINDOW(g_window), GTK_DIALOG_MODAL, "_Cancel",
                                                 GTK_RESPONSE_CANCEL, "_Go Back", GTK_RESPONSE_OK, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(box), 8);
    ui.image = gtk_image_new();
    ui.label = gtk_label_new("");
    int n = (int)e.rewind.count();
    GtkWidget* scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, n, 1);
    gtk_scale_set_draw_value(GTK_SCALE(scale), FALSE);
    gtk_range_set_increments(GTK_RANGE(scale), 1, 10);
    gtk_range_set_value(GTK_RANGE(scale), n);
    gtk_widget_set_size_request(scale, 420, -1);
    g_signal_connect(scale, "value-changed", G_CALLBACK(rewind_show), &ui);
    gtk_box_pack_start(GTK_BOX(box), ui.image, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), ui.label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), scale, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), gtk_label_new("Left/Right: a second   Page Up/Down: ten   Enter: go back"),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), box, TRUE, TRUE, 0);
    // Enter on the slider goes back there
    g_signal_connect(dlg, "key-press-event", G_CALLBACK(+[](GtkWidget* d, GdkEventKey* k, gpointer) -> gboolean {
                         if (k->keyval == GDK_KEY_Return || k->keyval == GDK_KEY_KP_Enter) {
                             gtk_dialog_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
                             return TRUE;
                         }
                         return FALSE;
                     }), nullptr);
    rewind_show(GTK_RANGE(scale), &ui);
    gtk_widget_show_all(dlg);
    gtk_widget_grab_focus(scale);
    int resp = gtk_dialog_run(GTK_DIALOG(dlg));
    int i = (int)gtk_range_get_value(GTK_RANGE(scale));
    gtk_widget_destroy(dlg);
    if (resp == GTK_RESPONSE_OK && i < n) {
        int age = e.rewind.ageSeconds(i);
        std::string err;
        if (e.rewind.rewindTo(e, (size_t)i, err)) notice(back_text(age));
        else show_error("Couldn't rewind", err);
    }
    end_dialog();
}

static void back_seconds(int seconds) {
    Emulator& e = *g_emu;
    int i = e.rewind.indexSecondsAgo(seconds);
    std::string err = e.rewind.enabled ? "nothing to rewind to yet" : "rewind history is off";
    int age = i >= 0 ? e.rewind.ageSeconds(i) : 0;
    if (i >= 0 && e.rewind.rewindTo(e, (size_t)i, err)) notice(back_text(age));
    else notice("Rewind: " + err);
}

static void quit_app() {
    g_emu->running = false;
    gtk_main_quit();
}

static void cycle_display() {
    AppleIIVideo& v = g_emu->video;
    v.displayType = (AppleIIVideo::DisplayType)((v.displayType + 1) % 4);
}

// The numeric keypad as a joystick (Emulator::KP_...), with Num Lock on or off; or -1
static int keypad_for(guint kv) {
    switch (kv) {
    case GDK_KEY_KP_0: case GDK_KEY_KP_Insert: return Emulator::KP_0;
    case GDK_KEY_KP_1: case GDK_KEY_KP_End: return Emulator::KP_1;
    case GDK_KEY_KP_2: case GDK_KEY_KP_Down: return Emulator::KP_2;
    case GDK_KEY_KP_3: case GDK_KEY_KP_Page_Down: return Emulator::KP_3;
    case GDK_KEY_KP_4: case GDK_KEY_KP_Left: return Emulator::KP_4;
    case GDK_KEY_KP_5: case GDK_KEY_KP_Begin: return Emulator::KP_5;
    case GDK_KEY_KP_6: case GDK_KEY_KP_Right: return Emulator::KP_6;
    case GDK_KEY_KP_7: case GDK_KEY_KP_Home: return Emulator::KP_7;
    case GDK_KEY_KP_8: case GDK_KEY_KP_Up: return Emulator::KP_8;
    case GDK_KEY_KP_9: case GDK_KEY_KP_Page_Up: return Emulator::KP_9;
    case GDK_KEY_KP_Decimal: case GDK_KEY_KP_Delete: return Emulator::KP_DOT;
    case GDK_KEY_KP_Enter: return Emulator::KP_ENTER;
    default: return -1;
    }
}

static gboolean on_key_press(GtkWidget*, GdkEventKey* ev, gpointer) {
    Emulator& e = *g_emu;
    guint kv = ev->keyval;
    bool ctrl = ev->state & GDK_CONTROL_MASK;
    bool shift = ev->state & GDK_SHIFT_MASK;
    if (e.keypadKey(keypad_for(kv), true)) return TRUE;

    switch (kv) {
    case GDK_KEY_F2: state_slots_dialog(!shift); return TRUE;
    case GDK_KEY_F7:
        if (shift) back_seconds(5);
        else rewind_dialog();
        return TRUE;
    case GDK_KEY_F3:
        if (ctrl) swap_drives();
        else if (shift) next_disk(0);
        else insert_disk_dialog(0);
        return TRUE;
    case GDK_KEY_F4:
        if (shift) next_disk(1);
        else insert_disk_dialog(1);
        return TRUE;
    case GDK_KEY_F5: cycle_display(); return TRUE;
    case GDK_KEY_F6: e.video.scanlines = !e.video.scanlines; return TRUE;
    case GDK_KEY_F8: e.warp = !e.warp; return TRUE;
    case GDK_KEY_F9: e.speaker.muted = !e.speaker.muted; return TRUE;
    case GDK_KEY_F12:
        if (ctrl || shift) e.powerCycle(); else e.ctrlReset();
        return TRUE;
    case GDK_KEY_Insert:
        if (shift) { paste_clipboard(); return TRUE; }
        break;
    case GDK_KEY_Caps_Lock: e.capsLock = !e.capsLock; return TRUE;
    case GDK_KEY_Alt_L: case GDK_KEY_Meta_L: case GDK_KEY_Super_L:
        e.appleKey[0] = true; return TRUE;   // Open Apple
    case GDK_KEY_Alt_R: case GDK_KEY_Meta_R: case GDK_KEY_Super_R: case GDK_KEY_ISO_Level3_Shift:
        e.appleKey[1] = true; return TRUE;   // Closed Apple
    }

    if (ctrl && (kv == 'q' || kv == 'Q')) {
        quit_app();
        return TRUE;
    }

    int key = -1;
    switch (kv) {
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: key = 0x0D; break;
    case GDK_KEY_BackSpace: case GDK_KEY_Left: case GDK_KEY_KP_Left: key = 0x08; break;
    case GDK_KEY_Right: case GDK_KEY_KP_Right: key = 0x15; break;
    case GDK_KEY_Up: case GDK_KEY_KP_Up: key = 0x0B; break;
    case GDK_KEY_Down: case GDK_KEY_KP_Down: key = 0x0A; break;
    case GDK_KEY_Escape: key = 0x1B; break;
    case GDK_KEY_Tab: key = 0x09; break;
    case GDK_KEY_Delete: key = 0x7F; break;
    default: {
        guint32 uc = gdk_keyval_to_unicode(kv);
        if (uc > 0 && uc < 128) key = (int)uc;
    }
    }
    if (key < 0) return FALSE;

    if (ctrl && ((key >= '@' && key <= '_') || (key >= 'a' && key <= 'z'))) key &= 0x1F;
    e.pressKey(e.applyCaps((uint8_t)key));
    g_keysHeld.insert(ev->hardware_keycode);
    e.keyboard.setKeyHeld(true);
    return TRUE;
}

static gboolean on_key_release(GtkWidget*, GdkEventKey* ev, gpointer) {
    Emulator& e = *g_emu;
    int kp = keypad_for(ev->keyval);
    if (kp >= 0 && e.keypadDown[kp]) {
        e.keypadDown[kp] = false;
        return TRUE;
    }
    switch (ev->keyval) {
    case GDK_KEY_Alt_L: case GDK_KEY_Meta_L: case GDK_KEY_Super_L:
        e.appleKey[0] = false; return TRUE;
    case GDK_KEY_Alt_R: case GDK_KEY_Meta_R: case GDK_KEY_Super_R: case GDK_KEY_ISO_Level3_Shift:
        e.appleKey[1] = false; return TRUE;
    }
    g_keysHeld.erase(ev->hardware_keycode);
    e.keyboard.setKeyHeld(!g_keysHeld.empty());
    return FALSE;
}

static gboolean on_focus_out(GtkWidget*, GdkEvent*, gpointer) {
    g_emu->releaseKeypad();
    g_emu->mouseButton[0] = g_emu->mouseButton[1] = false;
    g_keysHeld.clear();
    g_emu->keyboard.setKeyHeld(false);
    g_emu->appleKey[0] = g_emu->appleKey[1] = false;
    return FALSE;
}

// Mouse joystick: where the pointer is over the picture is where the stick is
static void mouse_joystick(double x, double y) {
    Emulator& e = *g_emu;
    e.mousePaddle[0] = (uint8_t)std::max(0.0, std::min(255.0, (x - g_imgX) * 255 / g_imgW));
    e.mousePaddle[1] = (uint8_t)std::max(0.0, std::min(255.0, (y - g_imgY) * 255 / g_imgH));
}

static gboolean on_click(GtkWidget* w, GdkEventButton* ev, gpointer) {
    gtk_widget_grab_focus(w);
    if (g_emu->mouseIsJoystick() && ev->type == GDK_BUTTON_PRESS && ev->button <= 3) {
        mouse_joystick(ev->x, ev->y);
        g_emu->mouseButton[ev->button == 1 ? 0 : 1] = true;
    }
    return TRUE;
}

static gboolean on_unclick(GtkWidget*, GdkEventButton* ev, gpointer) {
    if (ev->button <= 3) g_emu->mouseButton[ev->button == 1 ? 0 : 1] = false;
    return TRUE;
}

static gboolean on_motion(GtkWidget*, GdkEventMotion* ev, gpointer) {
    if (g_emu->mouseIsJoystick()) mouse_joystick(ev->x, ev->y);
    return TRUE;
}

static void set_joy_mode(GtkCheckMenuItem* item, gpointer mode) {
    if (!gtk_check_menu_item_get_active(item)) return;
    g_emu->joyMode = (Emulator::JoyMode)GPOINTER_TO_INT(mode);
    g_emu->releaseKeypad();
    g_emu->mouseButton[0] = g_emu->mouseButton[1] = false;
}

static GtkWidget* add_item(GtkWidget* menu, const char* label, GCallback cb, gpointer data = nullptr) {
    GtkWidget* item = gtk_menu_item_new_with_mnemonic(label);
    g_signal_connect_swapped(item, "activate", cb, data);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
    return item;
}

static GtkWidget* add_menu(GtkWidget* bar, const char* label) {
    GtkWidget* top = gtk_menu_item_new_with_mnemonic(label);
    GtkWidget* menu = gtk_menu_new();
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), menu);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), top);
    return menu;
}

static void add_check(GtkWidget* menu, const char* label, bool* flag) {
    GtkWidget* item = gtk_check_menu_item_new_with_mnemonic(label);
    gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item), *flag);
    g_signal_connect(item, "toggled", G_CALLBACK(+[](GtkCheckMenuItem* i, gpointer p) {
                         *(bool*)p = gtk_check_menu_item_get_active(i);
                     }), flag);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
}

static GtkWidget* build_menus() {
    GtkWidget* bar = gtk_menu_bar_new();

    GtkWidget* file = add_menu(bar, "_File");
    add_item(file, "Insert Disk _1...  (F3)", G_CALLBACK(+[](gpointer) { insert_disk_dialog(0); }));
    add_item(file, "Insert Disk _2...  (F4)", G_CALLBACK(+[](gpointer) { insert_disk_dialog(1); }));
    add_item(file, "_Next Side in Drive 1  (Shift+F3)", G_CALLBACK(+[](gpointer) { next_disk(0); }));
    add_item(file, "Ne_xt Side in Drive 2  (Shift+F4)", G_CALLBACK(+[](gpointer) { next_disk(1); }));
    add_item(file, "S_wap Drives 1 and 2  (Ctrl+F3)", G_CALLBACK(+[](gpointer) { swap_drives(); }));
    add_item(file, "_Eject Disk 1", G_CALLBACK(+[](gpointer) { g_emu->disk.eject(0); }));
    add_item(file, "E_ject Disk 2", G_CALLBACK(+[](gpointer) { g_emu->disk.eject(1); }));
    gtk_menu_shell_append(GTK_MENU_SHELL(file), gtk_separator_menu_item_new());
    add_item(file, "Sa_ve State...  (F2)", G_CALLBACK(+[](gpointer) { state_slots_dialog(true); }));
    add_item(file, "_Load State...  (Shift+F2)", G_CALLBACK(+[](gpointer) { state_slots_dialog(false); }));
    gtk_menu_shell_append(GTK_MENU_SHELL(file), gtk_separator_menu_item_new());
    add_item(file, "Save _Screenshot...", G_CALLBACK(+[](gpointer) { save_screenshot_dialog(); }));
    gtk_menu_shell_append(GTK_MENU_SHELL(file), gtk_separator_menu_item_new());
    add_item(file, "_Quit  (Ctrl+Q)", G_CALLBACK(+[](gpointer) { quit_app(); }));

    GtkWidget* edit = add_menu(bar, "_Edit");
    add_item(edit, "_Paste Text  (Shift+Insert)", G_CALLBACK(+[](gpointer) { paste_clipboard(); }));

    GtkWidget* machine = add_menu(bar, "_Machine");
    add_item(machine, "_Reset / Ctrl-Reset  (F12)", G_CALLBACK(+[](gpointer) { g_emu->ctrlReset(); }));
    add_item(machine, "_Power Cycle  (Ctrl+F12)", G_CALLBACK(+[](gpointer) { g_emu->powerCycle(); }));
    gtk_menu_shell_append(GTK_MENU_SHELL(machine), gtk_separator_menu_item_new());
    add_item(machine, "Re_wind...  (F7)", G_CALLBACK(+[](gpointer) { rewind_dialog(); }));
    add_item(machine, "_Back 5 Seconds  (Shift+F7)", G_CALLBACK(+[](gpointer) { back_seconds(5); }));
    add_check(machine, "_Keep Rewind History", &g_emu->rewind.enabled);
    gtk_menu_shell_append(GTK_MENU_SHELL(machine), gtk_separator_menu_item_new());
    add_check(machine, "_Warp Speed  (F8)", &g_emu->warp);
    add_check(machine, "_Fast Disk Access", &g_emu->fastDisk);
    add_check(machine, "_Caps Lock", &g_emu->capsLock);
    add_check(machine, "_Mute  (F9)", &g_emu->speaker.muted);

    GtkWidget* input = add_menu(bar, "_Input");
    GSList* group = nullptr;
    static const char* joyLabels[] = {"_Auto (gamepad, or the numeric keypad)", "_Gamepad", "_Numeric Keypad",
                                      "_Mouse", "N_o Joystick"};
    for (int m = 0; m <= Emulator::JOY_NONE; m++) {
        GtkWidget* item = gtk_radio_menu_item_new_with_mnemonic(group, joyLabels[m]);
        group = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(item));
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(item), g_emu->joyMode == m);
        g_signal_connect(item, "toggled", G_CALLBACK(set_joy_mode), GINT_TO_POINTER(m));
        gtk_menu_shell_append(GTK_MENU_SHELL(input), item);
    }

    GtkWidget* view = add_menu(bar, "_View");
    add_item(view, "_Color Monitor", G_CALLBACK(+[](gpointer) { g_emu->video.displayType = AppleIIVideo::COLOR; }));
    add_item(view, "_Green Monitor", G_CALLBACK(+[](gpointer) { g_emu->video.displayType = AppleIIVideo::MONO_GREEN; }));
    add_item(view, "_Amber Monitor", G_CALLBACK(+[](gpointer) { g_emu->video.displayType = AppleIIVideo::MONO_AMBER; }));
    add_item(view, "_White Monitor", G_CALLBACK(+[](gpointer) { g_emu->video.displayType = AppleIIVideo::MONO_WHITE; }));
    add_check(view, "_Scanlines  (F6)", &g_emu->video.scanlines);

    GtkWidget* help = add_menu(bar, "_Help");
    add_item(help, "_Keys", G_CALLBACK(+[](gpointer) {
        GtkWidget* m = gtk_message_dialog_new(
            GTK_WINDOW(g_window), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_OK,
            "F2         Save state (Shift+F2: load state)\n"
            "F3 / F4    Insert disk in drive 1 / 2\n"
            "Shift+F3   Next side of the disk in drive 1 (Shift+F4: drive 2)\n"
            "Ctrl+F3    Swap drives 1 and 2\n"
            "F5         Cycle color / green / amber / white monitor\n"
            "F6         Toggle scanlines\n"
            "F7         Rewind (Shift+F7: back 5 seconds)\n"
            "F8         Toggle warp speed\n"
            "F9         Mute\n"
            "F12        Reset (Ctrl-Reset)\n"
            "Ctrl+F12   Power cycle (reboot)\n"
            "Shift+Ins  Paste text\n"
            "Left Alt   Open Apple (joystick button 0)\n"
            "Right Alt  Closed Apple (joystick button 1)\n"
            "Joystick   Any Linux joystick/gamepad (/dev/input/js*)\n"
            "Keypad     Without one: 1-9 joystick, 0 and . buttons\n"
            "           (Input menu: keypad, mouse or none)\n"
            "Ctrl+Q     Quit");
        gtk_dialog_run(GTK_DIALOG(m));
        gtk_widget_destroy(m);
        g_lastTick = std::chrono::steady_clock::now();
    }));
    return bar;
}

static void runGTK(int argc, char* argv[]) {
    gtk_init(&argc, &argv);

    g_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(g_window), 1120, 800);

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(g_window), box);
    gtk_box_pack_start(GTK_BOX(box), build_menus(), FALSE, FALSE, 0);

    g_drawing = gtk_drawing_area_new();
    gtk_widget_set_size_request(g_drawing, 560, 384);
    gtk_box_pack_start(GTK_BOX(box), g_drawing, TRUE, TRUE, 0);
    gtk_widget_add_events(g_drawing, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK);

    g_signal_connect(g_drawing, "draw", G_CALLBACK(on_draw), NULL);
    g_signal_connect(g_drawing, "button-press-event", G_CALLBACK(on_click), NULL);
    g_signal_connect(g_drawing, "button-release-event", G_CALLBACK(on_unclick), NULL);
    g_signal_connect(g_drawing, "motion-notify-event", G_CALLBACK(on_motion), NULL);
    g_signal_connect(g_window, "key-press-event", G_CALLBACK(on_key_press), NULL);
    g_signal_connect(g_window, "key-release-event", G_CALLBACK(on_key_release), NULL);
    g_signal_connect(g_window, "focus-out-event", G_CALLBACK(on_focus_out), NULL);
    g_signal_connect(g_window, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer) {
                         g_emu->running = false;
                         gtk_main_quit();
                     }), NULL);

    gtk_widget_set_can_focus(g_drawing, TRUE);
    gtk_widget_show_all(g_window);
    if (g_emu->builtinROM) notice("No Apple ROM given: test ROM, no BASIC");
    gtk_widget_grab_focus(g_drawing);
    update_title();

    g_lastTick = std::chrono::steady_clock::now();
    // Run below GTK's redraw/input priority so the window stays responsive
    // even when warp mode keeps the emulator busy.
    g_timeout_add_full(G_PRIORITY_DEFAULT_IDLE, 10, cpu_tick, NULL, NULL);
    gtk_main();
}
#endif

// ---------------------------------------------------------------------------
// ncurses frontend (text screen only)

static void runNCurses() {
    Emulator& e = *g_emu;
    initscr();
    raw();
    noecho();
    keypad(stdscr, TRUE);
    nodelay(stdscr, TRUE);
    curs_set(0);
    set_escdelay(25);
    if (has_colors()) {
        start_color();
        init_pair(1, COLOR_GREEN, COLOR_BLACK);
        attron(COLOR_PAIR(1));
    }

    auto last = std::chrono::steady_clock::now();
    while (e.running) {
        int ch;
        while ((ch = getch()) != ERR) {
            if (ch == 17) { e.running = false; break; }  // Ctrl+Q
            switch (ch) {
            case KEY_F(12): e.ctrlReset(); continue;
            case KEY_F(8): e.warp = !e.warp; continue;
            case KEY_BACKSPACE: case 127: case KEY_LEFT: e.pressKey(0x08); continue;
            case KEY_RIGHT: e.pressKey(0x15); continue;
            case KEY_UP: e.pressKey(0x0B); continue;
            case KEY_DOWN: e.pressKey(0x0A); continue;
            case KEY_DC: e.pressKey(0x7F); continue;
            case '\n': case KEY_ENTER: e.pressKey('\r'); continue;
            }
            if (ch >= 0 && ch < 128) e.pressKey(e.applyCaps((uint8_t)ch));
        }

        auto now = std::chrono::steady_clock::now();
        double elapsed = std::chrono::duration<double>(now - last).count();
        last = now;
        pollJoystick(e);
        e.advance(elapsed, 0.015);

        erase();
        int cols = e.video.textColumns();
        for (int r = 0; r < 24; r++) {
            for (int c = 0; c < cols; c++) {
                bool inv = e.video.textInverseAt(r, c);
                if (inv) attron(A_REVERSE);
                mvaddch(r, c, e.video.textCharAt(r, c));
                if (inv) attroff(A_REVERSE);
            }
        }
        if (!e.video.text) mvprintw(24, 0, "[graphics mode - text page shown]");
        mvprintw(25, 0, "%s", e.statusText().c_str());
        refresh();
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    endwin();
}

// ---------------------------------------------------------------------------
// Headless mode: run for a fixed emulated time, then dump the screen

static bool writePNG(const std::string& path, const uint32_t* fb, int w, int h);

static void runHeadless(double seconds, const std::string& screenshot) {
    Emulator& e = *g_emu;
    uint64_t total = (uint64_t)(seconds * CPU_HZ);
    uint64_t done = 0;
    while (done < total) {
        uint64_t n = std::min<uint64_t>(CYCLES_PER_FRAME, total - done);
        e.updateGamePort();
        e.run(n);
        done += n;
    }
    e.speaker.update(e.cpu.totalCycles, CPU_HZ, true);
    std::cout << e.screenText();
    if (!screenshot.empty()) {
        e.video.render(e.frameCount());
        if (!writePNG(screenshot, e.video.framebuffer, AppleIIVideo::FB_WIDTH, AppleIIVideo::FB_HEIGHT))
            std::cerr << "Failed to write " << screenshot << "\n";
    }
}

#ifdef WITH_GTK
static bool writePNG(const std::string& path, const uint32_t* fb, int w, int h) {
    cairo_surface_t* surf =
        cairo_image_surface_create_for_data((unsigned char*)fb, CAIRO_FORMAT_RGB24, w, h, w * 4);
    cairo_status_t st = cairo_surface_write_to_png(surf, path.c_str());
    cairo_surface_destroy(surf);
    return st == CAIRO_STATUS_SUCCESS;
}
#else
static bool writePNG(const std::string& path, const uint32_t* fb, int w, int h) {
    // Without cairo, write a binary PPM instead
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f << "P6\n" << w << " " << h << "\n255\n";
    for (int i = 0; i < w * h; i++) {
        char rgb[3] = {(char)(fb[i] >> 16), (char)(fb[i] >> 8), (char)fb[i]};
        f.write(rgb, 3);
    }
    return (bool)f;
}
#endif

// ---------------------------------------------------------------------------

// Save-state slots: $XDG_DATA_HOME/appleiie/states (~/.local/share/...)
static std::string stateFolder() {
    const char* xdg = getenv("XDG_DATA_HOME");
    const char* home = getenv("HOME");
    std::string base = xdg && *xdg ? xdg : (home && *home ? std::string(home) + "/.local/share" : std::string("."));
    return base + "/appleiie/states";
}

static bool isDiskImage(const std::string& name) {
    size_t dot = name.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string e = name.substr(dot + 1);
    for (char& c : e) c = (char)tolower((unsigned char)c);
    return e == "dsk" || e == "do" || e == "po" || e == "nib" || e == "woz";
}

static void usage(const char* prog) {
    std::cerr
        << "Usage: " << prog << " [options] [rom.bin] [disk1] [disk2] [more disks...]\n\n"
        << "ROM:   12K Apple ][/][+ ROM or 16K Apple //e (enhanced) ROM; without one, the\n"
        << "       built-in test ROM runs (DOS 3.3 disks boot, but there is no BASIC)\n"
        << "Disks: .dsk / .do (DOS 3.3 order), .po (ProDOS order), .nib, .woz\n\n"
        << "Options:\n"
        << "  -ncurses             Text-only terminal frontend\n"
        << "  -input FILE          Type the contents of FILE (e.g. a BASIC listing)\n"
        << "  -type TEXT           Type TEXT after boot (\\n = Return, \\p = pause 1 second)\n"
        << "  -wp                  Insert disks write-protected\n"
        << "  -mono                Start with a green monochrome monitor\n"
        << "  -nosound             Disable audio\n"
        << "  -warp                Start in warp (unthrottled) mode\n"
        << "  -headless SECONDS    Run without a display for SECONDS of emulated\n"
        << "                       time, then print the text screen\n"
        << "  -screenshot FILE     With -headless, also save the screen as PNG\n"
        << "  -state FILE          Start from a save state (.st1 ... .st4)\n"
        << "  -joystick MODE       auto (gamepad, else the numeric keypad), gamepad,\n"
        << "                       keypad, mouse or none\n"
        << "  -savestate FILE      With -headless, save the state at the end\n"
        << "  -debug               Write debug.log\n\n"
        << "Examples:\n"
        << "  " << prog << " apple2e.rom dos33.dsk\n"
        << "  " << prog << " -ncurses -input hello.bas apple2e.rom\n";
}

int main(int argc, char* argv[]) {
    bool useNcurses = false, writeProtect = false, mono = false, noSound = false, warp = false;
    double headless = -1;
    std::string inputFile, typeText, screenshot, rom, stateFile, saveStateFile, joyMode;
    std::vector<std::string> disks;

    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for " << a << "\n";
                exit(1);
            }
            return argv[++i];
        };
        if (a == "-ncurses") useNcurses = true;
        else if (a == "-input") inputFile = next();
        else if (a == "-type") typeText = next();
        else if (a == "-wp") writeProtect = true;
        else if (a == "-mono") mono = true;
        else if (a == "-nosound") noSound = true;
        else if (a == "-warp") warp = true;
        else if (a == "-headless") headless = atof(next().c_str());
        else if (a == "-screenshot") screenshot = next();
        else if (a == "-state") stateFile = next();
        else if (a == "-joystick") joyMode = next();
        else if (a == "-savestate") saveStateFile = next();
        else if (a == "-debug") debugLog.open("debug.log", std::ios::trunc);
        else if (a == "-h" || a == "-help" || a == "--help") { usage(argv[0]); return 0; }
        else if (!a.empty() && a[0] == '-') { std::cerr << "Unknown option " << a << "\n"; usage(argv[0]); return 1; }
        else if (rom.empty() && !isDiskImage(a)) rom = a;
        else disks.push_back(a);
    }

    static Emulator emu;
    g_emu = &emu;
    emu.wallClock = wallClockSeconds;
    if (rom.empty()) emu.loadBuiltinROM();
    else if (!emu.loadROM(rom)) return 1;
    emu.diskSet = disks;   // more than two: Shift+F3 goes through them
    for (size_t d = 0; d < disks.size() && d < 2; d++) {
        if (!emu.insertDisk((int)d, disks[d], writeProtect))
            std::cerr << "Warning: could not load disk " << d + 1 << ": " << disks[d] << "\n";
    }
    if (mono) emu.video.displayType = AppleIIVideo::MONO_GREEN;
    emu.warp = warp;
    static const char* joyNames[] = {"auto", "gamepad", "keypad", "mouse", "none"};
    for (int m = 0; m <= Emulator::JOY_NONE; m++)
        if (joyMode == joyNames[m]) emu.joyMode = (Emulator::JoyMode)m;
    if (!joyMode.empty() && emu.joyMode == Emulator::JOY_AUTO && joyMode != "auto")
        std::cerr << "Unknown -joystick " << joyMode << " (auto, gamepad, keypad, mouse or none)\n";
    emu.powerCycle();
    emu.stateFolder = stateFolder();
    if (!stateFile.empty()) {
        std::string err;
        if (!emu.loadStateFile(stateFile, err)) std::cerr << "Could not load " << stateFile << ": " << err << "\n";
    }

    if (!inputFile.empty()) {
        std::ifstream in(inputFile);
        if (!in) std::cerr << "Warning: could not open input file " << inputFile << "\n";
        else emu.typeText(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
    }
    if (!typeText.empty()) emu.typeText(typeText);

    if (headless >= 0) {
        runHeadless(headless, screenshot);
        if (!saveStateFile.empty()) {
            std::string err;
            if (!emu.saveStateFile(saveStateFile, err)) std::cerr << "Could not save " << saveStateFile << ": " << err << "\n";
        }
    } else {
        if (!noSound && !emu.speaker.start())
            fprintf(stderr, "Audio unavailable; running without sound.\n");
#ifdef WITH_GTK
        if (useNcurses) runNCurses();
        else runGTK(argc, argv);
#else
        runNCurses();
#endif
    }
    emu.speaker.stop();
    emu.disk.flushAll();
    return 0;
}
