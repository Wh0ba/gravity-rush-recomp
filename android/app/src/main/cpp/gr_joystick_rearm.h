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

    void reset() {
        enabled_ = true;
        devices_.clear();
    }

    void filter(int32_t id, Axes &axes) {
        if (!enabled_) return;
        for (auto &device : devices_) {
            if (device.id == id) {
                filter_pending(device.pending, axes);
                return;
            }
        }
        // The dialog owned the controller events. Treat each axis as held until
        // we observe it neutral, even if some other axis or device moved first.
        auto &device = devices_.emplace_back(Device{id, 0xff});
        filter_pending(device.pending, axes);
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
    bool enabled_ = false;
};

#endif
