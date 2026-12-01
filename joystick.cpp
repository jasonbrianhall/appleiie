#include "joystick.h"
#include <cstdio>

#ifdef __linux__
#include <cerrno>
#include <fcntl.h>
#include <linux/joystick.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

HostJoystick::~HostJoystick() { closeDev(); }

void HostJoystick::closeDev() {
#ifdef __linux__
    if (fd >= 0) {
        close(fd);
        printf("Joystick disconnected: %s\n", devName.c_str());
    }
#endif
    fd = -1;
    devName.clear();
    for (bool& b : button) b = false;
}

void HostJoystick::tryOpen() {
#ifdef __linux__
    for (int i = 0; i < 8; i++) {
        std::string path = "/dev/input/js" + std::to_string(i);
        int f = open(path.c_str(), O_RDONLY | O_NONBLOCK);
        if (f < 0) continue;
        char name[128] = "joystick";
        ioctl(f, JSIOCGNAME(sizeof(name)), name);
        fd = f;
        devName = name;
        for (uint8_t& p : paddle) p = 127;
        printf("Joystick connected: %s (%s)\n", devName.c_str(), path.c_str());
        return;
    }
#endif
}

void HostJoystick::poll() {
#ifdef __linux__
    if (fd < 0) {
        // Look for a newly plugged-in joystick about once a second
        if (++pollsSinceScan < 60) return;
        pollsSinceScan = 0;
        tryOpen();
        if (fd < 0) return;
    }
    js_event ev;
    for (;;) {
        ssize_t n = read(fd, &ev, sizeof(ev));
        if (n != (ssize_t)sizeof(ev)) {
            if (n < 0 && errno != EAGAIN) closeDev();  // unplugged
            return;
        }
        uint8_t type = ev.type & ~JS_EVENT_INIT;
        if (type == JS_EVENT_AXIS && ev.number < 4) {
            // -32767..32767 -> 0..255
            paddle[ev.number] = (uint8_t)(((int)ev.value + 32768) * 255 / 65535);
        } else if (type == JS_EVENT_BUTTON && ev.number < 3) {
            button[ev.number] = ev.value != 0;
        }
    }
#endif
}
