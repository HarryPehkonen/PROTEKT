#include "protekt/sim/sight.hpp"

#include <algorithm>

#include "protekt/sim/projectile.hpp"

namespace protekt::sim {

bool radar_reaches(const Unit& viewer, const Unit& other) noexcept {
    if (!viewer.alive || !other.alive) {
        return false;
    }
    const std::int64_t radius = static_cast<std::int64_t>(sight_radius_tiles(viewer.kind));
    if (radius == 0) {
        return false;
    }
    const std::int64_t reach = radius * Fixed::kOne;
    const std::int64_t dx = static_cast<std::int64_t>(other.x.raw) - viewer.x.raw;
    const std::int64_t dy = static_cast<std::int64_t>(other.y.raw) - viewer.y.raw;
    return (dx * dx) + (dy * dy) <= reach * reach;
}

bool on_own_radar(const Unit& viewer, const Unit& other, std::uint64_t seed) noexcept {
    return radar_reaches(viewer, other)
           && can_see(seed, viewer.x, viewer.y, other.x, other.y, other.kind);
}

void SideKnowledge::update(std::span<const Unit> units, Side side, Tick now,
                           std::span<const UnitId> revealed) {
    std::vector<Memory> next;
    next.reserve(known_.size());
    for (const Unit& enemy : units) {
        // A lung is a component of a structure: no side's knowledge lists it (as `observe` does
        // not).
        if (!enemy.alive || enemy.side == side || enemy.kind == UnitKind::PowerLung) {
            continue;
        }
        const bool reached = std::find(revealed.begin(), revealed.end(), enemy.id) != revealed.end()
                             || std::any_of(units.begin(), units.end(), [&](const Unit& mine) {
                                    return mine.side == side && radar_reaches(mine, enemy);
                                });
        if (reached) {
            next.push_back(Memory{enemy.id, now, enemy});
        } else if (const Memory* old = find(enemy.id);
                   old != nullptr && now - old->seen <= kSightMemoryTicks) {
            next.push_back(*old);
        }
    }
    known_ = std::move(next);
}

const Memory* SideKnowledge::find(UnitId id) const noexcept {
    const auto at
        = std::find_if(known_.begin(), known_.end(), [id](const Memory& m) { return m.id == id; });
    return at == known_.end() ? nullptr : &*at;
}

Sighting SideKnowledge::sighting(UnitId id, Tick now) const noexcept {
    const Memory* memory = find(id);
    if (memory == nullptr) {
        return Sighting{};
    }
    return Sighting{memory->seen == now ? Sight::Seen : Sight::Stale, memory->seen};
}

} // namespace protekt::sim
