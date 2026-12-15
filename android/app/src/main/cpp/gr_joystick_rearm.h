#ifndef GR_JOYSTICK_REARM_H
#define GR_JOYSTICK_REARM_H

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

class GrJoystickRearm {
public:
    using Axes = std::array<float, 8>; // Left X/Y, right X/Y, L/R triggers, hat X/Y.

    void clear() { devices_.clear(); }

    void include(int32_t id) {
        for (const auto &device : devices_) {
            if (device.id == id) return;
        }
        devices_.push_back({id, 0xff});
    }

    void filter(int32_t id, Axes &axes) {
        for (auto &device : devices_) {
            if (device.id == id) {
                filter_pending(device.pending, axes);
                return;
            }
        }
    }

private:
    struct Device { int32_t id; unsigned pending; };

    static void filter_pending(unsigned &pending, Axes &axes) {
        constexpr Axes neutral{0.08f, 0.08f, 0.08f, 0.08f, 0.25f, 0.25f, 0.25f, 0.25f};
        for (std::size_t i = 0; pending && i < axes.size(); ++i) {
            unsigned bit = 1u << i;
            if (!(pending & bit)) continue;
            if (std::fabs(axes[i]) <= neutral[i]) pending &= ~bit;
            axes[i] = 0;
        }
    }

    std::vector<Device> devices_;
};

#endif
