#pragma once
#include <cstdint>

namespace tv::updater {
// Poll with local calendar time. One startup check and one check per day at/after 09:00.
class UpdateSchedule {
    bool started_ = false;
    uint32_t checkedDate_ = 0;
public:
    bool due(uint32_t date, unsigned hour) {
        if (!started_) {
            started_ = true;
            if (hour >= 9) checkedDate_ = date;
            return true;
        }
        if (hour < 9 || checkedDate_ == date) return false;
        checkedDate_ = date;
        return true;
    }
};
} // namespace tv::updater
