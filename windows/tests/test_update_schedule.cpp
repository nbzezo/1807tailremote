#include "UpdateSchedule.h"
#include <cstdlib>

static void require(bool ok) { if (!ok) std::abort(); }
int main() {
    tv::updater::UpdateSchedule schedule;
    require(schedule.due(20261215, 8)); // Startup before 09:00.
    require(!schedule.due(20261215, 8));
    require(schedule.due(20261215, 9));
    require(!schedule.due(20261215, 9));
    require(!schedule.due(20261215, 23));
    require(!schedule.due(20261216, 0));
    require(!schedule.due(20261216, 8));
    require(schedule.due(20261216, 11)); // Wake after scheduled time.
    require(!schedule.due(20261216, 12));
    require(schedule.due(20270101, 10)); // Sleep through days/month/year boundary.
    tv::updater::UpdateSchedule reopened;
    require(reopened.due(20270101, 14)); // Every process launch checks.
    require(!reopened.due(20270101, 15)); // No extra daily check after late startup.
    require(reopened.due(20270102, 9));
}
