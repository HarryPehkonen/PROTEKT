#include "protekt/game/site_sweep.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string_view>
#include <tuple>
#include <utility>

#include "protekt/game/cap_notice.hpp"
#include "protekt/game/deploy_aim.hpp"
#include "protekt/game/row.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/sight.hpp"

namespace protekt::game {
namespace {

using sim::Footprint;
using sim::Side;
using sim::Sim;
using sim::TileXY;
using sim::Unit;
using sim::UnitId;
using sim::UnitKind;

/// How far off the site a free tile is looked for, and of how many the way is asked: each is a plan
/// of the route, and the preview asks once a frame.
constexpr int kAsideReachTiles = 6;
constexpr int kAsideRoutes = 16;

[[nodiscard]] TileXY tile_at(const Unit& unit) noexcept {
    return TileXY{static_cast<std::uint8_t>(unit.x.floor_int()),
                  static_cast<std::uint8_t>(unit.y.floor_int())};
}

[[nodiscard]] int square_gap(TileXY a, TileXY b) noexcept {
    const int dx = int{a.x} - int{b.x};
    const int dy = int{a.y} - int{b.y};
    return (dx * dx) + (dy * dy);
}

/// Whether anybody of `sim` is, or is about to be, on the ground `mover` would stand on in the
/// middle of `tile`. Another turret needs room for its mount, not only its tile.
[[nodiscard]] bool taken(const Sim& sim, const Unit& mover, TileXY tile) noexcept {
    const std::vector<Unit>& units = sim.units();
    return std::any_of(units.begin(), units.end(), [&](const Unit& other) {
        if (!other.alive || other.id == mover.id) {
            return false;
        }
        if (tile_at(other) == tile || (other.aside.walking && other.aside.tile == tile)) {
            return true;
        }
        if (!sim::is_turret(mover.kind) || !sim::is_turret(other.kind)) {
            return false;
        }
        const std::int64_t half = sim::Fixed::kOne / 2;
        const std::int64_t dx = (std::int64_t{tile.x} * sim::Fixed::kOne) + half - other.x.raw;
        const std::int64_t dy = (std::int64_t{tile.y} * sim::Fixed::kOne) + half - other.y.raw;
        const std::int64_t keep = sim::clearance(mover.kind, other.kind);
        return (dx * dx) + (dy * dy) < keep * keep;
    });
}

/// The tile `unit` steps aside to (the rule is at `read_site`), or none.
[[nodiscard]] std::optional<TileXY> tile_beside(const Sim& sim, const Unit& unit,
                                                const Footprint& site, const Unit* builder,
                                                const std::vector<Swept>& given) {
    const TileXY from = tile_at(unit);
    std::vector<std::tuple<int, int, int, int>> near; // the order they are asked in
    for (int y = site.y - kAsideReachTiles; y < site.y + site.height + kAsideReachTiles; ++y) {
        for (int x = site.x - kAsideReachTiles; x < site.x + site.width + kAsideReachTiles; ++x) {
            if (site.covers(x, y) || !sim::tile_passable(sim.seed(), x, y)) {
                continue;
            }
            const TileXY tile{static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y)};
            const int away = builder != nullptr ? square_gap(tile, tile_at(*builder)) : 0;
            near.emplace_back(square_gap(tile, from), -away, y, x);
        }
    }
    std::sort(near.begin(), near.end());
    int asked = 0;
    for (const auto& [gap, away, y, x] : near) {
        const TileXY tile{static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y)};
        if (sim::building_blocks(sim.units(), x, y) || taken(sim, unit, tile)
            || std::any_of(given.begin(), given.end(),
                           [&tile](const Swept& other) { return other.to == tile; })) {
            continue;
        }
        if (sim::seat_reached(sim.seed(), sim.units(), sim.volumes(), unit.kind, from.x, from.y, x,
                              y)) {
            return tile;
        }
        if (++asked == kAsideRoutes) {
            break;
        }
    }
    return std::nullopt;
}

/// Where `unit` keeps a building off `site`: its own tile, or a building's first tile on it.
[[nodiscard]] std::optional<TileXY> stands_on(const Unit& unit, const Footprint& site) noexcept {
    if (!sim::has_footprint(unit.kind)) {
        const TileXY at = tile_at(unit);
        return site.covers(at.x, at.y) ? std::optional<TileXY>{at} : std::nullopt;
    }
    const Footprint own = sim::footprint_around(unit);
    const int x = std::max(own.x, site.x);
    const int y = std::max(own.y, site.y);
    if (!own.covers(x, y) || !site.covers(x, y)) {
        return std::nullopt;
    }
    return TileXY{static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y)};
}

/// What one unit that stands on the site is to the building: `None` is a vehicle to be swept.
[[nodiscard]] SiteBlock block_of(const Unit& unit, UnitId driven) noexcept {
    if (sim::has_footprint(unit.kind)) {
        return SiteBlock::Building;
    }
    if (unit.side != Side::Player) {
        return SiteBlock::Enemy;
    }
    if (unit.id == driven) {
        return SiteBlock::Driven;
    }
    if (sim::profile(unit.kind).mobile || unit.kind == UnitKind::DeployedTurret) {
        return SiteBlock::None;
    }
    return unit.kind == UnitKind::DeployedScavenger ? SiteBlock::Extractor : SiteBlock::Building;
}

[[nodiscard]] std::string lowered(std::string_view text) {
    std::string out{text};
    std::transform(out.begin(), out.end(), out.begin(), [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return out;
}

/// "tank 12", "enemy scout 5", "deployed scavenger 9" (his name for it, not the EXTRACTOR of the
/// HUD's plate).
[[nodiscard]] std::string name_of(const Unit& unit, Faction faction) {
    const std::string kind = unit.kind == UnitKind::DeployedScavenger
                                 ? "deployed " + lowered(kind_label(UnitKind::Scavenger, faction))
                                 : lowered(kind_label(unit.kind, faction));
    return (unit.side != Side::Player ? "enemy " : "") + kind + ' ' + std::to_string(unit.id.value);
}

/// The trace names every machine by its human name, whoever plays it.
[[nodiscard]] std::string traced(const Sim& sim, UnitId id) {
    const Unit* unit = sim.find(id);
    return unit != nullptr ? name_of(*unit, Faction::Human) : "unit " + std::to_string(id.value);
}

[[nodiscard]] std::string pair(int x, int y) {
    return '(' + std::to_string(x) + ',' + std::to_string(y) + ')';
}
[[nodiscard]] std::string pair(TileXY tile) { return pair(tile.x, tile.y); }

[[nodiscard]] std::string site_name(const Placing& placing, const Footprint& site) {
    return lowered(kind_label(placing.kind, Faction::Human)) + " at " + pair(site.x, site.y);
}

/// Whether an order tells the Constructor that holds a site to do something else.
[[nodiscard]] bool takes_away(const sim::Order& order) noexcept {
    switch (order.kind()) {
    case sim::OrderKind::StepAside:
    case sim::OrderKind::SetPosture:
    case sim::OrderKind::SetFleeOn:
        return false;
    default:
        return true;
    }
}

} // namespace

SiteReading read_site(const Sim& sim, const Placing& placing, const Footprint& site, UnitId driven,
                      UnitId builder) {
    SiteReading out;
    // The edges first: the sim's `footprint_at` slides a corner near the east or south edge back
    // onto the map, which would stand the building somewhere the outline is not.
    if (site.x < 0 || site.y < 0 || site.x + site.width > sim::kMapTiles
        || site.y + site.height > sim::kMapTiles
        || !site.all_tiles([&sim](int x, int y) { return sim::tile_passable(sim.seed(), x, y); })) {
        out.block = SiteBlock::Ground;
        return out;
    }
    std::vector<const Unit*> friends;
    for (const Unit& unit : sim.units()) { // ascending id: the first of a kind is the one named
        if (!unit.alive || unit.kind == UnitKind::PowerLung) {
            continue; // (a Lung is inside its building, which is named)
        }
        const std::optional<TileXY> at = stands_on(unit, site);
        if (!at.has_value()) {
            continue;
        }
        const SiteBlock block = block_of(unit, driven);
        if (block == SiteBlock::None) {
            friends.push_back(&unit);
        } else if (out.block == SiteBlock::None || block < out.block) {
            out.block = block;
            out.blocker = unit.id;
            out.at = *at;
            out.unseen = unit.side != Side::Player && sim.sight_enabled()
                         && sim.sighting(Side::Player, unit.id).sight != sim::Sight::Seen;
        }
    }
    if (!out.fits()) {
        return out;
    }
    const std::vector<sim::Pool>& pools = sim.pools();
    const auto pool = std::find_if(pools.begin(), pools.end(), [&site](const sim::Pool& candidate) {
        return site.covers(candidate.tile_x, candidate.tile_y);
    });
    if (pool != pools.end()) {
        out.block = SiteBlock::Pool;
        out.at = TileXY{static_cast<std::uint8_t>(pool->tile_x),
                        static_cast<std::uint8_t>(pool->tile_y)};
        return out;
    }
    for (const Unit* unit : friends) {
        const std::optional<TileXY> to
            = unit->aside.walking ? std::optional<TileXY>{unit->aside.tile}
                                  : tile_beside(sim, *unit, site, sim.find(builder), out.sweep);
        if (!to.has_value()) {
            out.block = SiteBlock::NoRoom;
            out.blocker = unit->id;
            out.at = tile_at(*unit);
            out.sweep.clear();
            return out;
        }
        out.sweep.push_back(Swept{unit->id, tile_at(*unit), *to});
    }
    // Nobody to sweep: the sim has the last word, as it will when the order reaches it.
    if (out.sweep.empty()
        && !sim::place_ok(sim.seed(), sim.units(), placing.kind, placing.turned, site.x, site.y)) {
        out.block = SiteBlock::Ground;
    }
    return out;
}

std::string site_refusal(const Sim& sim, const SiteReading& reading, const Factions& factions) {
    const Unit* unit = sim.find(reading.blocker);
    if (reading.unseen || (unit == nullptr && reading.block != SiteBlock::Pool)) {
        return "There is no room to build there."; // ground, or somebody he must not be told of
    }
    const std::string where
        = " at " + std::to_string(int{reading.at.x}) + " " + std::to_string(int{reading.at.y});
    if (reading.block == SiteBlock::Pool || unit == nullptr) {
        return "No room to build there. A biometal pool is in the way" + where + ".";
    }
    const std::string who = name_of(*unit, faction_of(factions, unit->side));
    const std::string in_the_way = "No room to build there. The " + who + " is in the way" + where;
    switch (reading.block) {
    case SiteBlock::Driven:
        return "You are in the way. Drive the " + who + " off" + where.substr(3) + " first.";
    case SiteBlock::Extractor:
        return in_the_way + " and it can never move.";
    case SiteBlock::NoRoom:
        return in_the_way + " and has nowhere to go.";
    default:
        return in_the_way + ".";
    }
}

std::string site_waits(std::size_t vehicles) {
    return vehicles == 1 ? std::string{"Building once the vehicle there has moved aside."}
                         : "Building once the " + std::to_string(vehicles)
                               + " vehicles there have moved aside.";
}

void SiteSweeps::refused(const Sim& sim, const SiteReading& reading) {
    if (reading.block == SiteBlock::Pool) {
        lines_.push_back("sweep: refused, a biometal pool holds " + pair(reading.at));
    } else if (reading.block == SiteBlock::NoRoom) {
        lines_.push_back("sweep: refused, " + traced(sim, reading.blocker)
                         + " has no free tile to leave " + pair(reading.at) + " for");
    } else if (reading.blocker.valid()) {
        const Unit* unit = sim.find(reading.blocker);
        const bool rising = unit != nullptr && sim::under_construction(*unit);
        lines_.push_back("sweep: refused, " + std::string(rising ? "the site of " : "")
                         + (reading.block == SiteBlock::Driven ? "the driven " : "")
                         + traced(sim, reading.blocker) + " holds " + pair(reading.at));
    }
}

bool SiteSweeps::tell(const Sim& sim, Held& held, const std::vector<Swept>& sweep,
                      std::vector<sim::Order>& orders) {
    for (const Swept& swept : sweep) {
        const Unit* unit = sim.find(swept.unit);
        if (unit == nullptr || unit->aside.walking) {
            continue; // on its way
        }
        auto told = std::find_if(held.told.begin(), held.told.end(),
                                 [&swept](const Told& one) { return one.unit == swept.unit; });
        const bool opening = held.since == sim.tick();
        if (!opening) {
            // One that drives is left to it: it may be off by itself, and an order it was given
            // since (a tank going to be mended, a truck to its patient) is not fought every tick.
            const bool driving = unit->vx.raw != 0 || unit->vy.raw != 0;
            if (driving || (told != held.told.end() && sim.tick() < told->at + kSweepAgainTicks)) {
                continue;
            }
        }
        if (told == held.told.end()) {
            held.told.push_back(Told{swept.unit, {}, 0, 0, false});
            told = held.told.end() - 1;
        }
        if (++told->tries > kSweepTries) {
            return false;
        }
        told->from = swept.from;
        told->at = sim.tick();
        told->was_deployed = unit->kind == UnitKind::DeployedTurret;
        orders.push_back(sim::Order{
            swept.unit, sim::orders::StepAside{swept.to.x, swept.to.y, held.site.x, held.site.y,
                                               held.site.width, held.site.height}});
        if (!told->was_deployed) { // a turret is told of when it is down (`tend`)
            lines_.push_back("sweep: " + traced(sim, swept.unit) + ' ' + pair(swept.from) + " -> "
                             + pair(swept.to) + " for " + site_name(held.placing, held.site));
        }
    }
    return true;
}

void SiteSweeps::begin(const Sim& sim, const Placing& placing, const Footprint& site,
                       UnitId builder, const SiteReading& reading,
                       std::vector<sim::Order>& orders) {
    held_.push_back(Held{placing, site, builder, sim.tick(), sim.tick(), {}});
    (void)tell(sim, held_.back(), reading.sweep, orders); // nobody is told too often the first time
}

SiteSweeps::Outcome SiteSweeps::tend(const Sim& sim, Held& held, UnitId driven,
                                     const Factions& factions, std::vector<sim::Order>& orders) {
    const auto called_off = [&](std::string said, const std::string& why) {
        lines_.push_back("sweep: called off, " + site_name(held.placing, held.site) + ": " + why);
        return Outcome{std::move(said), true};
    };
    const Unit* builder = sim.find(held.builder);
    if (builder == nullptr || !builder->alive) {
        return called_off("The building is off. Its Constructor is lost.", "the builder is dead");
    }
    if (held.builder == driven
        || std::any_of(orders.begin(), orders.end(), [&held](const sim::Order& order) {
               return order.unit == held.builder && takes_away(order);
           })) {
        return called_off("The building is off. Its Constructor has other orders.",
                          "the builder was given something else to do");
    }
    if (held.acted == sim.tick()) {
        return Outcome{}; // a second frame of one tick: what was said is not heard yet
    }
    held.acted = sim.tick();
    for (Told& told : held.told) {
        const Unit* unit = sim.find(told.unit);
        if (told.was_deployed && unit != nullptr && unit->alive && unit->kind == UnitKind::Turret) {
            told.was_deployed = false;
            lines_.push_back("sweep: " + traced(sim, told.unit) + " stood down, " + pair(told.from)
                             + ", to deploy again");
        }
    }
    SiteReading reading = read_site(sim, held.placing, held.site, driven, held.builder);
    if (!reading.fits()) {
        refused(sim, reading);
        return Outcome{site_refusal(sim, reading, factions), true};
    }
    if (!reading.sweep.empty()) {
        if (!tell(sim, held, reading.sweep, orders)) {
            reading.block = SiteBlock::NoRoom;
            reading.blocker = reading.sweep.front().unit;
            reading.at = reading.sweep.front().from;
            refused(sim, reading);
            return Outcome{site_refusal(sim, reading, factions), true};
        }
        // Once a beat, as a deploy that waits for its ground says it (`DeployNote::Waits`).
        const sim::Tick waited = sim.tick() - held.since;
        if (waited % static_cast<sim::Tick>(sim::kScavengeIntervalTicks) == 0) {
            for (const Swept& swept : reading.sweep) {
                lines_.push_back("sweep: " + site_name(held.placing, held.site) + " waits for "
                                 + traced(sim, swept.unit) + " on " + pair(swept.from));
            }
        }
        return Outcome{};
    }
    // CLEAR. What SPACE asked before it said yes is asked again: time has passed.
    if (side_full(sim, Side::Player)) {
        return called_off(unit_cap_message(), "the side is at its unit cap");
    }
    if (!placement_connected(sim, held.placing, held.site.x, held.site.y)) {
        return called_off(std::string{kRefusalNotConnected}, "nothing powered touches it now");
    }
    const int bank = static_cast<int>(sim.ore(Side::Player));
    if (bank < held.placing.cost) {
        return called_off("The building is off. Add " + std::to_string(held.placing.cost - bank)
                              + " scrap.",
                          "the scrap was spent meanwhile");
    }
    if (sim::builder_busy(sim.units(), *builder)) {
        return called_off(std::string{kRefusalStillBuilding}, "the builder has another site");
    }
    orders.push_back(
        sim::Order{held.builder, sim::orders::Place{held.placing.kind, held.site.x, held.site.y,
                                                    held.placing.turned}});
    return Outcome{"The site is clear. Building.", true};
}

std::optional<std::string> SiteSweeps::update(const Sim& sim, UnitId driven,
                                              const Factions& factions,
                                              std::vector<sim::Order>& orders) {
    std::optional<std::string> said;
    for (auto held = held_.begin(); held != held_.end();) {
        Outcome outcome = tend(sim, *held, driven, factions, orders);
        if (outcome.said.has_value()) {
            said = std::move(outcome.said);
        }
        held = outcome.over ? held_.erase(held) : held + 1;
    }
    return said;
}

bool SiteSweeps::holds(UnitId builder) const noexcept {
    return std::any_of(held_.begin(), held_.end(),
                       [builder](const Held& held) { return held.builder == builder; });
}

std::vector<std::string> SiteSweeps::take_lines() noexcept {
    return std::exchange(lines_, std::vector<std::string>{});
}

} // namespace protekt::game
