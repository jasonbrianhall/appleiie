#include "cpu.h"
#include "disk.h"
#include "joystick.h"
#include "memory.h"
#include "ppu.h"
#include "speaker.h"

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

static const double CPU_HZ = 1020484.0;      // NTSC Apple II clock
static const uint64_t CYCLES_PER_FRAME = 17030;  // 262 lines x 65 cycles

// ---------------------------------------------------------------------------
// The machine

class Emulator {
public:
    AppleIIMemory mem;
    AppleIIVideo video{&mem};
    AppleIIKeyboard keyboard;
    DiskII disk;
    Speaker speaker;
    CPU6502 cpu{&mem};
    HostJoystick joystick;
    bool appleKey[2] = {false, false};  // Open/Closed Apple held on the keyboard

    bool warp = false;          // run as fast as possible
    bool fastDisk = true;       // run at full speed while a drive motor is on
    bool capsLock = true;       // force typed letters to upper case
    bool running = true;
    std::deque<uint16_t> typeQueue;   // 0x100 = pause one second
    uint64_t typePauseUntil = 0;

    Emulator() {
        mem.video = &video;
        mem.keyboard = &keyboard;
        mem.disk = &disk;
        mem.speaker = &speaker;
        mem.cycles = &cpu.totalCycles;
        disk.cycles = &cpu.totalCycles;
    }

    bool loadROM(const std::string& path) {
        std::string err;
        if (!mem.loadROM(path, err)) {
            std::cerr << "Error loading ROM: " << err << "\n";
            return false;
        }
        cpu.is65C02 = mem.model == AppleModel::APPLE_IIE_ENHANCED;
        static const char* names[] = {"Apple ][+", "Apple //e", "Apple //e (enhanced)"};
        printf("ROM: %s -> %s\n", path.c_str(), names[(int)mem.model]);
        return true;
    }

    const char* modelName() const {
        switch (mem.model) {
        case AppleModel::APPLE_II_PLUS: return "Apple ][+";
        case AppleModel::APPLE_IIE: return "Apple //e";
        default: return "Apple //e Enhanced";
        }
    }

    void powerCycle() {
        mem.powerOn();
        video.text = true;
        video.mixed = video.page2 = video.hires = false;
        cpu.regA = cpu.regX = cpu.regY = 0;
        cpu.regSP = 0xFF;
        cpu.regP = 0x24;
        cpu.reset();
    }

    void ctrlReset() {
        mem.reset();
        cpu.reset();
    }

    void typeText(const std::string& s) {
        for (size_t i = 0; i < s.size(); i++) {
            char c = s[i];
            if (c == '\\' && i + 1 < s.size() && s[i + 1] == 'n') {
                typeQueue.push_back('\r');
                i++;
            } else if (c == '\\' && i + 1 < s.size() && s[i + 1] == 'p') {
                typeQueue.push_back(0x100);
                i++;
            } else if (c == '\n' || c == '\r') {
                if (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n') i++;
                typeQueue.push_back('\r');
            } else if (c == '\t') {
                typeQueue.push_back(' ');
            } else if ((unsigned char)c >= 32 && (unsigned char)c < 127) {
                typeQueue.push_back(applyCaps((uint8_t)c));
            }
        }
    }

    uint8_t applyCaps(uint8_t c) const {
        if ((capsLock || mem.model == AppleModel::APPLE_II_PLUS) && c >= 'a' && c <= 'z') return c - 32;
        return c;
    }

    void pressKey(uint8_t c) {
        keyboard.injectKey(c);
    }

    // Run the CPU for the given number of cycles
    void run(uint64_t n) {
        uint64_t target = cpu.totalCycles + n;
        while (cpu.totalCycles < target) {
            // Feed queued/pasted text once the program has read the last key
            if (!typeQueue.empty() && typeQueue.front() == 0x100 && cpu.totalCycles >= typePauseUntil) {
                typeQueue.pop_front();
                typePauseUntil = cpu.totalCycles + (uint64_t)CPU_HZ;
            }
            if (!typeQueue.empty() && cpu.totalCycles >= typePauseUntil && keyboard.waitingForKey()) {
                keyboard.injectKey((uint8_t)typeQueue.front());
                typeQueue.pop_front();
            }
            for (int i = 0; i < 64 && cpu.totalCycles < target; i++) cpu.executeInstruction();
        }
        disk.updateMotor();
    }

    bool fullSpeed() const { return warp || (fastDisk && disk.isMotorOn()); }

    uint64_t frameCount() const { return cpu.totalCycles / CYCLES_PER_FRAME; }

    // Copy joystick and Apple-key state to the game port. With no joystick
    // the paddle inputs read like an empty port (timer runs to the maximum).
    void updateGamePort() {
        joystick.poll();
        bool js = joystick.connected();
        for (int i = 0; i < 4; i++) mem.paddle[i] = js ? joystick.paddle[i] : 255;
        mem.button[0] = appleKey[0] || (js && joystick.button[0]);
        mem.button[1] = appleKey[1] || (js && joystick.button[1]);
        mem.button[2] = js && joystick.button[2];
    }

    // Advance emulation by wall-clock time elapsed (seconds).
    void advance(double seconds, double maxWallSeconds) {
        updateGamePort();
        if (fullSpeed()) {
            auto start = std::chrono::steady_clock::now();
            do {
                run(CYCLES_PER_FRAME);
            } while (fullSpeed() &&
                     std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < maxWallSeconds);
            speaker.update(cpu.totalCycles, CPU_HZ, true);
        } else {
            seconds = std::min(seconds, 0.1);
            run((uint64_t)(seconds * CPU_HZ));
            speaker.update(cpu.totalCycles, CPU_HZ, false);
        }
    }

    std::string screenText() const {
        std::string out;
        int cols = video.textColumns();
        for (int r = 0; r < 24; r++) {
            std::string line;
            for (int c = 0; c < cols; c++) line += video.textCharAt(r, c);
            line.erase(line.find_last_not_of(' ') + 1);
            out += line + "\n";
        }
        return out;
    }

    std::string statusText() const {
        std::string s = modelName();
        for (int d = 0; d < 2; d++) {
            const DiskII::Drive& drv = disk.drive(d);
            s += "  |  D" + std::to_string(d + 1) + ": ";
            if (drv.loaded) {
                std::string name = drv.path.substr(drv.path.find_last_of("/\\") + 1);
                s += name;
                if (drv.writeProtected) s += " (WP)";
            } else {
                s += "empty";
            }
            if (disk.isMotorOn() && disk.currentDrive() == d) s += " [T" + std::to_string(disk.currentTrack(d)) + "]";
        }
        if (joystick.connected()) s += "  |  Joystick";
        if (warp) s += "  |  WARP";
        return s;
    }
};

static Emulator* g_emu = nullptr;

// ---------------------------------------------------------------------------
// GTK frontend

#ifdef WITH_GTK
#include <gtk/gtk.h>

static GtkWidget* g_window = nullptr;
static GtkWidget* g_drawing = nullptr;
static std::set<guint16> g_keysHeld;
static std::chrono::steady_clock::time_point g_lastTick;
static std::string g_lastTitle;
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

static void update_title() {
    std::string t = g_emu->statusText();
    if (t != g_lastTitle) {
        gtk_window_set_title(GTK_WINDOW(g_window), t.c_str());
        g_lastTitle = t;
    }
}

static gboolean cpu_tick(gpointer) {
    Emulator& e = *g_emu;
    if (!e.running) return FALSE;
    auto now = std::chrono::steady_clock::now();
    double elapsed = std::chrono::duration<double>(now - g_lastTick).count();
    g_lastTick = now;
    e.advance(elapsed, 0.008);  // in warp, spend at most ~8 ms per tick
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
        if (!g_emu->disk.loadDisk(drive, fn)) {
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

static void quit_app() {
    g_emu->running = false;
    gtk_main_quit();
}

static void cycle_display() {
    AppleIIVideo& v = g_emu->video;
    v.displayType = (AppleIIVideo::DisplayType)((v.displayType + 1) % 4);
}

static gboolean on_key_press(GtkWidget*, GdkEventKey* ev, gpointer) {
    Emulator& e = *g_emu;
    guint kv = ev->keyval;
    bool ctrl = ev->state & GDK_CONTROL_MASK;
    bool shift = ev->state & GDK_SHIFT_MASK;

    switch (kv) {
    case GDK_KEY_F3: insert_disk_dialog(0); return TRUE;
    case GDK_KEY_F4: insert_disk_dialog(1); return TRUE;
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
    g_keysHeld.clear();
    g_emu->keyboard.setKeyHeld(false);
    g_emu->appleKey[0] = g_emu->appleKey[1] = false;
    return FALSE;
}

static gboolean on_click(GtkWidget* w, GdkEventButton*, gpointer) {
    gtk_widget_grab_focus(w);
    return TRUE;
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
    add_item(file, "_Eject Disk 1", G_CALLBACK(+[](gpointer) { g_emu->disk.eject(0); }));
    add_item(file, "E_ject Disk 2", G_CALLBACK(+[](gpointer) { g_emu->disk.eject(1); }));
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
    add_check(machine, "_Warp Speed  (F8)", &g_emu->warp);
    add_check(machine, "_Fast Disk Access", &g_emu->fastDisk);
    add_check(machine, "_Caps Lock", &g_emu->capsLock);
    add_check(machine, "_Mute  (F9)", &g_emu->speaker.muted);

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
            "F3 / F4    Insert disk in drive 1 / 2\n"
            "F5         Cycle color / green / amber / white monitor\n"
            "F6         Toggle scanlines\n"
            "F8         Toggle warp speed\n"
            "F9         Mute\n"
            "F12        Reset (Ctrl-Reset)\n"
            "Ctrl+F12   Power cycle (reboot)\n"
            "Shift+Ins  Paste text\n"
            "Left Alt   Open Apple (joystick button 0)\n"
            "Right Alt  Closed Apple (joystick button 1)\n"
            "Joystick   Any Linux joystick/gamepad (/dev/input/js*)\n"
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
    gtk_widget_add_events(g_drawing, GDK_BUTTON_PRESS_MASK);

    g_signal_connect(g_drawing, "draw", G_CALLBACK(on_draw), NULL);
    g_signal_connect(g_drawing, "button-press-event", G_CALLBACK(on_click), NULL);
    g_signal_connect(g_window, "key-press-event", G_CALLBACK(on_key_press), NULL);
    g_signal_connect(g_window, "key-release-event", G_CALLBACK(on_key_release), NULL);
    g_signal_connect(g_window, "focus-out-event", G_CALLBACK(on_focus_out), NULL);
    g_signal_connect(g_window, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer) {
                         g_emu->running = false;
                         gtk_main_quit();
                     }), NULL);

    gtk_widget_set_can_focus(g_drawing, TRUE);
    gtk_widget_show_all(g_window);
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

static void usage(const char* prog) {
    std::cerr
        << "Usage: " << prog << " [options] <rom.bin> [disk1] [disk2]\n\n"
        << "ROM:   12K Apple ][/][+ ROM or 16K Apple //e (enhanced) ROM\n"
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
        << "  -debug               Write debug.log\n\n"
        << "Examples:\n"
        << "  " << prog << " apple2e.rom dos33.dsk\n"
        << "  " << prog << " -ncurses -input hello.bas apple2e.rom\n";
}

int main(int argc, char* argv[]) {
    bool useNcurses = false, writeProtect = false, mono = false, noSound = false, warp = false;
    double headless = -1;
    std::string inputFile, typeText, screenshot, rom;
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
        else if (a == "-debug") debugLog.open("debug.log", std::ios::trunc);
        else if (a == "-h" || a == "-help" || a == "--help") { usage(argv[0]); return 0; }
        else if (!a.empty() && a[0] == '-') { std::cerr << "Unknown option " << a << "\n"; usage(argv[0]); return 1; }
        else if (rom.empty()) rom = a;
        else disks.push_back(a);
    }
    if (rom.empty()) {
        usage(argv[0]);
        return 1;
    }

    static Emulator emu;
    g_emu = &emu;
    if (!emu.loadROM(rom)) return 1;
    for (size_t d = 0; d < disks.size() && d < 2; d++) {
        if (!emu.disk.loadDisk((int)d, disks[d], writeProtect))
            std::cerr << "Warning: could not load disk " << d + 1 << ": " << disks[d] << "\n";
    }
    if (mono) emu.video.displayType = AppleIIVideo::MONO_GREEN;
    emu.warp = warp;
    emu.powerCycle();

    if (!inputFile.empty()) {
        std::ifstream in(inputFile);
        if (!in) std::cerr << "Warning: could not open input file " << inputFile << "\n";
        else emu.typeText(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
    }
    if (!typeText.empty()) emu.typeText(typeText);

    if (headless >= 0) {
        runHeadless(headless, screenshot);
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
