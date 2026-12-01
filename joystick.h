// joystick.h - host joystick/gamepad -> Apple II game port (Linux /dev/input/js*)
#ifndef JOYSTICK_H
#define JOYSTICK_H

#include <cstdint>
#include <string>

class HostJoystick {
public:
    ~HostJoystick();

    // Read pending events. Opens the first joystick found (and re-checks
    // periodically if none is connected). Call regularly, e.g. every frame.
    void poll();

    bool connected() const { return fd >= 0; }
    const std::string& name() const { return devName; }

    // Apple II game port values (valid when connected)
    uint8_t paddle[4] = {127, 127, 127, 127};
    bool button[3] = {false, false, false};

private:
    int fd = -1;
    std::string devName;
    int pollsSinceScan = 1000;
    void tryOpen();
    void closeDev();
};

#endif
