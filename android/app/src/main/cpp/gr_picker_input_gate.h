#ifndef GR_PICKER_INPUT_GATE_H
#define GR_PICKER_INPUT_GATE_H

#include <cstdint>

class GrPickerInputGate {
public:
    void block() { blocked_ = true; }
    void unblock(int64_t input_ns, int64_t sensor_ns) {
        input_ns_ = input_ns;
        sensor_ns_ = sensor_ns;
        blocked_ = false;
    }

    bool blocked() const { return blocked_; }
    bool accepts_input(int64_t event_ns) const { return !blocked_ && event_ns >= input_ns_; }
    bool accepts_sensor(int64_t event_ns) const { return !blocked_ && event_ns >= sensor_ns_; }

private:
    bool blocked_ = false;
    int64_t input_ns_ = 0;  // Input events use CLOCK_MONOTONIC.
    int64_t sensor_ns_ = 0; // Sensor events use CLOCK_BOOTTIME.
};

#endif
