#include "protekt/app/watch.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

#include "protekt/app/objectives.hpp"
#include "protekt/game/faction.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/observer.hpp"

namespace protekt::app {

namespace {
constexpr int kWatchViewRadiusTiles
    = 64; ///< the edit mode's: the whole of a small map from a corner

/// G158: how long what came of a reload stays on the notice line. A refusal is a sentence he has to
/// read and act on in another window, so it stays longer than a word that all is well.
constexpr sim::Tick kReloadedTicks = 3 * sim::kTicksPerSecond;
constexpr sim::Tick kRefusedTicks = 15 * sim::kTicksPerSecond;

/// `text` in the HUD's capitals, broken at spaces into rows of at most `columns` letters.
std::string in_rows(std::string_view text, std::size_t columns) {
    std::string rows;
    std::size_t used = 0;
    while (!text.empty()) {
        const std::string_view word = text.substr(0, text.find(' '));
        text.remove_prefix(std::min(text.size(), word.size() + 1));
        if (!rows.empty()) {
            const bool fits = used + 1 + word.size() <= columns;
            rows += fits ? ' ' : '\n';
            used = fits ? used + 1 : 0;
        }
        for (const char letter : word) {
            rows += static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
        }
        used += word.size();
    }
    return rows;
}
} // namespace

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
        const sim::Observation player_view = sim::observe(sim_, sim::Side::Player);
        const sim::Observation enemy_view = sim::observe(sim_, sim::Side::Enemy);
        poll_script(player_view, enemy_view); // G158: between two ticks, before either thinks
        ask_managers(player_view, enemy_view);
        player_.think(player_view, orders);
        player_orders_.check(sim_, orders, 0);
        const std::size_t before_enemy = orders.size();
        enemy_.think(enemy_view, orders);
        enemy_orders_.check(sim_, orders, before_enemy);
        if (player_report_.has_value() && enemy_report_.has_value()) { // G171: it only reads
            player_report_->update(player_view, player_);
            enemy_report_->update(enemy_view, enemy_);
        }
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

void Watcher::report_to(const std::string& path, std::ostream& err) {
    // A watch has no `--alien`: the Player side is the humans.
    player_report_.emplace(path + ".human", sim::Side::Player, setup_.width_tiles,
                           setup_.height_tiles,
                           SituationRules{setup_.thresholds.at(0), setup_.bases.at(0)}, err);
    enemy_report_.emplace(path + ".alien", sim::Side::Enemy, setup_.width_tiles,
                          setup_.height_tiles,
                          SituationRules{setup_.thresholds.at(1), setup_.bases.at(1)}, err);
}

void Watcher::watch_script(std::string path, std::string live_text, std::string layout,
                           std::ostream& out, std::ostream& err) {
    script_watch_.emplace(std::move(path), std::move(live_text));
    script_watch_->set_bases(setup_.bases);
    layout_ = std::move(layout);
    out_ = &out;
    err_ = &err;
}

void Watcher::poll_script(const sim::Observation& player_view, const sim::Observation& enemy_view) {
    if (!script_watch_.has_value()) {
        return;
    }
    const std::optional<ScriptApply> applied = script_watch_->poll_watched(
        player_view, player_, enemy_view, enemy_, setup_.seed, setup_.width_tiles,
        setup_.height_tiles, *out_, *err_, layout_);
    if (applied.has_value()) {
        hold(applied->ok ? "script version " + std::to_string(reloads() + 1) + " - both sides"
                         : "script refused - both sides keep their plan - " + applied->error,
             applied->ok ? kReloadedTicks : kRefusedTicks);
    }
}

void Watcher::hold(std::string text, sim::Tick ticks) {
    reload_notice_ = std::move(text);
    reload_notice_until_ = sim_.tick() + ticks;
}

void Watcher::manage(const ManagedMission& mission, std::string layout, std::ostream& out,
                     std::ostream& err) {
    const BattleGround ground{.seed = setup_.seed,
                              .width = setup_.width_tiles,
                              .height = setup_.height_tiles,
                              .layout = std::move(layout),
                              .bases = setup_.bases};
    for (std::size_t people = 0; people < managers_.size(); ++people) {
        if (mission.doctrines.at(people).has_value()) {
            managers_.at(people).emplace(mission, people, ground);
        }
    }
    out_ = &out;
    err_ = &err;
}

void Watcher::resume(LoadedBattle& loaded, std::vector<ScriptVersion> versions, std::ostream& out,
                     std::ostream& err) {
    player_ = std::move(loaded.player);
    enemy_ = std::move(loaded.enemy);
    managers_ = std::move(loaded.managers);
    versions_ = std::move(versions);
    out_ = &out;
    err_ = &err;
    if (!loaded.notice.empty()) {
        hold(loaded.notice, kRefusedTicks);
    }
}

DumpContext Watcher::dump_context() const {
    DumpContext context;
    context.watch = true;
    context.script_versions = script_watch_.has_value() ? &script_watch_->versions() : &versions_;
    context.day_time = day_time_now();
    return context;
}

float Watcher::day_time_now() const {
    return game::clock_time(setup_.time_of_day, setup_.day_length_minutes,
                            static_cast<double>(sim_.tick())
                                / static_cast<double>(sim::kTicksPerSecond));
}

void Watcher::ask_managers(const sim::Observation& player_view,
                           const sim::Observation& enemy_view) {
    // A watch has no `--alien`: the Player side is the humans.
    const auto ask = [this](std::optional<SideManager>& manager, const sim::Observation& view,
                            ai::ScriptedCommander& commander, sim::Side side) {
        if (!manager.has_value()) {
            return;
        }
        SideManager::Turn turn = manager->turn(view, commander);
        if (turn.said.empty()) {
            return;
        }
        const std::string said = faction_name(side) + " " + turn.said;
        *(turn.version.has_value() ? out_ : err_)
            << "protekt-game: tick " << view.tick << ": " << said << '\n';
        if (turn.version.has_value()) {
            versions_.push_back(std::move(*turn.version));
        } else {
            hold(said, kRefusedTicks);
        }
    };
    ask(managers_.at(0), player_view, player_, sim::Side::Player);
    ask(managers_.at(1), enemy_view, enemy_, sim::Side::Enemy);
}

std::vector<std::string> Watcher::standing() const {
    std::vector<std::string> lines;
    for (const std::optional<SideManager>& manager : managers_) {
        if (manager.has_value()) {
            const sim::Side side = manager->people() == 0 ? sim::Side::Player : sim::Side::Enemy;
            lines.push_back(faction_name(side) + " " + manager->standing());
        }
    }
    return lines;
}

std::string Watcher::notice() const {
    std::string text = status_line();
    // What fits across the frame at the notice's letter: 6 cells a letter, 720 to the height.
    const int across = extent_.height > 0 ? static_cast<int>(extent_.width) * 720
                                                / static_cast<int>(extent_.height)
                                          : 0;
    const auto columns = static_cast<std::size_t>(
        std::max((across / static_cast<int>(6.0F * game::kStripNoticeCell)) - 3, 1));
    for (std::string line : standing()) {
        // The HUD font has no underscore and no brackets: "HUMAN 30 PUSH - WAVE SENT".
        line = line.substr(0, line.rfind(')'));
        if (const std::size_t why = line.rfind('('); why != std::string::npos) {
            line.replace(why, 1, "- ");
        }
        std::replace(line.begin(), line.end(), '_', ' ');
        text += '\n' + in_rows(line, columns);
    }
    // G189: both sides' objectives, each with its own numbers.
    for (const sim::Side side : {sim::Side::Player, sim::Side::Enemy}) {
        for (const std::string& line : objective_hud(sim_, side)) {
            text += '\n' + in_rows(faction_name(side) + ": " + line, columns);
        }
    }
    // A battle that is over ticks no more, so nothing would ever take the reload's word down.
    if (!over() && sim_.tick() < reload_notice_until_) {
        text += '\n' + in_rows(reload_notice_, columns);
    }
    return text;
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
    options.day_time = day_time_now();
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
    options.notice = notice();
    return game::build_scene(sim_, options, {});
}

} // namespace protekt::app
