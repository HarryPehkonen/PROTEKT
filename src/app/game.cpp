#include "protekt/app/game.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/app/afterlife.hpp"
#include "protekt/app/args.hpp"
#include "protekt/app/audio.hpp"
#include "protekt/app/audio_pipeline.hpp"
#include "protekt/app/dump.hpp"
#include "protekt/app/game_presenter.hpp"
#include "protekt/app/help.hpp"
#include "protekt/app/inspect.hpp"
#include "protekt/app/load.hpp"
#include "protekt/app/map_editor.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/app/mission.hpp"
#include "protekt/app/objectives.hpp"
#include "protekt/app/order_gate.hpp"
#include "protekt/app/player_view.hpp"
#include "protekt/app/scenario_toml.hpp"
#include "protekt/app/situation_report.hpp"
#include "protekt/app/slow_frame.hpp"
#include "protekt/app/time_accumulator.hpp"
#include "protekt/app/watch.hpp"
#include "protekt/audio/mixer.hpp"
#include "protekt/game/aim.hpp"
#include "protekt/game/cap_notice.hpp"
#include "protekt/game/deploy_aim.hpp"
#include "protekt/game/flashes.hpp"
#include "protekt/game/info_panel.hpp"
#include "protekt/game/kick.hpp"
#include "protekt/game/menu.hpp"
#include "protekt/game/nav_marks.hpp"
#include "protekt/game/player.hpp"
#include "protekt/game/row.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/session.hpp"
#include "protekt/game/site_sweep.hpp"
#include "protekt/game/sounds.hpp"
#include "protekt/game/stats.hpp"
#include "protekt/game/terrain_bake.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/render/icd.hpp"
#include "protekt/render/renderer.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/observer.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"
#include "protekt/sim/trace.hpp"
#include "protekt/world/ground.hpp"
#include "protekt/world/world.hpp"

namespace protekt::app {

namespace {

struct Options {
    /// `--help` / `-h`: print the options and exit 0, before anything is built.
    bool help{false};
    /// `--alien`: play on the ALIEN side, with the humans as the enemy -- the story-mission swap
    /// `faction.hpp` anticipates.  Presentation and data only; the sim is untouched. G152: on data
    /// that names the sides he drives the alien's own units at its own base (`alien_chair`).
    bool alien{false};
    std::uint64_t seed{42};
    /// 0 means `until the window is closed`, which is what playing is. A positive count is a
    /// SCRIPTED run: exactly that many frames, no pacing, so a capture is reproducible.
    std::uint32_t frames{0};
    std::uint32_t width{1280};
    std::uint32_t height{720};
    std::uint32_t ticks_per_frame{1};
    std::string capture{};
    std::string gpu{};
    bool gpu_check{false};  ///< G192 `--gpu check [NAME]`: `gpu` is the device to try
    bool list_times{false}; ///< G192 `--list-times`
    bool headless{false};
    /// Holds W for the whole run. For verifying that the world moves under the hull on a machine
    /// with no keyboard -- the window itself needs a pair of hands.
    bool autodrive{false};
    /// A pointer placed on the command line, for a frame that has no mouse: a run that wants to
    /// show (or capture) a reticle without a pair of hands. Absent is the default, and it is what
    /// keeps a verification frame identical to what it drew before there was a reticle.
    int cursor_x{};
    int cursor_y{};
    bool cursor_placed{false};
    /// The reticle's pulse held at a percentage, for a frame that has no firefight to time: the
    /// same family as `--cursor`. Absent (-1) is the default, and the pulse is the real one.
    int pulse_percent{-1};
    /// Start in full screen. The window is the authority on its size either way; this only says
    /// which size to start at.
    bool fullscreen{false};
    /// `--no-fxaa`: the renderer's edge smoothing off, to A/B a frame with and without it.
    bool fxaa{true};
    /// One key pressed on the first frame, for a run nobody is sitting at: `--press f11` exercises
    /// the full-screen toggle, `--press ctrl+q` the quit, and a bug report can name the key that
    /// did it. The same family as `--cursor`: a scripted frame of input, so what happened is
    /// repeatable.
    std::int32_t press_scancode{-1};
    /// `--switch N`: the weapon switched once on each of the first N frames -- a right CLICK, which
    /// is the only thing that changes weapons since 2026-10-23 -- so a capture can show the gun
    /// (0), the rocket (1) or the mortar (2) with nobody at the mouse.
    std::uint32_t switches{0};
    /// `--look-up N`: the view tilted up N hundredths of a radian on the first frame, and
    /// `--fire N`: the trigger pulled on frame N (1-based; 0 is never), so a capture can show a
    /// shell in the air with nobody at the mouse. The same family as `--switch`.
    std::uint32_t look_up_centirad{0};
    /// `--look-yaw N`: the view turned N hundredths of a radian round from where the turret points,
    /// on every frame -- negative turns left, so any bearing is reachable. The sky's counterpart to
    /// `--look-up`, for a capture that must face a sky body. It turns the CAMERA only: the mouse
    /// path would turn the hull, which is the sim's.
    std::int32_t look_yaw_centirad{0};
    std::uint32_t fire_frame{0};
    /// `--look-level N`: on frame N (1-based; 0 is never) the view comes back down by exactly what
    /// `--look-up` raised it, so a capture can watch where a high lob landed.
    std::uint32_t level_frame{0};
    /// `--nav FRAME` (repeatable): N pressed on that frame (1-based), which arms nav placement; a
    /// `--key FRAME space` on a later frame places the mark, so a capture can show nav marks with
    /// nobody at the keyboard. The same family as `--fire`.
    std::vector<std::uint32_t> nav_frames{};
    /// `--digit FRAME N` (repeatable): the number key N (0-9) pressed on that frame (1-based), so
    /// a capture can show a roster selection, or a dead key, with nobody at the keyboard.
    /// `--go FRAME` (repeatable): G pressed on that frame (1-based); the number that answers it is
    /// a `--digit` on a later frame. Lets a capture show the go prompt with nobody at the keyboard.
    std::vector<std::uint32_t> go_frames{};
    /// `--map FRAME` (repeatable): R pressed on that frame (1-based), which opens the map view and
    /// on a second frame closes it, so a capture can show the map with nobody at the keyboard.
    std::vector<std::uint32_t> map_frames{};
    /// `--targets FRAME` (repeatable): `3` pressed on that frame (1-based), the menu's `3 ATTACK`,
    /// so a capture can show the attack list with nobody at the keyboard (something must be
    /// selected first: with nothing selected `3` is the top menu's, and it does nothing).
    std::vector<std::uint32_t> target_frames{};
    struct DigitPress {
        std::uint32_t frame{};
        int digit{};
    };
    std::vector<DigitPress> digit_presses{};
    /// `--key FRAME NAME` (repeatable): SPACE, TAB, `~`, V or F1-F10 pressed on that frame
    /// (1-based). The digits cannot make a selection -- they are mark and menu-row keys -- so this
    /// is the scripted selection (`--key 1 f3` picks the factory group), and a capture can show the
    /// command menu with nobody at the keyboard.
    struct KeyPress {
        std::uint32_t frame{};
        std::int32_t scancode{};
        bool ctrl{};
    };
    std::vector<KeyPress> key_presses{};
    bool press_ctrl{false};
    bool press_alt{false};
    /// Turn the radar off, for comparing two frames pixel by pixel. The game always has one.
    bool no_radar{false};
    /// Suppress the radar's terrain wireframe (RADAR3D-2) while everything else about the radar
    /// stays: the same family as `--no-radar`, and what the slice's pixel acceptance compares
    /// against -- two frames that must differ ONLY inside the oval.
    bool no_radar_mesh{false};
    /// Never open the sound device, for a run that must be silent whatever the machine has: the
    /// same family as `--no-radar`, a flag for verification. Sound never touches the simulation,
    /// so it changes nothing but what the speakers do.
    bool no_sound{false};
    /// `--scenario FILE`: the composition to play, in place of the built-in one. Empty means the
    /// built-in; there is no search path, so a named file is the only way another one is read.
    std::string scenario{};
    /// G161: the mission DIRECTORY `--scenario` named, or empty for a file. `open_mission` puts the
    /// directory's plan in `scenario` and its map in `mapfile`, so nothing after it plays a
    /// directory: only a refusal of the map says where the map came from.
    std::string mission{};
    std::array<ai::Thresholds, 2> thresholds{}; ///< G172: the mission's, humans first
    std::vector<MissionObjective>
        objectives{};         ///< G189: the mission's, unbound: the battle binds them
    ManagedMission managed{}; ///< G176: its doctrines and their states; or the loaded dump's
    std::string layout{}; ///< G85: `--layout NAME`: force the script's layout (empty: the seed's)
    /// G81 `--watch-script`: while the battle runs, look at the `--scenario` file once a second of
    /// game time, and when it changes apply its script between two ticks (`script_reload.hpp`).
    /// G158: beside `--watch` it applies both sides' scripts, or neither.
    /// Off, the battle is bit-identical to one with no such flag.
    bool watch_script{false};
    /// G86 `--fog`: the knowledge model on, whatever the scenario's `[fog]` says. Off, the
    /// scenario decides (and, G116, its default is on).
    bool fog{false};
    /// G116 `--no-fog`: the knowledge model off, whatever the scenario's `[fog]` says. Never
    /// together with `--fog`.
    bool no_fog{false};
    /// G83 `--situation-report PATH`: every `kSituationPeriodTicks` ticks (and on the first),
    /// write what the enemy commander knows and plans to PATH, replacing it (G171: in a watch, each
    /// side's to `PATH.human` and `PATH.alien`). Empty is off, and
    /// then nothing is written and nothing differs: a report only reads.
    std::string situation_report{};
    /// G90 `--script-trace FILE` (`-` is stderr): every think, one plain line per script thing
    /// saying what it is waiting for. Empty is off: no file, no lines, no difference.
    std::string script_trace{};
    /// `--mapfile FILE`: a MAP to play on (`protekt-map` makes and draws them): its heights and
    /// terrain are the ground, its solid mask stops units, its spawns are the two bases, its
    /// volumes stand. (`--map FRAME` is a scripted key press and has nothing to do with this.)
    std::string mapfile{};
    /// The map's climate (`game::Climate`), read from its header: a look, never a rule. Temperate
    /// when no map is named.
    game::Climate climate{game::Climate::Temperate};
    /// G50: when in its day the map is lit, and how long a full day takes (0: the clock never
    /// runs), read from the map's header. A look, never a rule. Noon and 0 when no map is named.
    game::TimeOfDay time_of_day{game::TimeOfDay::Noon};
    int day_length_minutes{0};
    /// `--load FILE` (G149): play on from a dump (`load.hpp`): its map, composition, seed, layout,
    /// side and fog, its command log replayed to its own tick. Never with a flag that says any of
    /// those (`load_conflict`).
    std::string load{};
    /// `--time-of-day NAME`: look at the map as this time of day instead. It changes the PICTURE
    /// and nothing else, and is NEVER written back: the map file's own value is what a save writes.
    std::optional<game::TimeOfDay> time_of_day_override{};
    /// `--day-length MINUTES` (G66): run the day at this length instead of the map's own
    /// `day_length_minutes` (which is 0, a clock that never runs, unless the map says otherwise).
    /// Look only, never written back; the starting point is the map's time of day or
    /// `--time-of-day`, this is only the rate.
    std::optional<int> day_length_override{};
    /// Whether `--seed` was given. A map records its own seed, and that is the one played unless
    /// the command line names another.
    bool seed_given{false};
    /// `--log-tile X Y` (repeatable): print what the running game reads at that tile, once, before
    /// the first frame -- a verification flag, like `--log-spawns`.
    std::vector<std::pair<int, int>> log_tiles{};
    /// `--edit` (G21): start in the EDIT MODE on the `--mapfile` map -- a still world with no
    /// battle in it, a free camera, and the mouse as a brush (`MapEditor`). F12 leaves it, saving,
    /// into a battle on the saved file, and Escape leaves it into one without saving; F12 in a
    /// battle on a map file goes back into it.
    bool edit{false};
    /// `--watch` (G98): BOTH sides run their script (`[script.alien]` and `[script.human]`), no
    /// orders are taken from anyone, and the hands only fly the camera (`Watcher`).
    bool watch{false};
    /// `--inspect` (G118): ARMS the inspect key (Ctrl+I): freeze the battle, fly the camera, see
    /// every unit, and come back to the same tick and hash. Without the flag the key is nobody's.
    bool inspect{false};
    /// `--afterlife` (G135): when the seat he drives dies the camera is a free flyer (WASD, Q/E,
    /// Shift, the mouse) and X still hops into another of his vehicles. Off by default: THE ONE
    /// LINE that makes it the default is this member's initialiser, and the parser's `--afterlife`
    /// would then want a `--no-afterlife` beside it.
    bool afterlife{false};
    /// `--click FRAME left|right` (repeatable): that mouse button clicked on that frame (1-based),
    /// so a capture can show the edit mode's brush with nobody at the mouse.
    struct ClickPress {
        std::uint32_t frame{};
        input::MouseButton button{input::MouseButton::Left};
    };
    std::vector<ClickPress> click_presses{};
    /// `--look FRAME DX DY` (repeatable): that much mouse motion, in pixels, on that frame
    /// (1-based), so a scripted edit can turn the free camera to another patch of ground.
    struct LookPress {
        std::uint32_t frame{};
        int dx{};
        int dy{};
    };
    std::vector<LookPress> look_presses{};
    /// `--wheel FRAME N` (repeatable, G78): N wheel notches (positive up) on that frame (1-based),
    /// so a capture can turn the edit mode's kind with nobody at the wheel.
    struct WheelTurn {
        std::uint32_t frame{};
        int notches{};
    };
    std::vector<WheelTurn> wheel_turns{};
    /// `--log-spawns`: print every unit the scenario spawned, once, after the world is built and
    /// before the first frame. A verification flag: it changes nothing in the simulation, only
    /// what the run prints.
    bool log_spawns{false};
    /// `--dump-dir DIR` (G23): where P writes its dump. The current directory by default.
    std::string dump_dir{"."};
    /// `--slow-frame-ms N` (G54): a frame this slow or slower is logged, one line. 0 is off. ABSENT
    /// is the default: 50 ms for a window that plays until it is closed, and off for a run with
    /// `--frames` (unpaced, scripted, captured by tests: no line is added to what they read).
    std::optional<std::uint32_t> slow_frame_ms{};
};

/// The key `--key` names: `space`, `tab`, `tilde`, `t`, `v`, `l`, `f1` to `f10`, `ctrl+i`..., in
/// lower case and nothing else.
bool parse_key_name(std::string_view name, std::int32_t& scancode, bool& ctrl) {
    if (name == "space") {
        scancode = input::kKeySpace;
        return true;
    }
    if (name == "escape") {
        scancode = input::kKeyEscape;
        return true;
    }
    if (name == "tab") {
        scancode = input::kKeyTab;
        return true;
    }
    if (name == "tilde") {
        scancode = input::kKeyGrave;
        return true;
    }
    if (name == "v") {
        scancode = input::kKeyV;
        return true;
    }
    if (name == "t") {
        scancode = input::kKeyT;
        return true;
    }
    if (name == "l") {
        scancode = input::kKeyL; // the headlights (G68)
        return true;
    }
    if (name == "p") {
        scancode = input::kKeyP; // the dump (G23)
        return true;
    }
    if (name == "i" || name == "ctrl+i") {
        scancode = input::kKeyI; // the info panel (G183); with Ctrl, the inspect key (G118)
        ctrl = name == "ctrl+i";
        return true;
    }
    if (name == "m") {
        scancode = input::kKeyM; // the edit mode's smoothing brush (G74)
        return true;
    }
    if (name == "f12") {
        scancode = input::kKeyF12; // the edit mode's door (G21)
        return true;
    }
    if (name == "minus" || name == "equals") {
        scancode = name == "minus" ? input::kKeyMinus : input::kKeyEquals; // the brush's radius
        return true;
    }
    int number = 0;
    if (name.size() < 2 || name.front() != 'f' || !parse_number(name.substr(1), number)
        || number < 1 || number > 10 || name.size() != (number == 10 ? 3U : 2U)) {
        return false;
    }
    scancode = input::kKeyF1 + number - 1;
    return true;
}

/// The vocabulary (G28): `--help` prints it and `parse_args` refuses any word not in it, so an
/// option the parser takes is an option the help names. FRAME is 1-based throughout.
constexpr std::array<OptionSpec, 52> kGameOptions{{
    {"--seed", "N", "the world's seed (default 42; a --mapfile's own seed unless this is given)"},
    {"--mapfile", "FILE", "play on this map document (make one with protekt-map)"},
    {"--time-of-day", "NAME",
     "look at the map at dawn|morning|noon|afternoon|dusk|night instead of its own (never saved)"},
    {"--day-length", "MINUTES",
     "let the day pass: MINUTES of play (1..1440) for midnight to midnight, starting from the "
     "map's time of day or --time-of-day (default: the map's day_length_minutes, 0 = fixed)"},
    {"--list-times", "",
     "G192: print every --time-of-day there is, in order, and the least and the greatest "
     "--day-length, a line each, and exit"},
    {"--scenario", "FILE",
     "play the composition in this TOML file instead of the built-in one (make a template with "
     "protekt-map scenario --out FILE). A [script] in it is the side you are NOT driving; a "
     "wave's to = \"enemy\" is the side its script is against. G161: a DIRECTORY is a mission: its "
     "map.map is the ground (so no --mapfile), its plan is active.toml, else the one .toml in "
     "scenarios/; a [doctrine.SIDE] in its mission.toml gives a scripted side a manager (G176)"},
    {"--load", "FILE",
     "G149: play on from a dump (the P key's file): its commands are replayed to its tick first, "
     "with a line of progress; one saved by another build warns and plays anyway. The file carries "
     "its own map, scenario, seed, side and fog; a watch's goes on as a watch (G176)"},
    {"--layout", "NAME",
     "G85: play this layout of the --scenario script's [script.layouts.NAME] (default: the "
     "seed's pick)"},
    {"--situation-report", "FILE",
     "G83: every 300 ticks write what the enemy commander knows and plans to FILE (replaced); "
     "G171: with --watch, one a side, FILE.human and FILE.alien"},
    {"--watch-script", "",
     "G81: while playing, apply the --scenario file's script when it changes (G158: with --watch, "
     "both sides' scripts, or neither if the file is refused)"},
    {"--script-trace", "FILE",
     "G90: one plain line per script wave/hold/economy thing per think, saying what it waits for "
     "(- is stderr; costs about one short line per thing per 30 ticks, nothing when off)"},
    {"--fog", "",
     "G86: fog of war ON (the default since G116): you see only what your units' radars reach; "
     "forces it on over a scenario's [fog] enabled = false"},
    {"--no-fog", "",
     "G116: fog of war OFF for this battle: every enemy is seen and known, as before G86 (the "
     "scenario's [fog] enabled = false, from the command line)"},
    // G196: one choice, so nothing goes between these two. Human is the default and has no flag.
    {"--alien", "",
     "(one of: human, alien, watch -- one only; the choice is the side you drive, or none) "
     "play the alien side: names, build lists and kit follow; its own units, base and "
     "script if the scenario names the sides (neither flag: human)"},
    {"--watch", "",
     "(one of: human, alien, watch -- one only; the choice is the side you drive, or none) "
     "G98: watch --scenario's [script.alien] and [script.human] fight each other: no orders, no "
     "fog for you, a free camera (WASD, Q/E, Shift, mouse; Esc leaves); G176: P writes a dump"},
    {"--edit", "",
     "start in the map editor on --mapfile (F12 saves and plays, Esc discards and plays)"},
    {"--inspect", "",
     "G118: arm Ctrl+I: it freezes the battle (no tick, no order) and flies a free camera that "
     "sees every unit, WASD Q/E Shift and the mouse; Ctrl+I again returns to the same tick and "
     "hash "
     "(a development switch: it changes no rule)"},
    {"--afterlife", "",
     "G135: when the unit you drive dies the camera is yours: WASD Q/E Shift and the mouse fly it "
     "over the map, the battle runs on, and X still hops into another of your vehicles (off: the "
     "view stays on the wreck)"},
    {"--headless", "", "render offscreen, no window"},
    {"--frames", "N", "run exactly N frames, unpaced (default 0: until the window closes)"},
    {"--width", "N", "window or frame width in pixels (default 1280)"},
    {"--height", "N", "window or frame height in pixels (default 720)"},
    {"--fullscreen", "", "start in full screen"},
    {"--ticks-per-frame", "N", "sim ticks per frame (default 1)"},
    {"--gpu", "NAME|list|check [NAME]",
     "the Vulkan device, by name: its driver is chosen first (list shows them; your "
     "VK_ICD_FILENAMES wins; no such device is an error). check says whether that device, or the "
     "one a run with no --gpu gets, can present here: it opens a hidden window, and no game"},
    {"--capture", "FILE", "write the last frame as a binary PPM"},
    {"--no-fxaa", "", "edge smoothing off"},
    {"--no-radar", "", "no radar"},
    {"--no-radar-mesh", "", "no terrain wireframe in the radar"},
    {"--no-sound", "", "never open the sound device"},
    {"--autodrive", "", "hold W for the whole run"},
    {"--cursor", "X Y",
     "accepted (pixels from the left and the top) but currently moves nothing; see docs/CLI.md"},
    {"--pulse", "PERCENT", "hold the reticle's pulse at 0-100"},
    {"--press", "f11|ctrl+q|alt+enter", "press this key (on every frame, not only the first)"},
    {"--key", "FRAME NAME",
     "press a key on that frame: space, tab, tilde, f1-f10, t, v, escape, f12, minus, equals, p, "
     "m, i, ctrl+i (repeatable)"},
    {"--digit", "FRAME N", "press number key 0-9 on that frame (repeatable)"},
    {"--nav", "FRAME", "press N on that frame, arming a nav mark (repeatable)"},
    {"--go", "FRAME", "press G on that frame (repeatable)"},
    {"--map", "FRAME", "press R on that frame: open or close the map view (repeatable)"},
    {"--targets", "FRAME", "press 3 on that frame, the menu's ATTACK (repeatable)"},
    {"--switch", "N", "right-click once on each of the first N frames: switch weapon"},
    {"--fire", "FRAME", "click the trigger on that frame (one shot, never held)"},
    {"--look-up", "N", "tilt the view up N hundredths of a radian"},
    {"--look-yaw", "N", "turn the view N hundredths of a radian from the turret (negative: left)"},
    {"--look-level", "FRAME", "on that frame bring the view back down by what --look-up raised"},
    {"--click", "FRAME left|right", "click that mouse button on that frame (repeatable)"},
    {"--look", "FRAME DX DY",
     "move the mouse DX right and DY down pixels on that frame (repeatable)"},
    {"--wheel", "FRAME N", "turn the wheel N notches (negative: down) on that frame (repeatable)"},
    {"--log-tile", "X Y",
     "print what the game reads at that tile before the first frame (repeatable)"},
    {"--log-spawns", "", "print every unit the scenario spawned, once, before the first frame"},
    {"--dump-dir", "DIR", "where P writes its dump (default .)"},
    {"--slow-frame-ms", "N",
     "log one line for each frame of N ms or more, and for the first 20 (default 50 playing or "
     "headless, "
     "off with --frames in a window; 0 is off)"},
}};

constexpr HelpPage kGameHelp{
    "protekt-game", "[OPTIONS]",
    "Plays the game: a window if there is a display, an offscreen buffer with --headless. Most of\n"
    "the options are for scripted runs (captures and verification) with nobody at the keys.\n"
    "Exit status: 0 success, 1 a frame could not be produced, 2 a bad command line, 4 no renderer\n"
    "or window.  Every flag is also described in docs/CLI.md.",
    kGameOptions};

/// The shortest day `--day-length` takes; the longest is `game::kMaxDayLengthMinutes`.
constexpr int kMinDayLengthMinutes = 1;

/// Every time of day there is, in order, `between` them.
std::string time_names(std::string_view before, std::string_view between) {
    std::string names;
    for (std::size_t i = 0; i < game::kTimeOfDayCount; ++i) {
        names += i == 0 ? "" : between;
        names += before;
        names += game::time_of_day_name(static_cast<game::TimeOfDay>(i));
    }
    return names;
}

/// Returns 0 on success (with `options.help` set when --help was asked for), or 2 after printing
/// why the command line was refused.
int parse_args(std::span<const std::string_view> args, Options& options, std::ostream& err) {
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        const auto next = [&](std::string_view& value) {
            if (i + 1 >= args.size()) {
                err << "protekt-game: " << arg << " needs a value\n";
                return false;
            }
            value = args[++i];
            return true;
        };
        std::string_view value;
        if (is_help(arg)) {
            options.help = true;
            return 0;
        }
        if (find_option(kGameOptions, arg) == nullptr) {
            err << "protekt-game: unknown option '" << arg << "'\n";
            return 2;
        }
        if (arg == "--headless") {
            options.headless = true;
        } else if (arg == "--no-radar") {
            options.no_radar = true;
        } else if (arg == "--no-radar-mesh") {
            options.no_radar_mesh = true;
        } else if (arg == "--no-sound") {
            options.no_sound = true;
        } else if (arg == "--press") {
            std::string_view name;
            if (!next(name) || (name != "f11" && name != "ctrl+q" && name != "alt+enter")) {
                err << "protekt-game: --press wants one of f11, ctrl+q, alt+enter\n";
                return 2;
            }
            options.press_scancode = name == "f11" ? input::kKeyF11 : input::kKeyQ;
            options.press_ctrl = name == "ctrl+q";
            options.press_alt = name == "alt+enter";
            if (options.press_alt) {
                options.press_scancode = input::kKeyEnter;
            }
        } else if (arg == "--switch") {
            if (!next(value) || !parse_number(value, options.switches)) {
                err << "protekt-game: --switch wants a number of weapon switches (right clicks)\n";
                return 2;
            }
        } else if (arg == "--look-up") {
            if (!next(value) || !parse_number(value, options.look_up_centirad)) {
                err << "protekt-game: --look-up wants hundredths of a radian\n";
                return 2;
            }
        } else if (arg == "--look-yaw") {
            if (!next(value) || !parse_number(value, options.look_yaw_centirad)) {
                err << "protekt-game: --look-yaw wants hundredths of a radian\n";
                return 2;
            }
        } else if (arg == "--look-level") {
            if (!next(value) || !parse_number(value, options.level_frame)) {
                err << "protekt-game: --look-level wants a frame number\n";
                return 2;
            }
        } else if (arg == "--fire") {
            if (!next(value) || !parse_number(value, options.fire_frame)) {
                err << "protekt-game: --fire wants a frame number\n";
                return 2;
            }
        } else if (arg == "--nav") {
            std::uint32_t frame = 0;
            if (!next(value) || !parse_number(value, frame) || frame == 0) {
                err << "protekt-game: --nav wants a frame number (1-based)\n";
                return 2;
            }
            options.nav_frames.push_back(frame);
        } else if (arg == "--go") {
            std::uint32_t frame = 0;
            if (!next(value) || !parse_number(value, frame) || frame == 0) {
                err << "protekt-game: --go wants a frame number (1-based)\n";
                return 2;
            }
            options.go_frames.push_back(frame);
        } else if (arg == "--map") {
            std::uint32_t frame = 0;
            if (!next(value) || !parse_number(value, frame) || frame == 0) {
                err << "protekt-game: --map wants a frame number (1-based)\n";
                return 2;
            }
            options.map_frames.push_back(frame);
        } else if (arg == "--targets") {
            std::uint32_t frame = 0;
            if (!next(value) || !parse_number(value, frame) || frame == 0) {
                err << "protekt-game: --targets wants a frame number (1-based)\n";
                return 2;
            }
            options.target_frames.push_back(frame);
        } else if (arg == "--digit") {
            std::string_view digit_text;
            Options::DigitPress press;
            if (!next(value) || !next(digit_text) || !parse_number(value, press.frame)
                || !parse_number(digit_text, press.digit) || press.frame == 0 || press.digit < 0
                || press.digit > 9) {
                err << "protekt-game: --digit wants a frame number (1-based) and a key 0-9\n";
                return 2;
            }
            options.digit_presses.push_back(press);
        } else if (arg == "--key") {
            std::string_view name;
            Options::KeyPress press;
            if (!next(value) || !next(name) || !parse_number(value, press.frame) || press.frame == 0
                || !parse_key_name(name, press.scancode, press.ctrl)) {
                err << "protekt-game: --key wants a frame number (1-based) and one of space, tab, "
                       "tilde, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, t, v, escape, f12, minus, "
                       "equals, p, m, i, ctrl+i\n";
                return 2;
            }
            options.key_presses.push_back(press);
        } else if (arg == "--fullscreen") {
            options.fullscreen = true;
        } else if (arg == "--no-fxaa") {
            options.fxaa = false;
        } else if (arg == "--autodrive") {
            options.autodrive = true;
        } else if (arg == "--alien") {
            // Which side the player plays: the flag swaps the pair, and everything that reads a
            // faction -- names, build lists, the alien kit's shapes -- follows from it.
            options.alien = true;
        } else if (arg == "--time-of-day") {
            if (!next(value)) {
                return 2;
            }
            options.time_of_day_override = game::time_of_day_from_name(value);
            if (!options.time_of_day_override.has_value()) {
                err << "protekt-game: --time-of-day wants one of " << time_names("", ", ")
                    << ", got '" << value << "'\n";
                return 2;
            }
        } else if (arg == "--list-times") {
            options.list_times = true;
        } else if (arg == "--day-length") {
            if (!next(value)) {
                return 2;
            }
            int minutes = 0;
            if (!parse_number(value, minutes) || minutes < kMinDayLengthMinutes
                || minutes > game::kMaxDayLengthMinutes) {
                err << "protekt-game: --day-length wants whole minutes from "
                    << kMinDayLengthMinutes << " to " << game::kMaxDayLengthMinutes
                    << " for one full day (midnight to midnight), got '" << value
                    << "'; leave the flag out for a day that stands still\n";
                return 2;
            }
            options.day_length_override = minutes;
        } else if (arg == "--seed") {
            if (!next(value)) {
                return 2;
            }
            if (!parse_number(value, options.seed)) {
                err << "protekt-game: --seed wants a number, got '" << value << "'\n";
                return 2;
            }
            options.seed_given = true;
        } else if (arg == "--frames") {
            if (!next(value) || !parse_number(value, options.frames)) {
                err << "protekt-game: --frames wants a number\n";
                return 2;
            }
        } else if (arg == "--width") {
            if (!next(value) || !parse_number(value, options.width) || options.width == 0) {
                err << "protekt-game: --width wants a positive number\n";
                return 2;
            }
        } else if (arg == "--height") {
            if (!next(value) || !parse_number(value, options.height) || options.height == 0) {
                err << "protekt-game: --height wants a positive number\n";
                return 2;
            }
        } else if (arg == "--ticks-per-frame") {
            if (!next(value) || !parse_number(value, options.ticks_per_frame)
                || options.ticks_per_frame == 0) {
                err << "protekt-game: --ticks-per-frame wants a positive number\n";
                return 2;
            }
        } else if (arg == "--cursor") {
            std::string_view x_text;
            std::string_view y_text;
            if (!next(x_text) || !next(y_text) || !parse_number(x_text, options.cursor_x)
                || !parse_number(y_text, options.cursor_y)) {
                err << "protekt-game: --cursor wants two numbers: pixels from the left and the "
                       "top\n";
                return 2;
            }
            options.cursor_placed = true;
        } else if (arg == "--pulse") {
            if (!next(value) || !parse_number(value, options.pulse_percent)
                || options.pulse_percent < 0 || options.pulse_percent > 100) {
                err << "protekt-game: --pulse wants a percentage from 0 to 100\n";
                return 2;
            }
        } else if (arg == "--scenario") {
            if (!next(value)) {
                return 2;
            }
            options.scenario = std::string(value);
        } else if (arg == "--load") {
            if (!next(value)) {
                return 2;
            }
            options.load = std::string(value);
        } else if (arg == "--layout") {
            if (!next(value)) {
                return 2;
            }
            options.layout = std::string(value);
        } else if (arg == "--situation-report") {
            if (!next(value)) {
                return 2;
            }
            options.situation_report = std::string(value);
        } else if (arg == "--script-trace") {
            if (!next(value)) {
                return 2;
            }
            options.script_trace = std::string(value);
        } else if (arg == "--fog" || arg == "--no-fog") {
            (arg == "--fog" ? options.fog : options.no_fog) = true;
            if (options.fog && options.no_fog) {
                err << "protekt-game: --fog and --no-fog contradict each other: give one\n";
                return 2;
            }
        } else if (arg == "--watch-script") {
            options.watch_script = true;
        } else if (arg == "--mapfile") {
            if (!next(value)) {
                return 2;
            }
            options.mapfile = std::string(value);
        } else if (arg == "--log-tile") {
            std::string_view y_text;
            int tile_x = 0;
            int tile_y = 0;
            if (!next(value) || !next(y_text) || !parse_number(value, tile_x)
                || !parse_number(y_text, tile_y)) {
                err << "protekt-game: --log-tile wants two numbers: a tile's x and y\n";
                return 2;
            }
            options.log_tiles.emplace_back(tile_x, tile_y);
        } else if (arg == "--dump-dir") {
            if (!next(value)) {
                return 2;
            }
            options.dump_dir = std::string(value);
        } else if (arg == "--slow-frame-ms") {
            std::uint32_t ms = 0;
            if (!next(value) || !parse_number(value, ms)) {
                err << "protekt-game: --slow-frame-ms wants a number of milliseconds (0 is off)\n";
                return 2;
            }
            options.slow_frame_ms = ms;
        } else if (arg == "--log-spawns") {
            options.log_spawns = true;
        } else if (arg == "--edit") {
            options.edit = true;
        } else if (arg == "--watch") {
            options.watch = true;
        } else if (arg == "--inspect") {
            options.inspect = true;
        } else if (arg == "--afterlife") {
            options.afterlife = true;
        } else if (arg == "--click") {
            std::string_view button;
            Options::ClickPress press;
            if (!next(value) || !next(button) || !parse_number(value, press.frame)
                || press.frame == 0 || (button != "left" && button != "right")) {
                err << "protekt-game: --click wants a frame number (1-based) and left or right\n";
                return 2;
            }
            press.button = button == "left" ? input::MouseButton::Left : input::MouseButton::Right;
            options.click_presses.push_back(press);
        } else if (arg == "--look") {
            std::string_view dx_text;
            std::string_view dy_text;
            Options::LookPress press;
            if (!next(value) || !next(dx_text) || !next(dy_text)
                || !parse_number(value, press.frame) || press.frame == 0
                || !parse_number(dx_text, press.dx) || !parse_number(dy_text, press.dy)) {
                err << "protekt-game: --look wants a frame number (1-based) and two numbers: the "
                       "mouse's motion right and down, in pixels\n";
                return 2;
            }
            options.look_presses.push_back(press);
        } else if (arg == "--wheel") {
            std::string_view notches_text;
            Options::WheelTurn turn;
            if (!next(value) || !next(notches_text) || !parse_number(value, turn.frame)
                || turn.frame == 0 || !parse_number(notches_text, turn.notches)) {
                err << "protekt-game: --wheel wants a frame number (1-based) and the notches "
                       "(negative: down)\n";
                return 2;
            }
            options.wheel_turns.push_back(turn);
        } else if (arg == "--capture") {
            if (!next(value)) {
                return 2;
            }
            options.capture = std::string(value);
        } else if (arg == "--gpu") {
            if (!next(value)) {
                return 2;
            }
            options.gpu_check = value == "check";
            if (options.gpu_check) {
                // The name may be left out: the next word is one unless it is an option.
                const bool named = i + 1 < args.size() && !args[i + 1].starts_with("-");
                value = named ? args[++i] : std::string_view{};
            }
            options.gpu = std::string(value);
        } else {
            err << "protekt-game: unknown option '" << arg << "'\n";
            return 2;
        }
    }
    return 0;
}

/// The people the Enemy side is, humans first.
std::size_t enemy_people(const Options& options) { return options.alien ? 0 : 1; }

/// G176: whether `people` has a manager in this battle: a doctrine, and a commander to give plans
/// to.
bool has_manager(const Options& options, std::size_t people) {
    return options.managed.doctrines.at(people).has_value()
           && (options.watch || people == enemy_people(options));
}

int write_ppm(const std::string& path, const std::vector<std::uint8_t>& rgba,
              const game::Extent& extent) {
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        return 1;
    }
    out << "P6\n" << extent.width << ' ' << extent.height << "\n255\n";
    for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) {
        out.put(static_cast<char>(rgba[i]));
        out.put(static_cast<char>(rgba[i + 1]));
        out.put(static_cast<char>(rgba[i + 2]));
    }
    return out ? 0 : 1;
}

/// THE DUMP (G23): the battle as it stands, written to the next free name in `dump_dir`, and the
/// path and a three-line summary said on `out`. Reads the sim and changes nothing in it, so a
/// battle that is dumped plays on exactly as one that is not.
void save_dump(const sim::Sim& sim, const DumpContext& context, const std::string& dump_dir,
               std::ostream& out, std::ostream& err) {
    // G54: the dump's own cost is said, so a stutter he presses P in is not blamed on it.
    using Clock = std::chrono::steady_clock;
    const auto since = [](Clock::time_point from) {
        return std::chrono::duration<double, std::milli>(Clock::now() - from).count();
    };
    const Clock::time_point dump_start = Clock::now();
    const std::string text = write_dump(sim, context);
    const double build_ms = since(dump_start);
    std::error_code ignored;
    const std::filesystem::path dir
        = std::filesystem::absolute(dump_dir, ignored).lexically_normal();
    const std::filesystem::path path = next_dump_path(dir, sim.seed(), sim.tick());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
    file.close();
    if (!file) {
        err << "protekt-game: P, but the dump could not be written to " << path.string() << '\n';
        return;
    }
    const double total_ms = since(dump_start);
    const auto living = std::count_if(sim.units().begin(), sim.units().end(),
                                      [](const sim::Unit& unit) { return unit.alive; });
    out << "protekt-game: P, so the situation is dumped to " << path.string() << '\n';
    out << "protekt-game:   tick " << sim.tick() << " seed " << sim.seed() << " hash "
        << sim.state_hash() << ", frame " << context.frame << ", map "
        << (context.map.path.empty() ? std::string("none (the seed's world)") : context.map.path)
        << '\n';
    std::string where = "gone";
    if (const sim::Unit* unit = sim.find(context.driven); unit != nullptr) {
        where = std::string(sim::to_string(unit->kind)) + " at ";
        sim::append_tiles(where, unit->x.raw);
        where += ' ';
        sim::append_tiles(where, unit->y.raw);
        where += unit->alive ? "" : ", destroyed";
    }
    out << "protekt-game:   "
        << (context.watch
                ? std::string("a watch, nobody driven")
                : "driving unit " + std::to_string(context.driven.value) + " (" + where + ")")
        << ", " << living << " units alive, " << sim.projectiles().size() << " shots in the air, "
        << sim.command_log().size() << " commands from tick 0\n";
    out << "protekt-game:   replay it: protekt-sim --dump " << path.string() << '\n';
    std::ostringstream cost; // a local stream: `out`'s precision is nobody else's to change
    cost << std::fixed << std::setprecision(1) << total_ms << " ms (" << build_ms
         << " to build the text, " << total_ms - build_ms << " to write " << text.size()
         << " bytes)";
    out << "protekt-game:   the dump itself took " << cost.str() << '\n';
}

/// The player's side of a frame and the world it plays in, in the order a frame needs them. `app`
/// decides what to present; `game::Session` decides what the input MEANS.
class Game {
public:
    Game(Options options, sim::Sim sim, const game::Session& session, const AudioPipeline& pipeline)
        : options_(std::move(options)), sim_(std::move(sim)), session_(session),
          terrain_cache_(options_.seed), stats_(sim_), inspect_(options_.inspect),
          afterlife_(options_.afterlife), pipeline_(pipeline),
          // 30 Hz is the rate the sim is designed and balanced at: 6 tiles/s at 30 ticks/s is the
          // 12 m/s hover tank in docs/PLAN.md. A stall is capped at 250 ms of catch-up.
          play_clock_(std::chrono::nanoseconds{1'000'000'000LL / 30},
                      std::chrono::nanoseconds{250'000'000LL}, TimeAccumulator::Clock::now()) {
        // G186: a save carries no function keys, so a loaded battle has none until he makes them.
        if (options_.load.empty()) {
            row_.seed_from_start(sim_, sim::Side::Player, nav_marks_.marks().size(),
                                 session_.driven());
        } else {
            row_.start_unkeyed(sim_, sim::Side::Player, nav_marks_.marks().size(),
                               session_.driven());
        }
    }

    [[nodiscard]] sim::Tick tick() const { return sim_.tick(); }
    /// G73: the eye as the battle draws it now, before the view-kick's heave -- where the edit
    /// mode starts when F12 leaves the battle.
    [[nodiscard]] game::Camera eye() const {
        if (afterlife_.active()) {
            return afterlife_.camera(); // G135: the eye he has is the one he is flying
        }
        return camera_yawed(camera_for(sim_, session_, options_.seed, hover_.z()),
                            options_.look_yaw_centirad);
    }
    /// G54: ask `scene` for the build's own phase times (`SceneOptions::timings`); off reads none.
    void time_the_build(bool on) noexcept { timed_build_ = on; }
    [[nodiscard]] const game::FrameTimings& build_timings() const noexcept {
        return build_timings_;
    }
    /// G54: what the ground's bake did in the last `scene`.
    [[nodiscard]] const game::TerrainBake::Report& bake_report() const {
        return terrain_bake_.report();
    }
    [[nodiscard]] std::uint64_t state_hash() const { return sim_.state_hash(); }
    void toggle_calibration() { calibration_ = !calibration_; }
    void toggle_world_map() { world_map_ = !world_map_; }

    /// The map's plants (G49a): drawn by the scene and read by nothing else.
    void set_scenery(std::vector<game::SceneryPlant> plants) { scenery_ = std::move(plants); }

    /// The files this battle was built from, exactly as read (G23): what a dump carries, so the
    /// file it writes stands alone.
    /// G80: the enemy commander's script, bound to the enemy units as they stand at tick 0.
    void script_enemy(const sim::Script& script) {
        enemy_.set_script(script, sim::observe(sim_, sim::Side::Enemy));
    }
    /// G149: a loaded battle's enemy commander, counts and script versions, as the replay left
    /// them, in place of `script_enemy`; and what to say of it, held on the notice line.
    void resume(LoadedBattle& loaded, const Dump& dump) {
        enemy_ = std::move(loaded.enemy);
        if (loaded.stats.has_value()) {
            stats_ = *loaded.stats;
        }
        versions_ = dump.script_versions;
        manager_ = std::move(loaded.managers.at(enemy_people(options_)));
        if (!loaded.notice.empty()) {
            hold_notice(loaded.notice, kLoadNoticeTicks);
        }
    }
    /// G176: the enemy's manager, when its people has a doctrine: it gives the enemy commander its
    /// plans from the first tick on. Nothing of it is shown: he is fighting it.
    void manage(int width, int height, const sim::Bases& bases) {
        const std::size_t people = enemy_people(options_);
        if (options_.managed.doctrines.at(people).has_value()) {
            manager_.emplace(options_.managed, people,
                             BattleGround{.seed = options_.seed,
                                          .width = width,
                                          .height = height,
                                          .layout = options_.layout,
                                          .bases = bases});
        }
    }
    /// G81: watch the scenario file for a newer script, for a world of `width` x `height` tiles.
    void watch_script(std::string path, std::string live_text, int width, int height,
                      const sim::Bases& bases) {
        script_watch_.emplace(std::move(path), std::move(live_text));
        script_watch_->set_bases(bases);          // G93: a newer script's relative points
        script_watch_->set_alien(options_.alien); // G97: and its live section

        world_width_ = width;
        world_height_ = height;
    }
    /// G90: write the enemy commander's script trace to `path` (`-`: `err`). False when the file
    /// cannot be opened.
    [[nodiscard]] bool trace_script(const std::string& path, std::ostream& err,
                                    const std::string& live_line) {
        if (path == "-") {
            err << live_line << '\n';
            trace_ = &err;
            say_refusals();
            enemy_.set_trace(&err);
            trace_scavengers(&err);
            return true;
        }
        trace_file_.open(path, std::ios::binary | std::ios::trunc);
        if (!trace_file_) {
            return false;
        }
        trace_file_ << live_line << '\n';
        trace_ = &trace_file_;
        say_refusals();
        enemy_.set_trace(&trace_file_);
        trace_scavengers(&trace_file_);
        return true;
    }
    /// G152: an order the enemy's commander gives another side's unit is said on the trace.
    void say_refusals() {
        enemy_orders_.say(trace_, options_.alien ? "human" : "alien",
                          options_.alien ? "alien" : "human");
    }
    /// G133: both sides' scavenger notes (a wait at a pile, an emergency pickup) join the script
    /// trace, one line each, stamped as the commander's are. An observer's: it reads, never writes.
    void trace_scavengers(std::ostream* out) {
        sim_.scavenge_notes([out](const sim::ScavengeNote& note) {
            *out << '[' << note.tick << "] " << sim::scavenge_note_line(note) << '\n';
        });
        // G137: a deploy refused for another's footprint says so in the same stream.
        sim_.deploy_notes([out](const sim::DeployNote& note) {
            *out << '[' << note.tick << "] " << sim::deploy_note_line(note) << '\n';
        });
        // G142: a builder that could not reach its site and gave the order up says so too.
        sim_.build_notes([out](const sim::BuildNote& note) {
            *out << '[' << note.tick << "] " << sim::build_note_line(note) << '\n';
        });
        // G187: and a turret its file gave a stance, which it has not got.
        sim_.stance_notes([out](const sim::StanceNote& note) {
            *out << '[' << note.tick << "] " << sim::stance_note_line(note) << '\n';
        });
        // G195: and a standing service truck that turns to a new patient.
        sim_.repair_notes([out](const sim::RepairNote& note) {
            *out << '[' << note.tick << "] " << sim::repair_note_line(note) << '\n';
        });
        // G190: and a producer with no room for what it built: who moved for it, or who would not.
        sim_.door_notes([this, out](const sim::DoorNote& note) {
            *out << '[' << note.tick << "] " << game::door_note_line(sim_, note) << '\n';
        });
    }
    /// G189: how a mission's objectives stand joins the trace: each clock when it starts and stops,
    /// and once a second while it runs. The one that decides the war is said on `out` too.
    void tell_objectives(std::ostream& out) {
        sim_.objective_notes([this, &out](const sim::ObjectiveNote& note) {
            const std::string line = objective_line(sim_, note.index, options_.alien);
            if (trace_ != nullptr) {
                *trace_ << '[' << note.tick << "] " << line << '\n';
            }
            if (sim_.decided_by() == std::optional{note.index}) {
                out << "protekt-game: tick " << note.tick << ": " << line << '\n';
            }
        });
    }
    /// G118: how big the world is, for the free camera's limits (the report and the script watch
    /// are told the same by their own calls).
    void set_world_size(int width, int height) noexcept {
        world_width_ = width;
        world_height_ = height;
    }
    /// G83: write the enemy commander's situation report to `path` as the battle runs.
    void report_to(const std::string& path, int width, int height, const SituationRules& rules,
                   std::ostream& err) {
        report_.emplace(path, sim::Side::Enemy, width, height, rules, err);
        world_width_ = width;
        world_height_ = height;
    }
    void set_sources(DumpSource map, DumpSource scenario) {
        map_source_ = std::move(map);
        scenario_source_ = std::move(scenario);
    }

    /// THE HANDS, recorded (G23): what the driver held this frame, stamped with the tick it was
    /// in force from. A compare a frame and, when something changed, one push (`InputTrack`). A
    /// paused frame is not recorded: nothing it holds reaches the sim.
    void record_hands(const input::InputFrame& hands, std::uint32_t frame) {
        if (paused_ || inspect_.active()) {
            return;
        }
        const input::HeldKeys& keys = session_.keys();
        const auto mrad = [](float radians) {
            return static_cast<std::int32_t>(std::lround(radians * 1000.0F));
        };
        input_track_.record(InputSample{
            .tick = sim_.tick(),
            .frame = frame,
            .driven = session_.driven(),
            .forward = keys.forward,
            .back = keys.back,
            .left = keys.left,
            .right = keys.right,
            .boost = keys.boost,
            .fire = std::any_of(hands.clicks.begin(), hands.clicks.end(),
                                [](const input::Click& click) {
                                    return click.pressed
                                           && click.button == input::MouseButton::Left;
                                }),
            .weapon = static_cast<std::uint8_t>(session_.weapon()),
            .heading_mrad = mrad(session_.heading()),
            .view_yaw_mrad = mrad(session_.view_yaw()),
            .view_pitch_mrad = mrad(session_.view_pitch()),
        });
    }

    /// THE DUMP (G23): the battle as it stands at the start of `frame` (1-based). See `save_dump`.
    void dump(std::uint32_t frame, std::ostream& out, std::ostream& err) const {
        DumpContext context;
        context.frame = frame;
        context.driven = session_.driven();
        context.alien = options_.alien;
        context.map = map_source_;
        context.scenario = scenario_source_;
        context.layout = options_.layout;
        context.input = &input_track_;
        // G149: a load's dump loads as it did. G176: and the manager's changes are in the same
        // list.
        context.script_versions
            = script_watch_.has_value() ? &script_watch_->versions() : &versions_;
        context.managed = manager_.has_value() ? &options_.managed : nullptr;
        context.day_time = day_time_now();
        save_dump(sim_, context, options_.dump_dir, out, err);
    }

    /// ESCAPE (AF). A paused game steps nothing, hears nothing and takes no orders; Escape toggles
    /// it. Escape has always cancelled an armed prompt (G's mark number, the attack and repair
    /// lists, an armed deploy, the nav chain), and a player in the middle of one means THAT, so an
    /// unpaused Escape with a prompt up is left for the session to spend. Otherwise it is the pause
    /// and is taken out of the frame, so pausing does not also clear the selection. While paused
    /// the keyboard's state is still tracked, so a key let go during the pause is not held on
    /// resume.
    void take_pause_key(input::InputFrame& hands) {
        if (inspect_.active()) {
            return; // the inspect mode owns the keyboard: Escape pauses nothing under a frozen eye
        }
        if (paused_) {
            session_.track_keys(hands);
        }
        const bool prompt
            = session_.go_armed() || session_.attack_armed() || session_.repair_armed()
              || session_.construct_armed() || session_.stance_armed() || session_.flee_armed()
              || session_.nav_list_armed() || session_.deploy_armed() || session_.unit_list_armed()
              || session_.tilde_steps() || nav_menu_.state() != game::NavState::Closed;
        const auto is_pause = [&](const input::KeyEvent& key) {
            return input::pause_pressed(key) && (paused_ || !prompt);
        };
        if (std::any_of(hands.keys.begin(), hands.keys.end(), is_pause)) {
            paused_ = !paused_;
            hands.keys.erase(std::remove_if(hands.keys.begin(), hands.keys.end(), is_pause),
                             hands.keys.end());
        }
    }
    [[nodiscard]] bool paused() const noexcept { return paused_; }

    /// G118 THE INSPECT KEY. Takes the toggle out of this frame's hands (armed only: unarmed it
    /// touches nothing), and while inspecting flies the free camera by this frame's hands. The
    /// session is told which keys are held and nothing else -- a key let go while the eye was
    /// free must not be held on return, as in the pause menu -- and its trigger is let go. The
    /// frame is then frozen: `command` asks nothing of the sim, `advance` steps nothing and
    /// `scene` draws the observer's picture. The battle's own camera is derived from the sim and
    /// the session, neither of which is touched, so leaving gives it back exactly.
    void take_inspect_key(input::InputFrame& hands, std::ostream& out) {
        if (!inspect_.armed()) {
            return;
        }
        const bool was = inspect_.active();
        if (inspect_.take_key(hands, eye())) {
            if (inspect_.active() != was) {
                out << "protekt-game: inspect: "
                    << (inspect_.active()
                            ? "the battle is frozen at tick " + std::to_string(sim_.tick())
                                  + ", hash " + std::to_string(sim_.state_hash())
                                  + "; fly with WASD Q/E Shift and the mouse, every unit is shown, "
                                    "Ctrl+I returns"
                            : "back in the battle at tick " + std::to_string(sim_.tick())
                                  + ", hash " + std::to_string(sim_.state_hash()))
                    << '\n';
            }
        }
        if (inspect_.active()) {
            session_.track_keys(hands);
            session_.release_trigger();
            inspect_.fly(hands, fly_seconds_, options_.seed, world_width_, world_height_,
                         kInspectViewRadiusTiles);
        }
    }
    [[nodiscard]] bool inspecting() const noexcept { return inspect_.active(); }

    /// G183 THE INFO PANEL'S KEYS: every key of the frame, before any reader takes one out.
    void hear_info_keys(input::InputFrame& hands, std::ostream& out) {
        const bool was = info_.open();
        info_.hear(hands);
        say_info_closed(was, out);
    }

    /// THE SECONDS A FREE CAMERA FLIES THIS FRAME: a scripted frame is one tick's worth, a played
    /// one the wall clock since the last, capped. Read ONCE a frame, by the loop, for both free
    /// cameras: each used to read it for itself, and with `--inspect` and `--afterlife` both armed
    /// the second read found the clock just reset, so a dead seat's keys were held and flew it by
    /// no time at all (G150). Every frame, so the first flying one is not credited with the time
    /// since the last flight.
    void read_fly_clock() {
        if (options_.frames != 0) {
            fly_seconds_ = 1.0F / static_cast<float>(sim::kTicksPerSecond);
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        fly_seconds_ = std::min(std::chrono::duration<float>(now - last_fly_).count(), 0.1F);
        last_fly_ = now;
    }

    /// G135 THE AFTERLIFE. With `--afterlife`, once a frame and before `command`: while the seat is
    /// alive remember the eye it has; once it is dead the free camera starts there and flies by
    /// this frame's hands. The session is told it is spectating (so it reads X and nothing else)
    /// and its trigger is let go. Nothing here touches the sim; a frozen eye (inspect) and the
    /// pause hold the camera where it is, and a flag that is off returns before reading anything.
    void take_afterlife(const input::InputFrame& hands) {
        afterlife_line_.clear();
        if (!afterlife_.armed()) {
            return;
        }
        if (inspect_.active()) {
            return;
        }
        const sim::UnitId seat = session_.driven();
        const bool dead = seat.valid() && !is_alive(sim_, seat);
        if (!dead) {
            living_eye_ = eye();
        }
        afterlife_.update(dead, living_eye_);
        session_.spectate(afterlife_.active());
        if (afterlife_.active()) {
            // (The keys are tracked by `Session::frame` itself, so one let go is not held on
            // return.)
            session_.release_trigger();
            if (!paused_) {
                afterlife_.fly(hands, fly_seconds_, options_.seed, world_width_, world_height_);
            }
            if (trace_ != nullptr) {
                afterlife_line_ = afterlife_.trace(hands, paused_ ? 0.0F : fly_seconds_);
            }
        }
    }

    /// G150 THE INSTRUMENT: one line a frame on the `--script-trace` stream while the seat was dead
    /// under `--afterlife` -- what the flyer was given and made of it, then what the session's hop
    /// reader was given (`rest`, the frame after every earlier reader) and what it answered. Off
    /// without a trace, and a reader only.
    void trace_afterlife(const input::InputFrame& rest) const {
        if (trace_ == nullptr || afterlife_line_.empty()) {
            return;
        }
        *trace_ << '[' << sim_.tick() << "] afterlife: " << afterlife_line_ << " | hop reader "
                << trace_keys(rest) << (paused_ ? " paused" : "") << " driving "
                << session_.driven().value;
        if (!paused_ && !session_.message().empty()) {
            *trace_ << ": " << session_.message();
        }
        *trace_ << '\n';
    }

    /// THE CLOCK NOW (G66): the one place the current time of day is worked out, so the picture and
    /// the dump cannot disagree. Game time is the sim's tick: a paused frame does not move it.
    [[nodiscard]] float day_time_now() const {
        return game::clock_time(options_.time_of_day, options_.day_length_minutes,
                                static_cast<double>(sim_.tick())
                                    / static_cast<double>(sim::kTicksPerSecond));
    }

    /// What the player does with this frame's hands: the orders, the enemy's reply, and the
    /// message to say. Returns the scene options as of the end of the last frame -- the picking
    /// needs the camera, and one frame of staleness is invisible: the tank does not teleport.
    game::SceneOptions command(const input::InputFrame& hands, const game::Extent& extent,
                               std::ostream& out, std::ostream& err) {
        game::SceneOptions scene_options;
        scene_options.seed = options_.seed;
        scene_options.climate = options_.climate; // the map's ground and air: paint only
        // G50: the map's time of day, on the one clock. Game time is the sim's tick, so a recorded
        // battle replays under the same sky. A day length of 0 never moves it.
        scene_options.day_time = day_time_now();
        scene_options.camera = camera_yawed(camera_for(sim_, session_, options_.seed, hover_.z()),
                                            options_.look_yaw_centirad);
        if (afterlife_.active()) {
            scene_options.camera
                = afterlife_.camera(); // G135: the crosshair picks from where he flies
        }
        scene_options.extent = extent;
        scene_options.radius_tiles = kWorldViewRadiusTiles; // you see as far as your radar reaches
        scene_options.aim = game::aim_from(hands, extent);
        scene_options.viewer_unit = radar_viewer(session_, options_.no_radar);
        scene_options.driven_unit = session_.driven();
        scene_options.show_motes = true;       // the specks in the air (AH): view-only
        scene_options.show_stamp = true;       // G40: a screenshot names the build that drew it
        scene_options.nav_marks = &nav_marks_; // G-then-a-number reads the marks
        scene_options.row = &row_;             // F1-F10 select what the row holds
        scene_options.factions = game::factions_for(options_.alien); // --alien swaps the pair
        player_alive_before_ = is_alive(sim_, session_.driven());
        if (paused_ || inspect_.active()) {
            // A held trigger does not outlive the menu: its release would be swallowed here.
            session_.release_trigger();
            trace_afterlife(hands);
            // Nothing is asked of the sim: not the player's orders, not the enemy's reply. An order
            // enqueued now would sit in the hashed pending list and the battle would depend on
            // when the menu was opened.
            return scene_options;
        }

        // THE NAV CHAIN (MENU-NAV) sees the keys first: while its left menu is open it owns SPACE,
        // TAB and the digits and shuts the top menu out, and it may only open from the top menu --
        // no selection menu, no G prompt, no attack list. The marks are the player's own pins,
        // held here and never given to the sim.
        const bool top_menu
            = !session_.go_armed() && !session_.attack_armed() && !session_.tilde_steps()
              && menu_for(sim_, session_, scene_options, session_.attack_armed()).empty();
        if (info_.answer(sim_, scene_options)) { // G183: `I`, on what the crosshair is on
            out << "protekt-game: info: ";
            for (std::size_t i = 0; i < info_.lines().size(); ++i) {
                out << (i == 0 ? "" : ", ") << info_.lines()[i];
            }
            out << '\n';
        }
        input::InputFrame rest = hands;
        if (!afterlife_.active()) { // a dead seat opens no menu: the session reads only its X
            rest.keys = nav_menu_.handle(hands.keys, nav_marks_, game::nav_aim(sim_, scene_options),
                                         top_menu);
        }
        if (!nav_menu_.message().empty()) {
            out << "protekt-game: " << nav_menu_.message() << '\n';
        }
        std::vector<sim::Order> orders;
        session_.frame(rest, sim_, scene_options, orders);
        trace_afterlife(rest);
        if (afterlife_.active() && is_alive(sim_, session_.driven())) {
            // He hopped into a living vehicle: the free camera is over, this frame already shows
            // the new seat.
            afterlife_.update(false, living_eye_);
            session_.spectate(false);
        }
        if (!manager_.has_value()) { // a managed enemy is asked once a tick: `managed_enemy`
            // G81: a newer script is applied HERE, between two ticks -- after the last step and
            // before this tick's think -- and its tick and bytes are kept for the dump.
            const sim::Observation enemy_view = sim::observe(sim_, sim::Side::Enemy);
            if (script_watch_.has_value()) {
                script_watch_->poll(enemy_view, enemy_, options_.seed, world_width_, world_height_,
                                    out, err, options_.layout);
            }
            enemy_answers(enemy_view, orders);
        }
        for (const sim::Order& order : orders) {
            sim_.enqueue(order);
        }
        // A roster key the roster refused: keep its sentence on screen a few seconds, since the
        // session's own message lasts one frame.
        for (const input::KeyEvent& key : rest.keys) {
            if ((input::function_key(key) != 0 || input::mark_digit(key) >= 0)
                && !session_.message().empty()) {
                hold_notice(std::string(session_.message()));
            }
        }
        // G146: the unit cap's refusal is held whatever key it answered (SPACE places a building,
        // letting go of shift sends a batch), and a queue that stops at the cap says so unasked.
        const std::string capped = game::unit_cap_message();
        const bool stopped = cap_notice_.update(sim_);
        if (stopped || session_.message() == capped) {
            hold_notice(capped);
        }
        // G156: and so is a busy Constructor's, which SPACE can meet too.
        if (session_.message() == game::kRefusalStillBuilding) {
            hold_notice(std::string(game::kRefusalStillBuilding));
        }
        // G180: who is in the way of a building, or that they are stepping aside: SPACE's answer,
        // or the site's own a moment later.
        if (session_.site_said()) {
            hold_notice(std::string(session_.message()));
        }
        // G190: a producer of his that has nowhere to put what it built says so, once.
        if (const std::optional<std::string> room
            = room_notice_.update(sim_, game::factions_for(options_.alien));
            room.has_value()) {
            hold_notice(*room);
            out << "protekt-game: " << *room << '\n';
        }
        for (const std::string& line : session_.take_site_lines()) {
            if (trace_ != nullptr) {
                *trace_ << '[' << sim_.tick() << "] " << line << '\n';
            }
        }
        // G168: said once, unasked, so it has to stay long enough to be read.
        if (session_.message() == game::kLastScavengerKept) {
            hold_notice(std::string(game::kLastScavengerKept));
        }
        if (stopped && session_.message() != capped) {
            out << "protekt-game: " << capped << '\n';
        }
        announce(out);
        return scene_options;
    }

    /// The enemy commander's think on `view`, its orders into `orders`.
    void enemy_answers(const sim::Observation& view, std::vector<sim::Order>& orders) {
        const std::size_t others = orders.size();
        enemy_.think(view, orders);
        enemy_orders_.check(sim_, orders, others);
        if (report_.has_value()) { // G83: after the think and before anything is enqueued
            report_->update(view, enemy_);
        }
    }

    /// G176: THE MANAGED ENEMY, at the top of a tick: its manager, then its commander. Once a TICK,
    /// where an unmanaged one is asked once a frame: a frame that runs two ticks may step over a
    /// think, and one that runs none thinks twice, so what a manager saw would hang on how fast the
    /// window draws, and a load, which asks at every tick, would not find it where it was.
    void managed_enemy(SideManager& manager, std::ostream& err) {
        if (!enemy_.thinks_at(sim_.tick())) {
            return;
        }
        const sim::Observation view = sim::observe(sim_, sim::Side::Enemy);
        SideManager::Turn turn = manager.turn(view, enemy_);
        if (turn.version.has_value()) {
            versions_.push_back(std::move(*turn.version));
        } else if (!turn.said.empty()) {
            err << "protekt-game: tick " << view.tick << ": the " << kPeoples.at(manager.people())
                << " side " << turn.said << '\n';
        }
        std::vector<sim::Order> orders;
        enemy_answers(view, orders);
        for (const sim::Order& order : orders) {
            sim_.enqueue(order);
        }
    }

    /// Keeps `text` on the notice line for `ticks`.
    void hold_notice(std::string text, sim::Tick ticks = kNoticeTicks) {
        notice_ = std::move(text);
        notice_until_ = sim_.tick() + ticks;
    }

    /// Says the session's message once, when it changes. The sim's answer to a trigger arrives in
    /// `advance`, after `command`, so this runs again after the step.
    void announce(std::ostream& out) {
        if (!session_.message().empty() && session_.message() != last_message_) {
            out << "protekt-game: " << session_.message() << '\n';
            last_message_ = std::string(session_.message());
        }
    }

    /// Steps the sim, and hears it. PLAY mode advances on the wall clock at 30 Hz, so the tank
    /// drives at the speed the sim is designed for whatever the renderer manages. A scripted run
    /// advances exactly ticks_per_frame times and never reads a clock, so its capture stays
    /// reproducible.
    void advance(const game::SceneOptions& scene_options, std::ostream& err) {
        // The wall clock is read while paused too, and its ticks are thrown away by the pipeline:
        // the time spent in the menu must not come due as a burst of ticks on resume.
        const std::uint32_t steps = options_.frames == 0
                                        ? play_clock_.steps_at(TimeAccumulator::Clock::now())
                                        : options_.ticks_per_frame;
        // The trigger waits for a step to be judged on: with none this frame, the pull stays
        // pending (the flag is drained only when the sim is stepped).
        // G118: a frozen eye is as still as the menu: no step, no voice, no order.
        const bool frozen = paused_ || inspect_.active();
        const bool trigger_pulled = steps > 0 && !frozen && session_.take_shot_voice();
        // D4: the wakes this frame must draw come out of the sim's own before-and-after, rather
        // than out of the audio path -- a headless capture has no ear, and a wreck smokes whether
        // or not anyone is alive to hear it. One snapshot per FRAME, not per tick. A frame that
        // stepped nothing keeps the last frame's deaths, because a frozen sim has a frozen picture.
        const sim::UnitSnapshot before = sim_.units();
        const sim::Tick stamp = sim_.tick();
        AudioFrame audio = audio_frame_for(sim_, session_, scene_options.camera, trigger_pulled,
                                           player_alive_before_);
        audio.paused = frozen; // sound is derived from a stepped tick: none is, so none is heard
        audio.stats = &stats_;
        if (manager_.has_value()) {
            audio.before_step = [this, &err, &manager = *manager_] { managed_enemy(manager, err); };
        }
        const AdvanceResult result
            = pipeline_.advance(sim_, steps, audio, hit_flash_, hit_mark_, radar_activity_);
        // The sim's own answer to the trigger: it launched nothing, so say why.
        if (result.trigger_refused) {
            session_.trigger_refused(sim_);
        }
        for (const AdvanceResult::Touchdown& down : result.touchdowns) {
            shell_bursts_.land(down.tick, down.landing.tile_x, down.landing.tile_y);
        }
        for (const AdvanceResult::Muzzle& shot : result.muzzles) {
            light_flashes_.muzzle(shot.tick, shot.shooter, shot.kick);
        }
        for (const AdvanceResult::Touchdown& down : result.blasts) {
            light_flashes_.blast(down.tick, down.landing.tile_x, down.landing.tile_y);
        }
        // A3: the driven gun's kick, by its weapon's class, from the cue the shot carried. A later
        // shot re-arms it, so the frame's last shot is the one the view shows.
        for (const game::FireCue& cue : result.fired) {
            view_kick_.kick(cue.kick, sim_.tick());
        }
        if (steps > 0 && !frozen) {
            wakes_.after_frame(before, sim_, stamp);
            strides_.after_frame(before, sim_); // the legs walk by the ground the frame covered
        }
        refresh_row();
    }

    /// The frame, as of now. The hover advances once per tick the sim has run, off the sim's own
    /// counter, from the ground under the tank where it now stands. A dead player has no hull to
    /// float.
    game::Scene scene(game::SceneOptions scene_options, std::ostream& out) {
        if (inspect_.active()) {
            return inspect_scene(scene_options.extent);
        }
        const sim::UnitId driven = session_.driven();
        for (const sim::Unit& unit : sim_.units()) {
            if (unit.id == driven) {
                hover_.advance(sim_.tick(), game::ground_metres(options_.seed, unit.x, unit.y),
                               session_.keys().boost);
                // `advance` has just given the hover a height.
                if (const std::optional<float> z = hover_.z(); z.has_value()) {
                    scene_options.hover = game::SceneOptions::Hovering{driven, *z};
                }
                break;
            }
        }
        // A3: the view heaves up for an instant when the driven gun fires (`game::ViewKick`). The
        // DRAWN camera only: the aim, the turret and the sim never see it.
        const bool flying = afterlife_.active(); // G135: a dead seat, a free camera, no instruments
        const float heave = paused_ ? 0.0F : view_kick_.heave(sim_.tick());
        scene_options.camera
            = flying ? afterlife_.camera()
                     : game::kicked_camera(
                           camera_yawed(camera_for(sim_, session_, options_.seed, hover_.z()),
                                        options_.look_yaw_centirad),
                           heave);
        // G69: the muzzle's light is a lamp at the barrel (`light_flashes_`), not a wash over the
        // whole world: `muzzle_flash` stays zero here. Paused, nothing is alight.
        scene_options.flashes = paused_ ? nullptr : &light_flashes_;
        // The turret's angle relative to the hull: `Session` exposes the hull's heading and the
        // turret's world yaw (`view_yaw`), but not `PlayerCommander::turret_yaw` itself, so it is
        // their wrapped difference -- the same number, without adding an accessor.
        scene_options.facing = game::SceneOptions::Facing{
            driven, session_.heading(),
            game::Camera::wrap_angle(session_.view_yaw() - session_.heading()),
            session_.view_pitch()};
        headings_.observe(sim_);
        scene_options.headings = &headings_;
        scene_options.dark_lamps = &session_.dark_lamps(); // G68: L; a look
        scene_options.strides = &strides_;
        scene_options.terrain = &terrain_cache_;     // the per-seed memo the mesh reads through
        scene_options.terrain_bake = &terrain_bake_; // the ground, built once and copied (G47b)
        scene_options.timings = timed_build_ ? &build_timings_ : nullptr; // G54: measures, no more
        scene_options.scenery = scenery_;           // the map's plants: drawn, nothing else (G49a)
        scene_options.buildings = &building_cache_; // standing buildings, built once (N8)
        // The red wash would tint the statistics screen; a frozen tick would hold it forever.
        scene_options.hit_flash = paused_ ? 0.0F : hit_flash_.level(sim_.tick());
        scene_options.statistics = paused_ ? &stats_ : nullptr;
        scene_options.events
            = wakes_.events(); // D4: every wreck still alight, not only this frame's
        scene_options.weapon = session_.weapon();
        scene_options.assist_target = session_.assist_target();
        scene_options.readout_lock = session_.readout_lock();
        // G183: the panel's clock and its lines, on the picture about to be drawn.
        const bool reading = info_.open();
        info_.look(sim_, scene_options);
        say_info_closed(reading, out);
        scene_options.info_lines = info_.lines();
        scene_options.info_own = info_.own();
        // Spent while a trigger would launch nothing: reloading, or a turret not yet mounted.
        scene_options.reloading = game::trigger_spent(sim_, driven);
        scene_options.shell_bursts = &shell_bursts_;
        scene_options.nav_marks = &nav_marks_;
        scene_options.radar_activity = &radar_activity_;
        scene_options.row = &row_;
        if (session_.deploy_armed() && !flying) {
            // The footprint the armed deploy would build, where the reticle meets the ground: the
            // same tile SPACE would deploy at, clipped onto the map the way the sim clips it.
            if (const game::NavAim aim = game::nav_aim(sim_, scene_options); aim.on_ground()) {
                const sim::Footprint site = sim::footprint_at(aim.tile_x, aim.tile_y);
                scene_options.deploy_preview = game::DeployPreview{
                    site, sim::deploy_site_ok(sim_.seed(), sim_.units(), aim.tile_x, aim.tile_y)};
            }
        }
        if (const std::optional<game::Placing> placing
            = flying ? std::nullopt : session_.placing()) {
            // The building armed in the CONSTRUCT panel: its footprint, turned as it is, on the
            // ground under the reticle -- green where SPACE builds it, red where it refuses.
            if (const game::NavAim aim = game::nav_aim(sim_, scene_options); aim.on_ground()) {
                scene_options.deploy_preview = game::placement_preview(
                    sim_, *placing, aim.tile_x, aim.tile_y, session_.driven());
            }
        }
        scene_options.objectives = objective_hud(sim_, sim::Side::Player); // G189
        scene_options.show_radar_mesh = !options_.no_radar_mesh;
        scene_options.show_world_map = world_map_;
        if (flying) {
            scene_options.notice = afterlife_.notice(); // he is a spectator, and the HUD says so
        } else if (session_.go_armed()) {
            // Never expires: the prompt is on screen for exactly as long as the mode lasts.
            scene_options.notice = std::string(game::kGoPrompt);
        } else if (sim_.tick() < notice_until_) {
            scene_options.notice = notice_;
        } else {
            scene_options.notice = inspect_.notice(sim_.tick()); // G118: empty unless frozen
        }
        scene_options.reticle_pulse = options_.pulse_percent >= 0
                                          ? static_cast<float>(options_.pulse_percent) / 100.0F
                                          : hit_mark_.level(sim_.tick());
        // The target SPACE would attack: one answer for the menu's `SPACE Attack` row (through
        // `menu_for`) and for the red line, label and bar the scene draws from it. The nav chain
        // owns SPACE while it is open, so nothing is offered then.
        // The nav chain's own white line, to the tile SPACE GET NAV would mark.
        if (nav_menu_.state() == game::NavState::Placing && !flying) {
            scene_options.nav_spot
                = app::nav_line_target(nav_menu_.state(), game::nav_aim(sim_, scene_options));
        }
        if (nav_menu_.state() == game::NavState::Closed && !flying) {
            scene_options.attack_target = attack_offer(sim_, session_, scene_options);
            scene_options.repair_target = repair_offer(sim_, session_, scene_options);
            scene_options.deploy_pool = deploy_line_target(sim_, session_, scene_options);
            scene_options.go_here_spot = go_here_line_target(sim_, session_, scene_options);
        }
        // The rows live in a NAMED LOCAL that outlives the build below: SceneOptions holds a
        // pointer and nothing owned, so pointing it at a temporary would leave a dangling menu in
        // the frame. An open nav chain is the left menu; it can only have opened from the top
        // menu, so no selection menu is shown with it.
        const std::vector<game::MenuRow> menu
            = flying ? std::vector<game::MenuRow>{} // a dead seat is offered no command
              : nav_menu_.state() != game::NavState::Closed
                  ? game::nav_menu_rows(nav_menu_.state(), nav_marks_,
                                        game::nav_aim(sim_, scene_options), scene_options.camera)
                  : menu_for(sim_, session_, scene_options, session_.attack_armed());
        scene_options.show_menu = true;
        scene_options.menu = menu.empty() ? nullptr : &menu;
        return calibration_ ? game::build_calibration_scene(scene_options)
                            : game::build_scene(sim_, scene_options, session_.selection().units());
    }

    /// G118: the frozen battle seen from the free camera: the observer's picture (`see_all`: every
    /// unit of both sides) and none of the player's instruments -- no radar, reticle or menu, for
    /// nothing is picked and nobody commands. Reads the sim and the view memos and writes none of
    /// them: the headings, strides and wake log stand as the last live frame left them, which is
    /// what a frozen sim has.
    game::Scene inspect_scene(const game::Extent& extent) {
        game::SceneOptions options;
        options.seed = options_.seed;
        options.climate = options_.climate;
        options.day_time = day_time_now();
        options.extent = extent;
        options.radius_tiles = kInspectViewRadiusTiles;
        options.factions = game::factions_for(options_.alien);
        inspect_.look(options); // the free camera, and every unit
        options.show_ship_gauge = false;
        options.show_ledger = false;
        options.show_outcome = false;
        options.show_radar_mesh = false;
        options.show_world_map = world_map_; // R still opens it: a view
        options.map_follows_camera = true;   // ... and it marks where the free eye is
        options.headings = &headings_;
        options.strides = &strides_;
        options.terrain = &terrain_cache_;
        options.terrain_bake = &terrain_bake_;
        options.buildings = &building_cache_;
        options.scenery = scenery_;
        options.events = wakes_.events();
        options.nav_marks = &nav_marks_;
        options.notice = inspect_.notice(sim_.tick());
        return game::build_scene(sim_, options, {});
    }

private:
    /// The free camera sees as far as the edit mode and the watch do.
    static constexpr int kInspectViewRadiusTiles = 64;
    Options options_;
    sim::Sim sim_;
    game::Session session_;
    game::Hover hover_;
    /// The kills still smoking, kept for `kSmokeTicks` after the frame that saw them (D4).
    game::WakeLog wakes_;
    game::HitFlash hit_flash_;
    game::HitMark hit_mark_;
    game::ViewKick view_kick_; ///< A3: the view's heave and the muzzle's flash; never the sim's
    game::RadarActivity radar_activity_; ///< who moved or fired lately: the radar's tail
    game::LightFlashes light_flashes_;   ///< G69: the muzzle and impact lamps alight
    game::ShellBursts shell_bursts_;     ///< G11: where the player's shells are bursting
    game::NavMarks nav_marks_;
    game::NavMenu nav_menu_; ///< `top menu -> n` and `top menu -> ~`: app-side, like the marks
    game::Headings headings_;
    game::Strides strides_;
    /// The world's per-tile answers for this session's seed, remembered (game/terrain_cache.hpp):
    /// the terrain mesh asks the world five times a tile and is rebuilt every frame, so this is the
    /// difference between 12.1 ms and ~2.5 ms of a frame at radius 24. One cache, one seed: the
    /// seed is fixed for the session, so the cache is never stale.
    game::TerrainCache terrain_cache_;
    /// The ground's mesh and smoothed normals, baked per tile and copied per frame (G47b,
    /// game/terrain_bake.hpp): 11 of the 13.5 ms a bare-ground frame spent in `build_scene` at
    /// radius 40. A view; no sim state.
    game::TerrainBake terrain_bake_;
    bool timed_build_{false};          ///< G54: the slow frame log is on
    game::FrameTimings build_timings_; ///< G54: the last `scene`'s phases, when `timed_build_`
    std::vector<game::SceneryPlant> scenery_; ///< the map's plants (G49a); a view, no sim state
    /// The standing buildings' meshes (game/building_cache.hpp, N8): built the first frame each is
    /// seen and copied out after, so they are not re-smoothed every frame. A memo; no sim state.
    game::BuildingMeshCache building_cache_;
    bool world_map_{false};   // R toggles the map view; a view, it never touches the sim
    bool calibration_{false}; // C toggles the colour calibration view; it never touches the sim
    bool player_alive_before_{false};
    /// ESC pauses (AF). VIEW STATE: it is not in the sim and not in its hash, and the only trace a
    /// pause leaves in a battle is the ticks that were not stepped.
    bool paused_{false};
    /// The statistics screen's counts, read off the sim a step at a time (game/stats.hpp).
    game::BattleStats stats_;
    /// G118: the inspect key's state and the free camera. A view: never in the sim or its hash.
    Inspector inspect_;
    game::InfoPanel info_; ///< G183: `I`'s panel. A view, like the readout.
    /// G135: `--afterlife`'s free camera, and the eye the battle had while the seat still lived.
    Afterlife afterlife_;
    game::Camera living_eye_{};
    std::chrono::steady_clock::time_point last_fly_{std::chrono::steady_clock::now()};
    float fly_seconds_{0.0F}; ///< this frame's, as `read_fly_clock` left it
    ai::ScriptedCommander enemy_;
    OrderGate enemy_orders_{sim::Side::Enemy}; ///< G152: and only its own side's units
    std::optional<ScriptWatch> script_watch_{};
    std::optional<SideManager> manager_{};  ///< G176: the enemy's
    std::vector<ScriptVersion> versions_{}; ///< G149: the loaded dump's; G176: and the manager's
    std::ofstream trace_file_{};            ///< G90
    std::ostream* trace_{nullptr};          ///< G150: where `--script-trace` goes, if it does
    std::string afterlife_line_{}; ///< G150: this frame's trace, the flyer's half; empty: no line
    std::optional<SituationWriter> report_{}; ///< G83
    int world_width_{sim::kMapTiles};
    int world_height_{sim::kMapTiles};
    AudioPipeline pipeline_;
    TimeAccumulator play_clock_;
    std::string last_message_;
    /// What a roster key just said, held for `kNoticeTicks` of sim time (tick-based, so a scripted
    /// capture shows it identically every run).
    static constexpr sim::Tick kNoticeTicks = 3 * sim::kTicksPerSecond;
    static constexpr sim::Tick kLoadNoticeTicks = 10 * sim::kTicksPerSecond; ///< G149
    std::string notice_;
    sim::Tick notice_until_{0};
    game::RoomNotice room_notice_;   ///< G190: a producer of his waits for room
    game::UnitCapNotice cap_notice_; ///< G146: the player's queue stopped at the unit cap
    /// The command row (ROW-SLOTS): which key holds which units. Refreshed once per frame, right
    /// after the sim steps, so the input of the next frame and the picture of this one agree.
    game::RowState row_;
    /// G23: the driver's hands over the battle, and the files the battle was built from.
    InputTrack input_track_;
    DumpSource map_source_;
    DumpSource scenario_source_;

    void say_info_closed(bool was_open, std::ostream& out) const {
        if (was_open && !info_.open()) {
            out << "protekt-game: info closed at tick " << sim_.tick() << '\n';
        }
    }

    void refresh_row() {
        row_.update(sim_, sim::Side::Player, nav_marks_.marks().size(), session_.driven(),
                    session_.held_batch());
    }
};

/// The keys and pointer a run puts in the player's hands on its own, for a frame nobody is
/// sitting at.
void script_hands(const Options& options, std::uint32_t frame, input::InputFrame& hands) {
    if (options.autodrive) {
        hands.keys.push_back(input::KeyEvent{input::kKeyW, true, false});
    }
    if (std::find(options.nav_frames.begin(), options.nav_frames.end(), frame + 1)
        != options.nav_frames.end()) {
        hands.keys.push_back(input::KeyEvent{input::kKeyN, true, false});
    }
    if (std::find(options.go_frames.begin(), options.go_frames.end(), frame + 1)
        != options.go_frames.end()) {
        hands.keys.push_back(input::KeyEvent{input::kKeyG, true, false});
    }
    if (std::find(options.map_frames.begin(), options.map_frames.end(), frame + 1)
        != options.map_frames.end()) {
        hands.keys.push_back(input::KeyEvent{input::kKeyR, true, false});
    }
    if (std::find(options.target_frames.begin(), options.target_frames.end(), frame + 1)
        != options.target_frames.end()) {
        hands.keys.push_back(input::KeyEvent{input::kKey1 + 2, true, false});
    }
    for (const Options::DigitPress& press : options.digit_presses) {
        if (press.frame == frame + 1) {
            hands.keys.push_back(input::KeyEvent{
                press.digit == 0 ? input::kKey0 : input::kKey1 + press.digit - 1, true, false});
        }
    }
    for (const Options::KeyPress& press : options.key_presses) {
        if (press.frame == frame + 1) {
            hands.keys.push_back(input::KeyEvent{press.scancode, true, false, press.ctrl});
        }
    }
    // The doc promises one key on the FIRST frame, and the flag's purpose is a single scripted
    // toggle -- pressing every frame would flip F11 off again on the next one.
    if (options.press_scancode >= 0 && frame == 0) {
        hands.keys.push_back(input::KeyEvent{options.press_scancode, true, false,
                                             options.press_ctrl, options.press_alt});
    }
    if (frame < options.switches) {
        // The weapon switch is a right CLICK now, so a scripted switch is a real click: the aim
        // point is what the interaction reads, and the pixel is not.
        hands.clicks.push_back(input::Click{0, 0, input::MouseButton::Right, true, false});
    }
    if (frame == 0 && options.look_up_centirad > 0) {
        hands.mouse_dy
            = -static_cast<float>(options.look_up_centirad) / 100.0F / game::kLookRadiansPerPixel;
    }
    if (options.level_frame > 0 && frame + 1 == options.level_frame) {
        hands.mouse_dy
            = static_cast<float>(options.look_up_centirad) / 100.0F / game::kLookRadiansPerPixel;
    }
    if (options.fire_frame > 0 && frame + 1 == options.fire_frame) {
        // A CLICK, NOT A HOLD (G51): press and release in one frame, as `--click` does, so the
        // trigger is not left down to fire again the moment the gun is ready.
        hands.clicks.push_back(input::Click{0, 0, input::MouseButton::Left, true, false});
        hands.clicks.push_back(input::Click{0, 0, input::MouseButton::Left, false, false});
    }
    for (const Options::LookPress& press : options.look_presses) {
        if (press.frame == frame + 1) {
            hands.add_motion(static_cast<float>(press.dx), static_cast<float>(press.dy));
        }
    }
    for (const Options::WheelTurn& turn : options.wheel_turns) {
        if (turn.frame == frame + 1) {
            hands.wheel += turn.notches;
        }
    }
    for (const Options::ClickPress& press : options.click_presses) {
        if (press.frame == frame + 1) {
            hands.clicks.push_back(input::Click{0, 0, press.button, true, false});
            hands.clicks.push_back(input::Click{0, 0, press.button, false, false});
        }
    }
    if (options.cursor_placed) {
        hands.cursor_x = options.cursor_x;
        hands.cursor_y = options.cursor_y;
        hands.cursor_known = true;
    }
}

/// The unit the human drives: the one the scenario file marked `player = true`, else the first
/// tank of the side (G99: `sim::seat_unit` is the one place that answers it). G152: a file's alien
/// side is written to be commanded and may have neither, so from the alien's chair it is then the
/// side's first unit that moves -- the seat a loaded battle falls back to (`load_seat`).
sim::UnitId player_tank(const sim::Sim& sim, bool alien) {
    return alien ? load_seat(sim, sim::UnitId{}) : sim::seat_unit(sim, sim::Side::Player);
}

/// How one phase of a run ended: a run is a battle, or the edit mode, or one and then the other --
/// F12 is the door between them (G21).
enum class PhaseEnd : std::uint8_t {
    Done,   ///< the frames ran out, the window closed or the player quit
    Failed, ///< a frame could not be rendered
    Edit,   ///< F12 in a battle on a map file: into the edit mode
    Play,   ///< out of the edit mode into a battle on the file as it is on disk: F12, once the
            ///< save was kept, or Escape, which saves nothing (G159)
};

/// P pressed this frame (G23), and TAKEN OUT of it: the dump is a look at the battle, so the key
/// must not reach the session, where "any other key" closes an armed prompt.
bool take_dump_key(input::InputFrame& hands) {
    const auto is_dump = [](const input::KeyEvent& key) { return key.scancode == input::kKeyP; };
    const bool pressed
        = std::any_of(hands.keys.begin(), hands.keys.end(),
                      [&](const input::KeyEvent& key) { return key.pressed && is_dump(key); });
    hands.keys.erase(std::remove_if(hands.keys.begin(), hands.keys.end(), is_dump),
                     hands.keys.end());
    return pressed;
}

/// F12 pressed this frame.
bool edit_door(const input::InputFrame& hands) {
    return std::any_of(hands.keys.begin(), hands.keys.end(), [](const input::KeyEvent& key) {
        return key.pressed && key.scancode == input::kKeyF12;
    });
}

/// G58: a capture is the LAST frame, so only that frame's pixels are copied out of the GPU. With no
/// `--frames` the player ends the run and any frame may prove to be the last, so (G182, when the
/// window stopped reading every frame back) each one is asked for: that is what `--capture` costs.
void ask_for_the_capture(GamePresenter& presenter, const Options& options, std::uint32_t frame) {
    if (!options.capture.empty() && (options.frames == 0 || frame + 1 == options.frames)) {
        presenter.request_pixels();
    }
}

/// Plays frames from `frame` (the run's own count, shared by every phase) until the count runs out,
/// the window closes, the player quits, or F12 asks for the edit mode.
PhaseEnd play(Game& game, GamePresenter& presenter, const Options& options, std::uint32_t& frame,
              const HandsSource& extra, std::ostream& out, std::ostream& err) {
    // G54: the slow frame log. Off reads no clock: `FrameLap` is inert and the build is not timed.
    // G64: a headless run is read by eye through this log, so it is on there by default too -- a
    // scripted WINDOWED run (--frames N, a capture) stays quiet unless asked, as before. In
    // headless `present` is the offscreen render (record, submit, wait, readback if asked) and
    // there is no swapchain: its resize/acq/show columns are honestly zero, and `present` is NOT a
    // presentation.
    const bool logs_by_default = options.frames == 0 || options.headless;
    const SlowFrameLog slow_log(
        options.slow_frame_ms.value_or(logs_by_default ? kDefaultSlowFrameMs : 0U),
        kLoggedFirstFrames);
    const bool timed = slow_log.enabled();
    game.time_the_build(timed);
    FrameLap clock(timed);
    FrameLap::Clock::time_point previous_start = clock.mark();
    for (; options.frames == 0 || frame < options.frames; ++frame) {
        FrameRecord record{};
        FrameLap::Clock::time_point frame_start{};
        if (timed) {
            frame_start = FrameLap::Clock::now();
            record.since_last_ms
                = std::chrono::duration<double, std::milli>(frame_start - previous_start).count();
            previous_start = frame_start;
        }
        clock.skip();
        input::InputFrame hands{};
        const bool open = presenter.poll(hands, options.autodrive);
        record.poll_ms = clock.lap();
        if (!open) {
            out << "protekt-game: window closed after " << frame << " frames, tick " << game.tick()
                << '\n';
            return PhaseEnd::Done;
        }
        script_hands(options, frame, hands);
        if (extra) {
            extra(frame, hands);
        }
        game.read_fly_clock();
        game.hear_info_keys(hands, out);   // G183: any key closes the panel, so before all of them
        game.take_inspect_key(hands, out); // G118: before every other key reads the frame
        game.take_afterlife(hands);        // G135: a dead seat's eye; the flag off reads nothing
        if (!game.inspecting() && edit_door(hands)) { // no editing under a frozen eye
            if (!options.mapfile.empty()) {
                out << "protekt-game: F12, so leaving the battle for the edit mode at frame "
                    << frame << ", tick " << game.tick() << '\n';
                ++frame;
                return PhaseEnd::Edit;
            }
            out << (options.load.empty()
                        ? "protekt-game: F12 edits a map file, and this battle is on none "
                          "(start it with --mapfile FILE)\n"
                        : "protekt-game: F12 edits a map file, and this battle was loaded from a "
                          "dump, which carries its own\n");
        }
        clock.skip();
        if (take_dump_key(hands)) {
            game.dump(frame + 1, out, err); // the instant he saw: before this frame steps anything
            record.dump_ms = clock.lap();
        }
        game.take_pause_key(hands);
        const game::Extent extent = presenter.follow(hands);
        if (input::calibration_toggled(hands)) {
            game.toggle_calibration();
        }
        if (input::world_map_toggled(hands)) {
            game.toggle_world_map();
        }
        if (input::quit_requested(hands)) {
            out << "protekt-game: Ctrl+Q, so quitting at frame " << frame << ", tick "
                << game.tick() << '\n';
            return PhaseEnd::Done;
        }
        clock.skip();
        game::SceneOptions scene_options = game.command(hands, extent, out, err);
        game.record_hands(hands, frame + 1);
        record.command_ms = clock.lap();
        game.advance(scene_options, err);
        record.step_ms = clock.lap();
        game.announce(out);
        clock.skip();
        const game::Scene scene = game.scene(scene_options, out);
        record.prep_ms = clock.lap();
        ask_for_the_capture(presenter, options, frame);
        const bool drawn = presenter.present(scene, options.seed, game.tick());
        record.present_ms = clock.lap();
        if (timed) {
            record.frame = frame;
            record.tick = game.tick();
            record.total_ms
                = std::chrono::duration<double, std::milli>(clock.mark() - frame_start).count();
            record.build = game.build_timings();
            record.prep_ms = std::max(0.0, record.prep_ms - record.build.total_ms);
            record.render = presenter.last_stats().times;
            record.tiles_built = static_cast<std::uint32_t>(game.bake_report().tiles_built);
            record.overlay_changes = static_cast<std::uint32_t>(game.bake_report().overlay_changes);
            slow_log.note(record, err);
        }
        if (!drawn) {
            err << "protekt-game: frame " << frame << " could not be rendered\n";
            return PhaseEnd::Failed;
        }
    }
    return PhaseEnd::Done;
}

/// G73: an eye in words, the one format the battle's leaving and the editor's start both print.
std::string describe_eye(const game::Camera& eye) {
    std::ostringstream text;
    text << std::fixed << std::setprecision(3) << "x " << eye.x << " y " << eye.y << " z " << eye.z
         << " yaw " << eye.yaw << " pitch " << eye.pitch;
    return text.str();
}

/// A scripted edit-mode frame's length: the sim's tick, so a capture flies the same way every run.
constexpr float kScriptedEditSeconds = 1.0F / static_cast<float>(sim::kTicksPerSecond);
/// The longest wall-clock frame the free camera flies by, so a stall does not throw it off the map.
constexpr float kLongestEditSeconds = 0.1F;

/// THE WATCH's loop (G98): frames from `frame` until the count runs out, the window closes, or he
/// quits (Escape, Ctrl+Q). The hands reach the camera and nothing else. A windowed watch whose war
/// is decided FREEZES the sim and stays open, the camera free, until he quits; a scripted one
/// (`--frames N`) ends on the frame the war is decided, having drawn it.
constexpr sim::Tick kWatchReportTicks = 900; ///< one progress line per 30 s of battle

PhaseEnd watch_play(Watcher& watcher, GamePresenter& presenter, const Options& options,
                    const DumpSource& map, const DumpSource& scenario, std::uint32_t& frame,
                    std::ostream& out, std::ostream& err) {
    using Clock = std::chrono::steady_clock;
    TimeAccumulator play_clock(std::chrono::nanoseconds{1'000'000'000LL / 30},
                               std::chrono::nanoseconds{250'000'000LL},
                               TimeAccumulator::Clock::now());
    Clock::time_point last = Clock::now();
    out << "protekt-game: watch: both sides run their script, nobody is commanded, nobody is "
           "hidden "
           "from you; the camera starts at "
        << describe_eye(watcher.camera()) << '\n';
    out << "protekt-game: " << watcher.status_line() << '\n';
    if (watcher.tick() != 0) { // G176: a loaded one: what its managers had come to
        for (const std::string& line : watcher.standing()) {
            out << "protekt-game: " << line << '\n';
        }
    }
    watcher.say_refusals(&out);
    sim::Tick next_report = ((watcher.tick() / kWatchReportTicks) + 1) * kWatchReportTicks;
    bool said_over = false;
    const auto say_objectives = [&watcher, &out] { // G189: both sides'
        for (std::size_t i = 0; i < watcher.world().objectives().size(); ++i) {
            const bool decided = watcher.world().decided_by() == std::optional{i};
            if (watcher.world().objectives().at(i).mission || decided) {
                out << "protekt-game: " << objective_line(watcher.world(), i, false) << '\n';
            }
        }
    };
    for (; options.frames == 0 || frame < options.frames; ++frame) {
        input::InputFrame hands{};
        if (!presenter.poll(hands, options.autodrive)) {
            out << "protekt-game: window closed after " << frame << " frames, tick "
                << watcher.tick() << '\n';
            return PhaseEnd::Done;
        }
        script_hands(options, frame, hands);
        const game::Extent extent = presenter.follow(hands);
        float seconds = kScriptedEditSeconds;
        if (options.frames == 0) {
            const Clock::time_point now = Clock::now();
            seconds
                = std::min(std::chrono::duration<float>(now - last).count(), kLongestEditSeconds);
            last = now;
        }
        if (take_dump_key(hands)) { // G176: before this frame steps anything, as in a battle
            DumpContext context = watcher.dump_context();
            context.frame = frame + 1;
            context.map = map;
            context.scenario = scenario;
            context.layout = options.layout;
            for (std::size_t people = 0; people < kPeoples.size(); ++people) {
                if (has_manager(options, people)) {
                    context.managed = &options.managed;
                }
            }
            save_dump(watcher.world(), context, options.dump_dir, out, err);
        }
        if (!watcher.frame(hands, extent, seconds)) {
            out << "protekt-game: quitting the watch at frame " << frame << ", tick "
                << watcher.tick() << '\n';
            return PhaseEnd::Done;
        }
        watcher.advance(options.frames == 0 ? play_clock.steps_at(TimeAccumulator::Clock::now())
                                            : options.ticks_per_frame);
        while (watcher.tick() >= next_report) {
            out << "protekt-game: " << watcher.status_line() << '\n';
            say_objectives();
            next_report += kWatchReportTicks;
        }
        if (watcher.over() && !said_over) {
            said_over = true;
            out << "protekt-game: " << watcher.status_line() << '\n';
            say_objectives();
            out << "protekt-game: watch: " << watcher.conclusion() << ", hash "
                << watcher.state_hash() << '\n';
        }
        const bool last_frame = watcher.over() && options.frames != 0;
        ask_for_the_capture(presenter, options, frame);
        if (last_frame && !options.capture.empty()) {
            presenter.request_pixels();
        }
        if (!presenter.present(watcher.scene(), options.seed, watcher.tick())) {
            err << "protekt-game: frame " << frame << " could not be rendered\n";
            return PhaseEnd::Failed;
        }
        if (last_frame) {
            ++frame;
            return PhaseEnd::Done;
        }
    }
    return PhaseEnd::Done;
}

/// THE EDIT MODE's loop (G21): frames from `frame` until the count runs out, the window closes, the
/// editor asks to quit, or asks for a battle: F12 saved, or Escape dropped the edits. Nothing here
/// steps a sim.
PhaseEnd edit(MapEditor& editor, GamePresenter& presenter, const Options& options,
              std::uint32_t& frame, std::ostream& out, std::ostream& err) {
    using Clock = std::chrono::steady_clock;
    Clock::time_point last = Clock::now();
    std::string said;
    out << "protekt-game: edit mode on " << options.mapfile << " -- no battle, nothing simulated\n";
    out << "protekt-game: edit mode starts at " << describe_eye(editor.camera()) << '\n';
    for (; options.frames == 0 || frame < options.frames; ++frame) {
        input::InputFrame hands{};
        if (!presenter.poll(hands, options.autodrive)) {
            out << "protekt-game: window closed after " << frame << " frames, in the edit mode"
                << (editor.unsaved() ? ", edits unsaved" : "") << '\n';
            return PhaseEnd::Done;
        }
        script_hands(options, frame, hands);
        const game::Extent extent = presenter.follow(hands);
        float seconds = kScriptedEditSeconds;
        if (options.frames == 0) {
            const Clock::time_point now = Clock::now();
            seconds
                = std::min(std::chrono::duration<float>(now - last).count(), kLongestEditSeconds);
            last = now;
        }
        const EditRequest request = editor.frame(hands, extent, seconds);
        if (editor.message() != said) {
            said = std::string(editor.message());
            if (!said.empty()) {
                out << "protekt-game: edit: " << said << '\n';
            }
        }
        if (request == EditRequest::Quit) {
            out << "protekt-game: Ctrl+Q, so quitting the edit mode at frame " << frame << '\n';
            return PhaseEnd::Done;
        }
        if (request == EditRequest::Play) {
            out << "protekt-game: F12, so playing " << options.mapfile << " as saved, from frame "
                << frame << '\n';
            ++frame;
            return PhaseEnd::Play;
        }
        if (request == EditRequest::DiscardAndPlay) {
            out << "protekt-game: Escape, so "
                << (editor.unsaved() ? "the edits are discarded, " : "") << "playing "
                << options.mapfile << " as it is on disk, from frame " << frame << '\n';
            ++frame;
            return PhaseEnd::Play;
        }
        ask_for_the_capture(presenter, options, frame);
        if (!presenter.present(editor.scene(), options.seed, 0)) {
            err << "protekt-game: frame " << frame << " could not be rendered\n";
            return PhaseEnd::Failed;
        }
    }
    return PhaseEnd::Done;
}

/// Reads the `--mapfile` map, refusing it the way the command line always has: the file and the
/// line. Empty `error` when it read.
/// G23: `text` is the file's bytes exactly as read, which the battle is built from and a dump
/// carries -- read ONCE, so a file changed in between cannot be one thing in the battle and
/// another in the dump.
MapParse read_map(const Options& options, std::string& error, std::string& text) {
    text.clear();
    MapParse parsed
        = read_file(options.mapfile, text) ? parse_map(text) : load_map_file(options.mapfile);
    if (!parsed.ok) {
        error = "protekt-game: "
                + (options.mission.empty() ? "--mapfile " : "--scenario " + options.mission + ": ")
                + options.mapfile + ": " + parsed.error + "\n";
    }
    return parsed;
}

/// G161: when `--scenario` names a DIRECTORY, finds its map and its plan and makes them what
/// `--mapfile` and `--scenario` name, so from here on it IS the battle of those two files. A file
/// is left alone. False, the reason on `err`, when the directory cannot be played. `found` is what
/// to say of it once both files have read: a refused start says nothing on `out`.
bool open_mission(Options& options, std::string& found, std::ostream& err) {
    std::error_code ignored;
    if (options.scenario.empty() || !std::filesystem::is_directory(options.scenario, ignored)) {
        return true;
    }
    options.mission = std::exchange(options.scenario, std::string{});
    if (!options.mapfile.empty()) {
        err << "protekt-game: --scenario " << options.mission
            << " takes no --mapfile: a mission directory carries its own ground, map.map\n";
        return false;
    }
    const Mission mission = find_mission(options.mission);
    if (!mission.error.empty()) {
        err << "protekt-game: --scenario " << options.mission << ": " << mission.error << '\n';
        return false;
    }
    options.thresholds = mission.thresholds;
    options.managed = mission.managed;
    options.objectives = mission.objectives;
    std::string managers;
    for (std::size_t people = 0; people < kPeoples.size(); ++people) {
        const std::string table = "[doctrine." + std::string(kPeoples.at(people)) + "]";
        if (has_manager(options, people)) {
            if (options.watch_script) {
                err << "protekt-game: --watch-script beside " << table << " of " << options.mission
                    << "/mission.toml is two hands on one plan: that side's manager swaps it\n";
                return false;
            }
            managers += "; " + table + " manages its side";
        } else if (options.managed.doctrines.at(people).has_value()) {
            managers += "; " + table + " is not used: you drive that side";
        }
    }
    options.mapfile = mission.map;
    options.scenario = mission.plan;
    found = "protekt-game: mission " + options.mission + ": the ground is " + mission.map
            + ", the plan is " + mission.plan + "\n";
    if (!options.objectives.empty()) { // G189
        managers += "; its [objectives] decide the war before the built-in rule does";
    }
    if (mission.has_settings) {
        found += managers.empty()
                     ? "protekt-game: mission.toml reads: its [thresholds] are the situation "
                       "report's, and nothing else in it is applied yet: the light is the map's\n"
                     : "protekt-game: mission.toml reads: its [thresholds] are applied" + managers
                           + "; the light is the map's\n";
    }
    return true;
}

/// G189: a refusal of the mission's own `mission.toml`, as a line for `err`.
std::string mission_refusal(const Options& options, const std::string& why) {
    return "protekt-game: --scenario " + options.mission + ": "
           + (std::filesystem::path(options.mission) / "mission.toml").string() + ": " + why + "\n";
}

/// The flags a `--watch` does not take, each with why, and whether it was given.
std::array<std::pair<bool, std::string_view>, 5> not_in_a_watch(const Options& options) {
    return {{{options.edit, "--edit"},
             {options.afterlife, "--afterlife (nobody is driven in a watch, so no seat can die)"},
             {options.inspect, "--inspect (a watch already sees every unit, with no fog for you)"},
             {options.alien, "--alien (nobody is driven in a watch: [script.human] is the player "
                             "side's, [script.alien] the enemy's)"},
             {!options.script_trace.empty(), "--script-trace"}}};
}

/// G149: the flag given beside `--load` that says what the dump says already, or empty.
std::string_view load_conflict(const Options& options) {
    const std::array<std::pair<bool, std::string_view>, 10> carried
        = {{{options.seed_given, "--seed"},
            {!options.mapfile.empty(), "--mapfile"},
            {!options.scenario.empty(), "--scenario"},
            {!options.layout.empty(), "--layout"},
            {options.alien, "--alien"},
            {options.fog, "--fog"},
            {options.no_fog, "--no-fog"},
            {options.edit, "--edit"},
            {options.watch, "--watch"},
            {options.watch_script, "--watch-script"}}};
    const auto* const given
        = std::find_if(carried.begin(), carried.end(), [](const auto& flag) { return flag.first; });
    return given == carried.end() ? std::string_view{} : given->second;
}

/// G149: reads the `--load` dump into `options` (its seed, side and layout are the battle's) and
/// returns it; nothing, the reason on `err`, when it cannot be.
std::optional<Dump> read_save(Options& options, std::ostream& err) {
    if (const std::string_view flag = load_conflict(options); !flag.empty()) {
        err << "protekt-game: --load takes no " << flag
            << ": the dump carries its own map, scenario, seed, side and fog\n";
        return std::nullopt;
    }
    std::string text;
    if (!read_file(options.load, text)) {
        err << "protekt-game: --load " << options.load << ": cannot read '" << options.load
            << "'\n";
        return std::nullopt;
    }
    std::string reason;
    std::optional<Dump> dump = parse_dump(text, &reason);
    if (!dump.has_value()) {
        err << "protekt-game: --load " << options.load << ": " << reason << '\n';
        return std::nullopt;
    }
    options.seed = dump->seed;
    options.seed_given = true;
    options.alien = dump->alien;
    options.layout = dump->layout;
    if (dump->watch) { // G176: a watch goes on as a watch
        for (const auto& [given, flag] : not_in_a_watch(options)) {
            if (given) {
                err << "protekt-game: --load " << options.load
                    << " is a watch's dump, and --watch takes no " << flag << '\n';
                return std::nullopt;
            }
        }
        options.watch = true;
    }
    options.managed = dump->managed;
    options.thresholds = dump->managed.thresholds; // the defaults when it has no doctrine
    return dump;
}

/// What is settled by the devices, or by what this binary was BUILT with, before any file is read:
/// `--gpu check` and `--gpu list`, and (G193) the refusal of what a build with no renderer or no
/// window has not got. The exit code, or nothing when there is a game to run.
std::optional<int> answer_from_the_build(const Options& options, std::ostream& out,
                                         std::ostream& err) {
#ifdef PROTEKT_HAVE_VULKAN
    if (options.gpu_check) {
        return render::check_gpu("protekt-game", options.gpu, out, err);
    }
    // G72: `--gpu list` needs no window and no surface -- it is for the machine where they fail.
    if (options.gpu == "list") {
        return render::list_gpus("protekt-game", "", out, err);
    }
#ifndef PROTEKT_HAVE_WINDOW
    if (!options.headless) {
        err << "protekt-game: this build has no window (it was configured without SDL3); run it "
               "with --headless --frames N\n";
        return 4;
    }
#endif
#else
    (void)out;
    constexpr std::string_view kNoRenderer
        = "protekt-game: this build has no renderer (it was configured without Vulkan)";
    if (options.gpu_check || !options.gpu.empty()) {
        err << kNoRenderer << ", so --gpu has no device to name\n";
        return 4;
    }
    if (!options.headless) {
        err << kNoRenderer << " and no window; run it with --headless --frames N\n";
        return 4;
    }
    if (!options.capture.empty()) {
        err << kNoRenderer << ", so --capture has no frame to write\n";
        return 4;
    }
#endif
    return std::nullopt;
}

} // namespace

int run_game_cli(std::span<const std::string_view> args, std::ostream& out, std::ostream& err) {
    return run_game_cli(args, out, err, HandsSource{});
}

int run_game_cli(std::span<const std::string_view> args, std::ostream& out, std::ostream& err,
                 const HandsSource& extra) {
    Options options;
    if (const int code = parse_args(args, options, err); code != 0) {
        return code;
    }
    if (options.help) {
        print_help(out, kGameHelp);
        out << "\nKeys on what you see (README.md has them all):\n" << look_keys_help("  ");
        // G124: THE STANCE TABLE, from the one table the parser reads (`sim::kPostures`).
        out << "\nStances (a --scenario file's `stance` key, in [human] / [alien] or a group; "
               "a group's\noutranks its side's; none anywhere is its kind's own:\na service pod "
               "bolts, the other unarmed vehicles withdraw, the rest stand):\n"
            << stance_help("  ");
        return 0;
    }
    if (options.list_times) { // G192: each line but the last is an argument to paste
        out << time_names("--time-of-day ", "\n") << "\n--day-length " << kMinDayLengthMinutes
            << ".." << game::kMaxDayLengthMinutes << '\n';
        return 0;
    }
    if (const std::optional<int> code = answer_from_the_build(options, out, err);
        code.has_value()) {
        return *code;
    }

    // G149: a loaded dump is every file the battle needs; from here `dump` stands for them.
    std::optional<Dump> dump;
    if (!options.load.empty()) {
        dump = read_save(options, err);
        if (!dump.has_value()) {
            return 2;
        }
    }

    std::string mission_found;
    if (!open_mission(options, mission_found, err)) {
        return 2;
    }

    // A named scenario that cannot be read or parsed refuses to start, before any window opens: a
    // bad data file must never quietly play a different game.
    sim::ScenarioData base_data = sim::default_data();
    DumpSource scenario_source = dump.has_value() ? dump->scenario : DumpSource{};
    if (options.watch_script && options.scenario.empty()) {
        err << "protekt-game: --watch-script watches the --scenario file, and none was given\n";
        return 2;
    }
    if (!options.scenario.empty()) {
        // Read once, as the map is (`read_map`): the bytes played are the bytes a dump carries.
        std::string text;
        ScenarioParse parsed = read_file(options.scenario, text)
                                   ? load_scenario_data(text)
                                   : load_scenario_file(options.scenario);
        scenario_source = DumpSource{
            std::filesystem::absolute(options.scenario).lexically_normal().string(), text};
        if (!parsed.ok) {
            err << "protekt-game: --scenario " << options.scenario << ": " << parsed.error << "\n";
            return 2;
        }
        base_data = std::move(parsed.data);
        if (const std::string refusal
            = objectives_refusal(options.objectives, base_data, options.managed);
            !refusal.empty()) {
            err << mission_refusal(options, refusal);
            return 2;
        }
    }
    // G98: A WATCH IS TWO SCRIPTS. Refused before any window, naming what is missing: a watch with
    // one side scripted is a game, and a file with no script has nobody to watch.
    if (options.watch && !dump.has_value()) { // (a loaded watch passed when it was new)
        if (options.scenario.empty()) {
            err << "protekt-game: --watch plays the two scripts of a --scenario file, and none was "
                   "given\n";
            return 2;
        }
        if (const std::string refusal = sim::watch_refusal(base_data); !refusal.empty()) {
            err << "protekt-game: --scenario " << options.scenario << ": " << refusal << "\n";
            return 2;
        }
        for (const auto& [given, name] : not_in_a_watch(options)) {
            if (given) {
                err << "protekt-game: --watch takes no " << name
                    << ": a watch has no one to drive and two commanders to report on\n";
                return 2;
            }
        }
    }
    // The edit mode edits a FILE and saves to it, so it needs one; there is no new-map verb here
    // (`protekt-map gen` makes one).
    if (options.edit && options.mapfile.empty()) {
        err << "protekt-game: --edit needs --mapfile FILE: the map it edits, and where it saves\n";
        return 2;
    }

    // A named map is read the same way, and refused the same way: the file and the line, before any
    // window opens. A file that is not there says "cannot read" and no line, because it has none.
    // The map becomes the world when a battle (or the edit mode) is built on it, and stops being it
    // when that phase ends (`world::ScopedGround`, `MapEditor`), so a map never leaks into the next
    // game.
    std::optional<MapParse> map;
    std::string map_text; // the bytes the current battle's map was read from (G23)
    // Where the map is said to be from: `--mapfile`, or the file the loaded battle was played on
    // (which is never opened: its bytes are the dump's).
    const std::string map_name = dump.has_value() ? dump->map.path : options.mapfile;
    if (!map_name.empty()) {
        std::string error;
        if (dump.has_value()) {
            map_text = dump->map.text;
        }
        MapParse parsed
            = dump.has_value() ? parse_map(map_text) : read_map(options, error, map_text);
        if (!parsed.ok && error.empty()) {
            error = "protekt-game: --load " + options.load
                    + ": the dump's map does not read: " + parsed.error + "\n";
        }
        if (!error.empty()) {
            err << error;
            return 2;
        }
        options.climate = parsed.map.climate;
        // The command line overrides the file for LOOKING; the file's own value is what is kept.
        options.time_of_day = options.time_of_day_override.value_or(parsed.map.time_of_day);
        options.day_length_minutes = parsed.map.day_length_minutes;
        if (!options.seed_given) {
            options.seed = parsed.map.seed;
        }
        map = std::move(parsed);
    }
    out << mission_found;

    // G66: `--day-length` is the rate, over the map's own (or none, with no map); the starting
    // point is the time of day above. Look only: the sim never reads either.
    if (options.day_length_override.has_value()) {
        options.day_length_minutes = *options.day_length_override;
    }

    // Checked once, before the first frame, rather than at parse time so that a SPECIFIC request
    // error -- a device name that does not exist -- is still the error a caller sees first.
    // Order-independent: `--headless` and `--fullscreen` contradict each other whichever comes
    // first, so the refusal cannot live in the parse branch where only one order reaches it.
    bool shape_checked = false;
    const auto shape_refusal = [&]() -> int {
        if (shape_checked) {
            return 0;
        }
        shape_checked = true;
        if (options.headless && options.fullscreen) {
            err << "protekt-game: --fullscreen needs a window; --headless has none\n";
            return 2;
        }
        if (options.frames == 0 && !extra) { // (G150: hands from outside can quit a windowless run)
#ifdef PROTEKT_HAVE_WINDOW
            if (options.headless) {
                err << "protekt-game: --headless needs --frames N (there is no window to close)\n";
                return 2;
            }
#else
            err << "protekt-game: --frames N is required: this build has no window\n";
            return 2;
#endif
        }
        return 0;
    };

    // G149: THE LOAD, before any window: a long battle takes most of a minute to replay, and a
    // window nobody pumps is a hung one. The terminal says how far it has come.
    std::optional<LoadedBattle> loaded;
    if (dump.has_value()) {
        if (const int code = shape_refusal(); code != 0) {
            return code; // not after a minute's replay
        }
        out << "protekt-game: loading " << options.load << ": replaying "
            << dump->commands.commands.size() << " commands over " << dump->tick << " ticks\n"
            << std::flush;
        loaded.emplace(load_battle(*dump, out));
        if (!loaded->ok) {
            err << "protekt-game: --load " << options.load << ": " << loaded->error << '\n';
            return 2;
        }
        for (const std::string& warning : loaded->warnings) {
            err << "protekt-game: WARNING: " << warning << '\n' << std::flush;
        }
    }

    PresenterOptions presenter_options;
    presenter_options.extent = game::Extent{options.width, options.height};
    presenter_options.gpu = options.gpu;
    presenter_options.headless = options.headless;
    presenter_options.fullscreen = options.fullscreen;
    presenter_options.fxaa = options.fxaa;
    // G58: no pixels are copied out of the GPU unless asked for. A capture asks on its last frame
    // (`ask_for_the_capture`), not on every one.
    const std::unique_ptr<GamePresenter> presenter
        = GamePresenter::create(presenter_options, out, err);
    if (presenter == nullptr) {
        return 4;
    }

    // Sound is the window's: a headless run has no speakers to be wrong about, and a machine with
    // no device must still play. ONE line says so, because a silent game with no explanation looks
    // like a bug.
    std::unique_ptr<AudioOut> audio_out;
    if (presenter->windowed() && !options.no_sound) {
        std::string audio_error;
        audio_out = AudioOut::open(audio_error);
        if (audio_out == nullptr) {
            out << "protekt-game: " << audio_error << "; the game runs silent\n";
        }
    }
    std::optional<AudioOutSink> audio_sink;
    if (audio_out != nullptr) {
        audio::prepare_sounds(); // every sound made now, not on the first shot of the battle
        audio_sink.emplace(*audio_out, &err);
    }

    // ONE BATTLE: the map's ground installed for exactly as long as it is played, and the battle
    // built on it from scratch -- so a battle after the edit mode is the file as it was saved.
    std::optional<game::Camera> eye_to_edit; // G73: the battle's eye as F12 left it
    std::string capture_note;                // what the capture line says about the frame it wrote
    sim::Bases battle_bases{};               // G93: the bases the battle was built from
    std::string script_live_note;            // G97: which script is live, for the trace
    // Built from tick zero: the checks a new battle's files are put to, and its sim in `built`. The
    // map's ground is installed already. (G149: a loaded battle passed them when it was new.)
    const auto open_battle
        = [&](sim::ScenarioData& scenario_data, std::optional<sim::Sim>& built) -> int {
        // G86/G116: the scenario's `[fog]` (on when it says nothing), then the flag over it.
        scenario_data.sight = options.fog || (scenario_data.sight && !options.no_fog);
        sim::Script scenario_layouts; // G85: the script as written, before a layout is folded in
        if (map.has_value()) {
            scenario_data = map_scenario_data(map->map, std::move(scenario_data));
        }
        // G93: WHERE A RELATIVE POINT BECOMES A TILE -- here, once, with the map's spawns merged in
        // and the map's ground installed, so the bases are the ones the battle is played from. A
        // point that lands off the map is refused by name, before any window, as a bad site is.
        // G97: THE DRIVEN SIDE DECIDES WHICH SCRIPT IS LIVE -- here, once, before anything is
        // built from the data (`sim::choose_script`). G98: a watch has no driven side: BOTH are
        // live, one on each (`sim::choose_watch_scripts`).
        if (options.watch) {
            sim::choose_watch_scripts(scenario_data);
        } else {
            script_live_note = sim::script_live_line(scenario_data, options.alien);
            // G121: `[script]` going live is where "enemy" resolves and a plan that names its own
            // side is refused, before any window.
            if (const std::string refusal = sim::choose_script(scenario_data, options.alien);
                !refusal.empty()) {
                err << "protekt-game: --scenario " << options.scenario << ": " << refusal << "\n";
                return 2;
            }
        }
        battle_bases = sim::base_tiles(options.seed, scenario_data);
        const int map_width = map.has_value() ? map->map.width : sim::kMapTiles;
        const int map_height = map.has_value() ? map->map.height : sim::kMapTiles;
        // G189: the mission's own conditions, on this ground and from these chairs.
        if (const std::string refusal
            = bind_objectives(options.objectives, scenario_data, options.seed, options.alien,
                              map_width, map_height);
            !refusal.empty()) {
            err << mission_refusal(options, refusal);
            return 2;
        }
        // One script's three checks before any window (G80, G85, G93), for the Enemy side's script
        // and, in a watch, the Player side's: `label` says whose when there are two.
        const auto prepare
            = [&](sim::Script& script, sim::Script& layouts, std::string_view label) -> int {
            const std::string whose = label.empty() ? std::string{} : std::string(label) + ": ";
            // G93: WHERE A RELATIVE POINT BECOMES A TILE -- here, once, with the map's spawns
            // merged in and the map's ground installed, so the bases are the ones the battle is
            // played from. A point that lands off the map is refused by name, before any window.
            if (const std::string refusal
                = sim::resolve_points(script, battle_bases, map_width, map_height);
                !refusal.empty()) {
                err << "protekt-game: --scenario " << options.scenario << ": " << whose << refusal
                    << "\n";
                return 2;
            }
            // G80: a script point is checked against the ground the battle is played on, before
            // any window: a typo in a hand-written name must read as the typo it is, not as a bug
            // in the AI.
            if (const std::string refusal
                = sim::check_script(script, options.seed, map_width, map_height);
                !refusal.empty()) {
                err << "protekt-game: --scenario " << options.scenario << ": " << whose << refusal
                    << "\n";
                return 2;
            }
            // G85: the layout the seed picks (or `--layout` forces) is folded into the script, so
            // everything below -- the checks, the commander -- sees ONE script. Refused by name.
            sim::ResolvedScript resolved
                = sim::resolve_layout(script, options.seed, options.layout);
            if (!resolved.error.empty()) {
                err << "protekt-game: --scenario " << options.scenario << ": " << whose
                    << resolved.error << "\n";
                return 2;
            }
            if (!script.layouts.empty()) {
                std::string names;
                for (const sim::ScriptLayout& layout : script.layouts) {
                    names += (names.empty() ? "" : ", ") + layout.name;
                }
                out << "protekt-game: " << whose << "layout " << resolved.script.layout << " (of "
                    << script.layouts.size() << ": " << names << "; "
                    << (options.layout.empty() ? "the seed's pick" : "forced by --layout") << ")\n"
                    << std::flush;
            }
            layouts = std::move(script);
            script = std::move(resolved.script);
            return 0;
        };
        if (const int code
            = prepare(scenario_data.script, scenario_layouts, options.watch ? "enemy side" : "");
            code != 0) {
            return code;
        }
        sim::Script player_layouts; // G98: the Player side's script as written, in a watch
        if (options.watch) {
            if (const int code
                = prepare(scenario_data.player_script, player_layouts, "player side");
                code != 0) {
                return code;
            }
        }
        const sim::Sim& sim
            = built.emplace(sim::Sim::create(sim::skirmish(options.seed, scenario_data)));
        // G109: a neutral pile on a tile nothing can drive to (off a smaller map, a crater, a
        // building's footprint) is refused by name and line, before any window.
        if (const std::string refusal = sim::check_scrap_piles(scenario_data.piles, options.seed,
                                                               sim.units(), map_width, map_height);
            !refusal.empty()) {
            err << "protekt-game: --scenario " << options.scenario << ": " << refusal << "\n";
            return 2;
        }
        // G85: every layout's recycler spot and holds, not only the chosen one's.
        if (const std::string refusal
            = sim::check_layouts(scenario_layouts, options.seed, sim.units(), sim.volumes());
            !refusal.empty()) {
            err << "protekt-game: --scenario " << options.scenario << ": " << refusal << "\n";
            return 2;
        }
        // G82: the deploy site, against what stands on the ground at tick 0 -- refused by name,
        // before any window, as a point on bad ground is.
        if (const std::string refusal
            = sim::check_script_sites(scenario_data.script, options.seed, sim.units());
            !refusal.empty()) {
            err << "protekt-game: --scenario " << options.scenario << ": " << refusal << "\n";
            return 2;
        }
        // G84: a hold's point, against the ground and the bodies the enemy's units must cross:
        // refused by name, before any window.
        if (const std::string refusal = sim::check_script_holds(scenario_data.script, options.seed,
                                                                sim.units(), sim.volumes());
            !refusal.empty()) {
            err << "protekt-game: --scenario " << options.scenario << ": " << refusal << "\n";
            return 2;
        }
        if (options.watch) { // G98: the Player side's script, asked what the Enemy's is asked
            const std::string refusal = [&]() -> std::string {
                if (std::string why = sim::check_layouts(player_layouts, options.seed, sim.units(),
                                                         sim.volumes(), sim::Side::Player);
                    !why.empty()) {
                    return why;
                }
                if (std::string why = sim::check_script_sites(scenario_data.player_script,
                                                              options.seed, sim.units());
                    !why.empty()) {
                    return why;
                }
                return sim::check_script_holds(scenario_data.player_script, options.seed,
                                               sim.units(), sim.volumes(), sim::Side::Player);
            }();
            if (!refusal.empty()) {
                err << "protekt-game: --scenario " << options.scenario
                    << ": player side: " << refusal << "\n";
                return 2;
            }
        }
        return 0;
    };
    const auto battle = [&](std::uint32_t& frame, PhaseEnd& end) -> int {
        std::optional<world::ScopedGround> map_ground_guard;
        if (map.has_value()) {
            map_ground_guard.emplace(map_ground(map->map));
        }
        sim::ScenarioData scenario_data = base_data;
        std::optional<sim::Sim> built;
        if (loaded.has_value()) {
            built = std::move(loaded->sim);
            battle_bases = loaded->bases;
            script_live_note
                = "script: as the loaded battle left it at tick " + std::to_string(built->tick());
        } else if (const int code = open_battle(scenario_data, built); code != 0) {
            return code;
        }
        sim::Sim sim = std::move(*built);
        // G43: say the size of the world, always: nobody should infer it from where a unit stops.
        const int world_width = map.has_value() ? map->map.width : sim::kMapTiles;
        const int world_height = map.has_value() ? map->map.height : sim::kMapTiles;
        out << "protekt-game: world " << world_width << 'x' << world_height << " tiles, "
            << (map.has_value() ? "from map " + map_name
                                : "the seed's own (seed " + std::to_string(options.seed) + ')')
            << (world_width < sim::kMapTiles || world_height < sim::kMapTiles
                    ? "; smaller than the " + std::to_string(sim::kMapTiles) + 'x'
                          + std::to_string(sim::kMapTiles)
                          + " the seed plays, beyond its edge is crater"
                    : std::string{})
            << '\n'
            << std::flush; // flushed: a killed piped run must still have said this
        const sim::UnitId player_id
            = loaded.has_value() ? load_seat(sim, dump->driven) : player_tank(sim, options.alien);
        if (!options.watch && !player_id.valid()) { // a watch drives nothing
            err << "protekt-game: the scenario has no player tank to drive\n";
            return 1;
        }

        // `--log-spawns`: one line per spawned unit, after the world is built and before the first
        // frame, in the same frozen grammar the battle log prints on tick 0, so a scenario file's
        // composition can be read back without asserting on how the battle turns out. Positions
        // print through sim::append_tiles -- the ONE place that formatting rule lives. Nothing here
        // touches the simulation; it only prints what the scenario produced.
        if (options.log_spawns) {
            for (const sim::Unit& unit : sim.units()) {
                std::string line = "tick " + std::to_string(sim.tick()) + " status unit ";
                line += std::to_string(unit.id.value);
                line += ' ';
                line += sim::to_string(unit.kind);
                line += " side ";
                line += sim::to_string(unit.side);
                line += " pos ";
                sim::append_tiles(line, unit.x.raw);
                line += ' ';
                sim::append_tiles(line, unit.y.raw);
                line += " hp ";
                line += std::to_string(unit.hp);
                line += " stance ";
                line += sim::to_string(unit.stance);
                line += '\n';
                out << line;
            }
        }

        for (const auto& [tile_x, tile_y] : options.log_tiles) {
            const world::Tile tile = world::sample(sim.seed(), tile_x, tile_y);
            static constexpr std::array<std::string_view, world::kTerrainCount> kTerrainNames{
                "flat", "rough", "ridge", "crater"};
            out << "tick " << sim.tick() << " tile " << tile_x << ' ' << tile_y << " height "
                << tile.height << " terrain "
                << kTerrainNames.at(static_cast<std::size_t>(tile.terrain)) << " passable "
                << (sim::tile_passable(sim.seed(), tile_x, tile_y) ? 1 : 0) << '\n';
        }
        if (const int code = shape_refusal(); code != 0) {
            return code;
        }

        const DumpSource battle_map
            = map.has_value()
                  ? DumpSource{std::filesystem::absolute(map_name).lexically_normal().string(),
                               map_text}
                  : DumpSource{};
        if (options.watch) {
            WatchSetup setup;
            setup.seed = options.seed;
            setup.width_tiles = world_width;
            setup.height_tiles = world_height;
            setup.climate = options.climate;
            setup.time_of_day = options.time_of_day;
            setup.day_length_minutes = options.day_length_minutes;
            setup.bases = battle_bases;
            setup.thresholds = options.thresholds;
            if (map.has_value()) {
                setup.scenery = scenery_plants(map->map);
            }
            Watcher watcher{std::move(sim), scenario_data.player_script, scenario_data.script,
                            std::move(setup)};
            // A run of N frames at P ticks a frame must total EXACTLY N*P ticks, whatever P is:
            // the end belongs to the battle, not to the pace (G98). `frames == 0` is unbounded.
            watcher.run_to(options.frames == 0
                               ? 0
                               : watcher.tick() + (options.frames * options.ticks_per_frame));
            if (options.watch_script) { // G158: one file, both commanders
                watcher.watch_script(scenario_source.path, scenario_source.text, options.layout,
                                     out, err);
            }
            if (!options.situation_report.empty()) {
                watcher.report_to(options.situation_report, err);
            }
            if (loaded.has_value()) {
                watcher.resume(*loaded, dump->script_versions, out, err);
            } else {
                watcher.manage(options.managed, options.layout, out, err);
            }
            end = watch_play(watcher, *presenter, options, battle_map, scenario_source, frame, out,
                             err);
            capture_note = ", tick " + std::to_string(watcher.tick()) + ", hash "
                           + std::to_string(watcher.state_hash());
            return end == PhaseEnd::Failed ? 1 : 0;
        }
        game::Session session{player_id};
        if (loaded.has_value()) {
            const std::optional<LoadedLook> look = load_look(*dump, player_id);
            if (look.has_value()) {
                session.face(look->heading, look->view_yaw, look->view_pitch);
            }
            const sim::Unit* seat = sim.find(player_id);
            out << "protekt-game: loaded at tick " << sim.tick() << ", driving unit "
                << player_id.value << " ("
                << (seat != nullptr ? sim::to_string(seat->kind) : std::string_view{"gone"})
                << (seat != nullptr && !seat->alive ? ", destroyed" : "") << ')';
            if (player_id != dump->driven) {
                out << ": the save was driving unit " << dump->driven.value
                    << ", which cannot be driven here";
            }
            out << "\nprotekt-game: the function keys are empty in a loaded battle: select a unit, "
                   "then shift and a function key puts it there\n"
                << std::flush;
        }
        Game game{options, std::move(sim), session,
                  AudioPipeline{audio_sink ? &*audio_sink : nullptr}};
        game.set_world_size(world_width, world_height);
        if (map.has_value()) {
            game.set_scenery(scenery_plants(map->map));
        }
        if (loaded.has_value()) {
            game.resume(*loaded, *dump); // before the trace is set on the commander it brings
        }
        if (!options.script_trace.empty()
            && !game.trace_script(options.script_trace, err, script_live_note)) {
            err << "protekt-game: cannot write script trace '" << options.script_trace << "'\n";
            return 3;
        }
        game.tell_objectives(out);
        if (!loaded.has_value()) {
            game.script_enemy(scenario_data.script);
            game.manage(world_width, world_height, battle_bases);
        }
        if (!options.situation_report.empty()) {
            const std::size_t enemy = enemy_people(options);
            game.report_to(options.situation_report, world_width, world_height,
                           SituationRules{options.thresholds.at(enemy), battle_bases.at(enemy)},
                           err);
        }
        if (options.watch_script) {
            game.watch_script(scenario_source.path, scenario_source.text, world_width, world_height,
                              battle_bases);
        }
        game.set_sources(battle_map, scenario_source);
        end = play(game, *presenter, options, frame, extra, out, err);
        if (end == PhaseEnd::Edit) {
            // G73: the edit mode starts where he was, not over the south edge.
            eye_to_edit = game.eye();
            out << "protekt-game: the eye leaves the battle at " << describe_eye(*eye_to_edit)
                << '\n';
        }
        capture_note = ", tick " + std::to_string(game.tick()) + ", hash "
                       + std::to_string(game.state_hash());
        return end == PhaseEnd::Failed ? 1 : 0;
    };

    // THE EDIT MODE (G21): the map as a still world, until it is left. Its ground goes when it
    // does.
    const auto editing = [&](std::uint32_t& frame, PhaseEnd& end) -> int {
        if (const int code = shape_refusal(); code != 0) {
            return code;
        }
        MapEditor editor{*map, options.mapfile, options.seed};
        editor.look_as(options.time_of_day_override);
        if (eye_to_edit.has_value()) {
            editor.start_over(*eye_to_edit); // else: the fresh start's view of the whole map
            eye_to_edit.reset();
        }
        end = edit(editor, *presenter, options, frame, out, err);
        capture_note = ", edit mode";
        return end == PhaseEnd::Failed ? 1 : 0;
    };

    std::uint32_t frame = 0;
    PhaseEnd end = options.edit ? PhaseEnd::Edit : PhaseEnd::Play;
    while (end == PhaseEnd::Edit || end == PhaseEnd::Play) {
        const bool to_edit = end == PhaseEnd::Edit;
        if (frame > 0 && map.has_value()) {
            // Through the door: the file is read again, so what is edited or played next is
            // exactly what is on disk -- the save the editor just made, the map as it was before
            // the edits he discarded, or the map the battle was on.
            std::string error;
            MapParse parsed = read_map(options, error, map_text);
            if (!error.empty()) {
                err << error;
                return 2;
            }
            map = std::move(parsed);
        }
        if (const int code = to_edit ? editing(frame, end) : battle(frame, end); code != 0) {
            return code;
        }
        if (options.frames != 0 && frame >= options.frames) {
            break; // a scripted run's frames are spent, whichever phase spent them
        }
    }

    if (!options.capture.empty()) {
        const game::Extent extent = presenter->extent();
        const std::vector<std::uint8_t> last_frame = presenter->finish();
        if (last_frame.empty()) {
            err << "protekt-game: nothing was rendered, so there is nothing to capture\n";
            return 1;
        }
        if (const int code = write_ppm(options.capture, last_frame, extent); code != 0) {
            err << "protekt-game: could not write " << options.capture << "\n";
            return code;
        }
        out << "protekt-game: wrote " << options.capture << " (" << extent.width << 'x'
            << extent.height << capture_note << ")\n";
    }
    return 0;
}

} // namespace protekt::app
