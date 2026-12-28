#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/ai/situations.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/fly_camera.hpp"
#include "protekt/app/load.hpp"
#include "protekt/app/mission.hpp"
#include "protekt/app/order_gate.hpp"
#include "protekt/app/script_reload.hpp"
#include "protekt/app/side_manager.hpp"
#include "protekt/app/situation_report.hpp"
#include "protekt/game/building_cache.hpp"
#include "protekt/game/climate.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/terrain_bake.hpp"
#include "protekt/game/terrain_cache.hpp"
#include "protekt/game/time_of_day.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::app {

/// THE WATCH (G98). Harri, 2026-12-16: "Could there even be the ability to WATCH as both sides do
/// battle based on the script? I could be in a mode similar to the editing mode. I don't have any
/// interactivity. I should be able to move around very quickly." and "If you are watching the two
/// sides play against each other, you, the watcher, don't have fog of war."
///
/// BOTH SIDES ARE SCRIPTED COMMANDERS, and the hands reach nothing but the camera:
///   - the Enemy side runs one `ai::ScriptedCommander` and the Player side another, each on ITS OWN
///     `sim::observe(sim, side)` -- so with the knowledge model on (`--fog`) each keeps its own
///     fog, exactly as in a game. Neither is told what the other cannot see;
///   - THE WATCHER HAS NO FOG BECAUSE NO ONE FILTERS FOR IT: the picture is `game::build_scene` fed
///     the `sim::Sim` itself -- every living unit, every shot -- not an `Observation` (the only
///     things the model hides, a commander's `known_enemies` and the picker's fog rule, are not
///     asked here: nothing is picked, nobody commands). That is the whole of "a third point of
///     view": the third point is the sim.
///   - the camera is the edit mode's own `FlyCamera` (WASD, Q/E, Shift, the mouse), faster by
///     `kWatchFlyScale` because a battle is 100 tiles across and a tank outruns the editor's pace.
///
/// A TICK is: each commander thinks on its side's observation and its orders are enqueued, Player
/// first, then the sim steps. Per TICK, never per frame, so what is stepped does not depend on how
/// fast the window draws: a watch with the same seed reaches the same `state_hash` at the same tick
/// whether it is drawn at 5 frames a second or 500, and as the same two scripts run with no window
/// at all (`tests/test_watch.cpp`).
///
/// HOW IT ENDS: when the war has a verdict (`Sim::war_outcome`: a recycler is gone, or the
/// scenario's own conditions) or one side has no living unit at all. The sim is then FROZEN (it
/// steps no more), the verdict is said, and the camera stays free until he quits.
inline constexpr float kWatchFlyScale = 4.0F;

struct WatchSetup {
    std::uint64_t seed{};
    int width_tiles{sim::kMapTiles};
    int height_tiles{sim::kMapTiles};
    game::Climate climate{game::Climate::Temperate};
    game::TimeOfDay time_of_day{game::TimeOfDay::Noon};
    int day_length_minutes{0};
    bool alien{
        false}; ///< the Player side wears the alien kit (names and shapes only); a watch: never
    sim::Bases bases{};
    std::vector<game::SceneryPlant> scenery{};
    std::array<ai::Thresholds, 2> thresholds{}; ///< G172: humans first, as `bases`
};

/// Why a watch is over.
enum class WatchEnd : std::uint8_t { Running, PlayerSideWon, EnemySideWon, BothGone };

class Watcher {
public:
    /// `player_script` runs on the Player side, `enemy_script` on the Enemy side. The world's
    /// ground must be installed (as for `skirmish`).
    Watcher(sim::Sim sim, const sim::Script& player_script, const sim::Script& enemy_script,
            WatchSetup setup);

    /// One frame of hands: the keys fly the camera and NOTHING ELSE; clicks, the wheel and every
    /// other key are dropped. True to keep watching, false when Escape or Ctrl+Q asks to leave.
    [[nodiscard]] bool frame(const input::InputFrame& hands, game::Extent extent, float seconds);

    /// Runs up to `ticks` ticks (none once the watch has ended). Returns how many ran.
    std::uint32_t advance(std::uint32_t ticks);

    /// STOP AT `target`: a frame that would run past it runs only the ticks that remain, so a
    /// watch reaches its end exactly whatever the frame pace -- the pace must never change which
    /// battle was fought (G98). Zero means no target: run what `advance` was asked for.
    void run_to(sim::Tick target) noexcept { target_ = target; }

    /// G152: where a commander's order for the other side's unit is said to be refused.
    void say_refusals(std::ostream* to) noexcept;

    /// G158, EDIT THE PLAN WHILE WATCHING: from here on the scenario file at `path` is looked at
    /// once a second of game time and, when it changes, BOTH sides' scripts are re-applied between
    /// two ticks, each to its own commander -- or neither is (`apply_watched_scripts`). `live_text`
    /// is the file as the battle opened on it, `layout` the `--layout` it was opened with. Only the
    /// scripts are read again: the units, the fog, the ground and the light stay the battle's. The
    /// streams are told of each version and each refusal, and outlive the watcher.
    void watch_script(std::string path, std::string live_text, std::string layout,
                      std::ostream& out, std::ostream& err);
    /// G176: from here on a people that has a doctrine in `mission` has a manager, which gives its
    /// side's commander its plans; the plan the watch opened on goes at the first tick. `layout` is
    /// the `--layout` it was opened with. `out` is told of each change and `err` of each state that
    /// cannot be applied; they outlive the watcher.
    void manage(const ManagedMission& mission, std::string layout, std::ostream& out,
                std::ostream& err);
    /// G176: a watch loaded from a dump: its commanders and managers as the replay left them.
    /// `versions` are the dump's own, so a dump of this watch loads as that one did.
    void resume(LoadedBattle& loaded, std::vector<ScriptVersion> versions, std::ostream& out,
                std::ostream& err);
    /// G176: what a dump of this watch says besides its files. It points into the watcher.
    [[nodiscard]] DumpContext dump_context() const;
    /// G176: one line a managed side, "HUMAN 30_push (wave_sent)"; empty when nobody is managed.
    [[nodiscard]] std::vector<std::string> standing() const;
    /// G171: from here on each side's situation report is kept in a file of its own, `path` +
    /// `.human` (the Player side's) and `path` + `.alien`: what THAT side knows, never the
    /// watcher's own view. `err` is told of a file that cannot be written, and outlives the
    /// watcher.
    void report_to(const std::string& path, std::ostream& err);
    /// G158: the scripts that went live after the opening one (none without `watch_script`).
    [[nodiscard]] std::size_t reloads() const noexcept {
        return script_watch_.has_value() ? script_watch_->versions().size() : 0;
    }
    /// The notice line: the status line, a row for each managed side saying the state it is in and
    /// the rule that chose it (G176), and for a few seconds what came of the last reload. A refusal
    /// is the parser's own sentence, in the capitals the HUD font has, on as many rows as it needs.
    [[nodiscard]] std::string notice() const;

    /// The picture as it stands: the whole world, nothing hidden.
    [[nodiscard]] game::Scene scene();

    [[nodiscard]] WatchEnd end() const noexcept { return end_; }
    [[nodiscard]] bool over() const noexcept { return end_ != WatchEnd::Running; }
    [[nodiscard]] const sim::Sim& world() const noexcept { return sim_; }
    [[nodiscard]] const game::Camera& camera() const noexcept { return flyer_.camera; }
    [[nodiscard]] sim::Tick tick() const noexcept { return sim_.tick(); }
    [[nodiscard]] std::uint64_t state_hash() const { return sim_.state_hash(); }
    /// Living units of `side`.
    [[nodiscard]] std::size_t alive(sim::Side side) const noexcept;
    /// The plain line saying how the watch stands: each people's LIVING UNITS, its script's `from =
    /// "start"` wave units among them from tick 0 (the status line the window and the log share).
    [[nodiscard]] std::string status_line() const;
    /// The sentence a finished watch ends with, naming the factions; empty while it runs.
    [[nodiscard]] std::string conclusion() const;
    /// Where the camera starts, in words's worth of numbers: over the midpoint of the two bases.
    [[nodiscard]] static game::Camera start_eye(const WatchSetup& setup);

private:
    void judge();
    void poll_script(const sim::Observation& player_view, const sim::Observation& enemy_view);
    void ask_managers(const sim::Observation& player_view, const sim::Observation& enemy_view);
    /// Holds `text` under the status line.
    void hold(std::string text, sim::Tick ticks);
    [[nodiscard]] std::string faction_name(sim::Side side) const;
    [[nodiscard]] float day_time_now() const;

    sim::Tick target_{};
    sim::Sim sim_;
    WatchSetup setup_;
    ai::ScriptedCommander player_;
    ai::ScriptedCommander enemy_;
    OrderGate player_orders_{sim::Side::Player};
    OrderGate enemy_orders_{sim::Side::Enemy};
    std::optional<ScriptWatch> script_watch_{};            ///< G158
    std::array<std::optional<SideManager>, 2> managers_{}; ///< G176: humans first
    std::vector<ScriptVersion> versions_{};          ///< G176: a loaded dump's, and the managers'
    std::optional<SituationWriter> player_report_{}; ///< G171
    std::optional<SituationWriter> enemy_report_{};
    std::string layout_{};
    std::ostream* out_{nullptr};
    std::ostream* err_{nullptr};
    std::string reload_notice_{};
    sim::Tick reload_notice_until_{0};
    FlyCamera flyer_{};
    game::TerrainCache terrain_;
    game::TerrainBake bake_;
    game::BuildingMeshCache buildings_;
    game::WakeLog wakes_;
    game::Headings headings_;
    game::Strides strides_;
    WatchEnd end_{WatchEnd::Running};
    game::Extent extent_{1280, 720};
};

} // namespace protekt::app
