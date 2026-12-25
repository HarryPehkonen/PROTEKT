#include "protekt/app/watch.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "protekt/game/faction.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/observer.hpp"

namespace protekt::app {

namespace {
constexpr int kWatchViewRadiusTiles
    = 64; ///< the edit mode's: the whole of a small map from a corner
}

game::Camera Watcher::start_eye(const WatchSetup& setup) {
    // The editor starts at the south edge looking north and down (`kEditStartPitch`) from
    // `kEditStartAboveMetres` over the map's highest corner. This is the same height, pitch and
    // heading -- but over the middle of the line between the two bases, set back so that the point
    // under the crosshair is that middle: the editor's own start shows neither base of a 256 map.
    constexpr float kPitch = -0.75F;
    constexpr float kAbove = 30.0F;
    const float mid_x
        = (static_cast<float>(setup.bases.at(0).x + setup.bases.at(1).x) + 1.0F) * 0.5F;
    const float mid_y
        = (static_cast<float>(setup.bases.at(0).y + setup.bases.at(1).y) + 1.0F) * 0.5F;
    game::Camera eye{};
    eye.yaw = 3.14159265F; // north: toward row 0, as the editor's
    eye.pitch = kPitch;
    eye.up = math::Vec3{0.0F, 1.0F, 0.0F};
    eye.x = mid_x * game::kMetresPerTile;
    eye.z = (mid_y * game::kMetresPerTile) + (kAbove / std::tan(-kPitch));
    // Over the highest ground anywhere near, as the editor's is, so a hill never hides the view.
    float highest = 0.0F;
    for (int dy = -8; dy <= 8; ++dy) {
        for (int dx = -8; dx <= 8; ++dx) {
            highest
                = std::max(highest, game::ground_metres(setup.seed, mid_x + static_cast<float>(dx),
                                                        mid_y + static_cast<float>(dy)));
        }
    }
    eye.y = highest + kAbove;
    return eye;
}

Watcher::Watcher(sim::Sim sim, const sim::Script& player_script, const sim::Script& enemy_script,
                 WatchSetup setup)
    : sim_(std::move(sim)), setup_(std::move(setup)), terrain_(setup_.seed) {
    player_.set_script(player_script, sim::observe(sim_, sim::Side::Player));
    enemy_.set_script(enemy_script, sim::observe(sim_, sim::Side::Enemy));
    flyer_.camera = start_eye(setup_);
    flyer_.eye_clearance = kEditEyeClearanceMetres;
    judge();
}

bool Watcher::frame(const input::InputFrame& hands, game::Extent extent, float seconds) {
    extent_ = extent;
    for (const input::KeyEvent& key : hands.keys) {
        if (flyer_.key(key)) {
            continue;
        }
        if (key.pressed
            && (key.scancode == input::kKeyEscape || (key.ctrl && key.scancode == input::kKeyQ))) {
            return false;
        }
        // Any other key is nobody's: this mode takes no orders.
    }
    flyer_.fly(hands, seconds * kWatchFlyScale, setup_.seed, setup_.width_tiles,
               setup_.height_tiles, kWatchViewRadiusTiles);
    return true;
}

std::uint32_t Watcher::advance(std::uint32_t ticks) {
    const sim::UnitSnapshot before = sim_.units();
    const sim::Tick stamp = sim_.tick();
    // The end is a fact about the BATTLE, the pace a request about a FRAME: when only part of the
    // requested steps remain before `target_`, run that part, so 450 is reached at a pace of 8.
    std::uint32_t want = ticks;
    if (target_ != 0 && sim_.tick() + ticks > target_) {
        const sim::Tick left = target_ > sim_.tick() ? target_ - sim_.tick() : 0;
        want = static_cast<std::uint32_t>(left);
    }
    std::uint32_t ran = 0;
    std::vector<sim::Order> orders;
    for (; ran < want && !over(); ++ran) {
        orders.clear();
        player_.think(sim::observe(sim_, sim::Side::Player), orders);
        player_orders_.check(sim_, orders, 0);
        const std::size_t before_enemy = orders.size();
        enemy_.think(sim::observe(sim_, sim::Side::Enemy), orders);
        enemy_orders_.check(sim_, orders, before_enemy);
        for (const sim::Order& order : orders) {
            sim_.enqueue(order);
        }
        sim_.step();
        judge();
    }
    if (ran > 0) {
        wakes_.after_frame(before, sim_, stamp);
        strides_.after_frame(before, sim_);
    }
    return ran;
}

void Watcher::say_refusals(std::ostream* to) noexcept {
    player_orders_.say(to, "human", "alien"); // a watch has no `--alien`
    enemy_orders_.say(to, "alien", "human");
}

void Watcher::judge() {
    if (over()) {
        return;
    }
    const bool player_gone = alive(sim::Side::Player) == 0;
    const bool enemy_gone = alive(sim::Side::Enemy) == 0;
    switch (sim_.war_outcome()) {
    case sim::WarOutcome::PlayerWon:
        end_ = WatchEnd::PlayerSideWon;
        break;
    case sim::WarOutcome::PlayerLost:
        // The sim's rule: both recyclers dead reads as a loss for the player. Here nobody has a
        // chair, so it is said as what it is.
        end_ = sim_.kind_wiped_out(sim::Side::Enemy, sim::UnitKind::Recycler)
                   ? WatchEnd::BothGone
                   : WatchEnd::EnemySideWon;
        break;
    case sim::WarOutcome::Undecided:
        if (player_gone && enemy_gone) {
            end_ = WatchEnd::BothGone;
        } else if (enemy_gone) {
            end_ = WatchEnd::PlayerSideWon;
        } else if (player_gone) {
            end_ = WatchEnd::EnemySideWon;
        }
        break;
    }
}

std::size_t Watcher::alive(sim::Side side) const noexcept {
    return static_cast<std::size_t>(
        std::count_if(sim_.units().begin(), sim_.units().end(),
                      [side](const sim::Unit& unit) { return unit.alive && unit.side == side; }));
}

std::string Watcher::faction_name(sim::Side side) const {
    const game::Factions factions = game::factions_for(setup_.alien);
    return game::faction_of(factions, side) == game::Faction::Alien ? "ALIEN" : "HUMAN";
}

std::string Watcher::status_line() const {
    // Words and digits the HUD font has (no colon, no comma).
    return "WATCH  TICK " + std::to_string(sim_.tick()) + "  " + faction_name(sim::Side::Player)
           + " " + std::to_string(alive(sim::Side::Player)) + "  " + faction_name(sim::Side::Enemy)
           + " " + std::to_string(alive(sim::Side::Enemy)) + (over() ? "  OVER" : "");
}

std::string Watcher::conclusion() const {
    switch (end_) {
    case WatchEnd::Running:
        return {};
    case WatchEnd::PlayerSideWon:
        return "the " + faction_name(sim::Side::Player) + " side wins at tick "
               + std::to_string(sim_.tick());
    case WatchEnd::EnemySideWon:
        return "the " + faction_name(sim::Side::Enemy) + " side wins at tick "
               + std::to_string(sim_.tick());
    case WatchEnd::BothGone:
        return "both sides are gone at tick " + std::to_string(sim_.tick());
    }
    return {};
}

game::Scene Watcher::scene() {
    game::SceneOptions options;
    options.seed = setup_.seed;
    options.climate = setup_.climate;
    options.day_time = game::clock_time(setup_.time_of_day, setup_.day_length_minutes,
                                        static_cast<double>(sim_.tick())
                                            / static_cast<double>(sim::kTicksPerSecond));
    options.camera = flyer_.camera;
    options.extent = extent_;
    options.radius_tiles = kWatchViewRadiusTiles;
    options.factions = game::factions_for(setup_.alien);
    // NO viewer_unit, NO driven_unit, NO aim: no radar, no reticle, no picking. And THE OBSERVER
    // (`see_all`): `hidden_by_reach` is where a scene drops what a side cannot see -- with the
    // knowledge model on it hides every unit of the other side the Player has not sighted -- so
    // the watcher is told not to ask it; and the map (G157) shows him both sides, by the same flag.
    // Each commander's own `sim::observe` is untouched.
    options.see_all = true;
    options.show_ship_gauge = false;
    options.show_ledger = false;
    options.show_outcome = false;
    options.show_radar_mesh = false;
    options.show_world_map = true;
    options.map_follows_camera = true;
    headings_.observe(sim_);
    options.headings = &headings_;
    options.strides = &strides_;
    options.terrain = &terrain_;
    options.terrain_bake = &bake_;
    options.buildings = &buildings_;
    options.scenery = setup_.scenery;
    options.events = wakes_.events();
    options.notice = status_line();
    return game::build_scene(sim_, options, {});
}

} // namespace protekt::app
