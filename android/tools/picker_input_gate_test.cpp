#include "../app/src/main/cpp/gr_picker_input_gate.h"

#include <cassert>

int main() {
    GrPickerInputGate gate;
    // Sensor time includes earlier suspend, unlike key and motion event time.
    assert(gate.accepts_sensor(10000));
    gate.block();
    assert(!gate.accepts_input(101));
    assert(!gate.accepts_sensor(10001));

    gate.unblock(102, 10002);
    // These events arrived after the close but were captured before it.
    assert(!gate.accepts_input(101));
    assert(!gate.accepts_sensor(10001));
    assert(gate.accepts_input(102));
    assert(gate.accepts_sensor(10002));
}
