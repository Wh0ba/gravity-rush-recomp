#include "../app/src/main/cpp/gr_joystick_rearm.h"

#include <cassert>

int main() {
    GrJoystickRearm rearm;
    GrJoystickRearm::Axes held{0.7f, 0, 0, 0, 1, 0, -1, 0};
    auto sample = held;
    rearm.filter(1, sample);
    assert(sample == held);

    rearm.reset();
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

    rearm.reset();
    sample = held;
    rearm.filter(1, sample);
    assert(sample == GrJoystickRearm::Axes{});
}
