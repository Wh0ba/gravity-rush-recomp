#include "../app/src/main/cpp/gr_joystick_rearm.h"

#include <cassert>

int main() {
    GrJoystickRearm rearm;
    GrJoystickRearm::Axes held{0.7f, 0, 0, 0, 1, 0, -1, 0};
    auto sample = held;
    rearm.filter(1, sample);
    assert(sample == held);

    rearm.include(1);
    rearm.include(2);
    sample = held;
    rearm.filter(1, sample);
    assert(sample == GrJoystickRearm::Axes{});

    // A neutral sample from a second controller cannot rearm the first.
    rearm.filter(2, sample);
    sample = held;
    sample[1] = 0.8f;
    sample[6] = 1;
    rearm.filter(1, sample);
    assert(sample[0] == 0 && sample[1] == 0.8f && sample[4] == 0 && sample[6] == 0);

    // Release the hat without releasing the trigger or stick.
    sample = held;
    sample[6] = 0;
    rearm.filter(1, sample);
    sample = held;
    rearm.filter(1, sample);
    assert(sample[0] == 0 && sample[4] == 0 && sample[6] == -1);

    sample = {};
    rearm.filter(1, sample);
    sample = held;
    rearm.filter(1, sample);
    assert(sample == held);

    rearm.clear();
    rearm.include(3); // Observed in the picker before Android updated its device list.
    rearm.include(1); // Present in Android's snapshot at close.
    sample = held;
    rearm.filter(4, sample);
    assert(sample == held); // Connected after the picker closed.
    rearm.filter(3, sample);
    assert(sample == GrJoystickRearm::Axes{});
    sample = held;
    rearm.filter(1, sample);
    assert(sample == GrJoystickRearm::Axes{});

    rearm.clear();
    sample = held;
    rearm.filter(1, sample);
    assert(sample == held); // Disconnected before handoff; nothing remains latched.
}
