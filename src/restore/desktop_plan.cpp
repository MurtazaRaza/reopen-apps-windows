#include "restore/desktop_plan.h"

#include "core/strutil.h"

namespace reopener {

DesktopPlan PlanDesktops(const std::vector<DesktopRecord>& saved,
                         const std::vector<std::string>& currentIds,
                         const std::vector<bool>& needed) {
    DesktopPlan plan;
    plan.target.assign(saved.size(), -1);
    std::vector<bool> claimed(currentIds.size(), false);

    // 1. Same ID.
    for (size_t s = 0; s < saved.size(); ++s) {
        if (saved[s].guid.empty()) continue;
        const std::string want = ToLowerAscii(saved[s].guid);
        for (size_t c = 0; c < currentIds.size(); ++c) {
            if (!claimed[c] && ToLowerAscii(currentIds[c]) == want) {
                plan.target[s] = static_cast<int>(c);
                claimed[c] = true;
                break;
            }
        }
    }

    // 2. Same position.
    for (size_t s = 0; s < saved.size(); ++s) {
        if (plan.target[s] >= 0) continue;
        if (s < currentIds.size() && !claimed[s]) {
            plan.target[s] = static_cast<int>(s);
            claimed[s] = true;
        }
    }

    // 3. First unclaimed, then 4. a new one if a window needs it.
    for (size_t s = 0; s < saved.size(); ++s) {
        if (plan.target[s] >= 0) continue;
        for (size_t c = 0; c < currentIds.size(); ++c) {
            if (!claimed[c]) {
                plan.target[s] = static_cast<int>(c);
                claimed[c] = true;
                break;
            }
        }
        if (plan.target[s] >= 0) continue;
        if (s < needed.size() && needed[s]) {
            plan.target[s] = static_cast<int>(currentIds.size()) + plan.toCreate;
            ++plan.toCreate;
        }
    }
    return plan;
}

}  // namespace reopener
