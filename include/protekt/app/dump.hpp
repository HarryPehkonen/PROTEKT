#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/mission.hpp"
#include "protekt/app/script_reload.hpp"
#include "protekt/sim/replay.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::app {

/// THE DUMP (G23): one key in a battle (`P`), and the whole situation comes out in a file that can
/// be handed over and REPLAYED -- not a description of the moment but the means to make it again,
/// checked by the sim's own state hash.
///
/// What makes two runs the same battle is what `sim::Sim::state_hash` covers, and every piece of it
/// comes from three inputs: the SCENARIO (the map's bytes, the composition file's bytes, the seed),
/// the build of the game, and the COMMAND LOG (`Sim::command_log`, every order accepted, from tick
/// zero, stamped with its tick). The driven unit's keys reach the sim only as orders in that log --
/// the throttle and the steering as a `MoveTo` a tick, a hover's strafe as a `Strafe`, the boost
/// as a `Boost`, the trigger as a `Fire*` -- so the log IS the driver's input as the sim saw it,
/// and a replay of it is the battle. The file therefore carries:
///
///   - the header: the tick, the seed and the state hash at that tick (so a replay is CHECKED, not
///     eyeballed), the frame, the game's version, the build that wrote it (G40: the commit, and
///     clean or how many tracked files were modified), the driven unit, the map's and the
///     composition's paths and the FNV-1a 64 of each one's bytes;
///   - the map's and the composition's bytes, VERBATIM, so the file stands alone: the map on disk
///     may be edited or gone by the time anyone replays it;
///   - THE STATE, every field `state_hash` reads, unit by unit, as text (`describe_state`): what a
///     person reads to see the tank he was turning round, the turret that shot him -- and what a
///     replay compares line by line, so a mismatch names the unit and the field;
///   - THE INPUT, the driver's hands per tick (`InputSample`): the keys held, the trigger, the
///     weapon up, the helm's heading and the view. A record of what he DID, for a reader; the
///     orders it produced are what replays;
///   - THE COMMAND LOG from tick zero, in the replay file's own grammar (`sim::to_text`);
///   - G176, only when a side has a manager: THE MANAGERS, the mission's settings and its states'
///     texts verbatim, and each change as a script version that says its side and its state. The
///     replay needs neither; what is played on after a load does.
///   - G189, only when a mission has objectives: THE OBJECTIVES, as they were bound (the sides, the
///     tiles, the ticks), so the clocks and the verdict replay without the mission's directory.
///
/// The text form, version 1. Line 1 is exactly `# protekt dump v1`; other `#` lines before the
/// first block are comments. Header lines are `<key> <value>`. A block is
/// `begin <name> <bytes>`, a newline, exactly that many bytes, a newline, `end <name>` -- a byte
/// count rather than a terminator, so a map's own text can never end a block early.
inline constexpr std::string_view kDumpHeader = "# protekt dump v1";

/// The latest tick a dump may name: a replay steps every tick up to it, so a hostile file must not
/// ask for four billion. 10,000,000 ticks is over 92 hours of play at 30 a second.
inline constexpr sim::Tick kMaxDumpTick = 10'000'000;

/// The driver's hands, from `tick` on until the next sample (a sample is written only when
/// something in it changes, so a held key is one line, not one per tick).
struct InputSample {
    sim::Tick tick{};
    std::uint32_t frame{}; ///< the game's own frame, 1-based as `--key FRAME` counts them
    sim::UnitId driven{};  ///< whom the hands drive: an X swap changes it
    bool forward{};        ///< W
    bool back{};           ///< S
    bool left{};           ///< A: a tank turns, a hover tank strafes
    bool right{};          ///< D
    bool boost{};          ///< E, held
    bool fire{};           ///< the left button went down this frame: the trigger
    std::uint8_t weapon{}; ///< `game::Weapon`'s value
    /// The helm, in milliradians: the hull's heading, the view's world yaw and its pitch. Whole
    /// numbers so the file is the same bytes on every machine; the orders carry the exact values.
    std::int32_t heading_mrad{};
    std::int32_t view_yaw_mrad{};
    std::int32_t view_pitch_mrad{};
    bool operator==(const InputSample&) const = default;
};

/// The driver's hands over the battle: a sample appended only when it differs from the last in
/// anything but its tick and frame. Recording is a compare and, rarely, a push: measured in
/// `DumpCost.RecordingAFrameCostsNothingMeasurable`.
class InputTrack {
public:
    void record(const InputSample& sample);
    [[nodiscard]] const std::vector<InputSample>& samples() const noexcept { return samples_; }

private:
    std::vector<InputSample> samples_{};
};

/// One input file of the battle: where it was read from (absolute, or empty for none) and its
/// bytes exactly as read.
struct DumpSource {
    std::string path{};
    std::string text{};
};

/// What a dump is made of, besides the sim itself.
struct DumpContext {
    std::uint32_t frame{};
    sim::UnitId driven{};
    bool alien{};
    DumpSource map{};      ///< `--mapfile`; empty path when the battle is on the seed's world
    DumpSource scenario{}; ///< `--scenario`; empty path when the composition is the built-in one
    const InputTrack* input{nullptr};
    /// G85: the layout `--layout` forced, or empty when the seed chose. Written (as `layout`) only
    /// when said, so a battle that forced none writes exactly the dump it wrote before.
    std::string layout{};
    /// G81: the script versions that went live mid-battle (2, 3, ...), or null for none. Written
    /// as the `script-versions` block only when there is one, so a battle that never reloaded
    /// writes exactly the dump it wrote before.
    const std::vector<ScriptVersion>* script_versions{nullptr};
    /// G176: a `--watch`: nobody drives, and both sides are scripted. Written (`watch 1`) only
    /// then.
    bool watch{false};
    /// G176: what the managers run on (the `managers` block), or null when no side has one.
    const ManagedMission* managed{nullptr};
    /// G66: the time on the day's clock when the dump was taken (0..1, `time_of_day.hpp`), so a
    /// dump taken at night says night. A LOOK: the replay never reads it. Negative: not said.
    float day_time{-1.0F};
};

/// THE STATE AS TEXT: one line for the sim's own counters, then a line per unit with every field
/// `state_hash` reads but the driven unit's way on (`Unit::way`, G154: the replay of the commands
/// rebuilds it), and the two it does not read (`Route::no_way_round` and the derived helm), a
/// line per projectile, per piece of scrap, per pool, per terrain volume, and the orders pending
/// for the next tick. A pure function of the sim and its log: the same battle at the same tick
/// writes the same bytes.
[[nodiscard]] std::string describe_state(const sim::Sim& sim);

/// The FNV-1a 64-bit hash of `bytes`: the map's identity in the header.
[[nodiscard]] std::uint64_t fnv1a64(std::string_view bytes) noexcept;

/// The whole dump, as text.
[[nodiscard]] std::string write_dump(const sim::Sim& sim, const DumpContext& context);

/// A dump read back: what a replay needs, and the text blocks a replay compares against.
struct Dump {
    sim::Tick tick{};
    std::uint64_t seed{};
    std::uint64_t hash{};
    std::uint32_t frame{};
    sim::UnitId driven{};
    bool alien{};
    bool watch{}; ///< G176: both sides scripted, nobody driven
    std::string version{};
    /// G66: the day's clock when it was written; negative when the dump does not say (written
    /// before this key existed, or by a writer with no clock). Never replayed or checked.
    float day_time{-1.0F};
    /// G40: the build that WROTE the dump, as `a1b2c3d, clean` (the commit and whether tracked
    /// files were modified). Empty for a dump written before the stamp existed. Not replayed or
    /// checked: it says what the dump is a report about, so a mismatch can be named rather than
    /// guessed.
    std::string build{};
    /// G43: the world's width and height as the dump's header named them; 0 x 0 for a dump
    /// written before the header said (the map's own text still says, when there is one).
    int map_width{};
    int map_height{};
    DumpSource map{};
    DumpSource scenario{};
    std::string layout{}; ///< G85: the forced layout; empty is the seed's pick
    /// G116: the mode the battle played under (`fog 1` / `fog 0`), or empty for a dump written
    /// before the line existed.
    std::optional<bool> fog{};
    std::string state{};  ///< the `state` block, verbatim
    std::string input{};  ///< the `input` block, verbatim: for a reader, not replayed
    sim::Replay commands; ///< the `commands` block, parsed
    /// G81: the `script-versions` block, parsed; empty for a dump written before it existed or for
    /// a battle that never reloaded. Ticks are non-decreasing.
    std::vector<ScriptVersion> script_versions{};
    /// G189: the `objectives` block: the mission's own conditions; empty when it had none.
    std::vector<sim::Objective> objectives{};
    ManagedMission managed{}; ///< G176: the `managers` block, read; with no doctrine when none
};

/// Reads a dump. Returns nothing, and fills `error` with a one-line reason, on anything it does not
/// understand -- a wrong header, a missing key, a tick past `kMaxDumpTick`, a block whose byte
/// count runs past the end, a map or composition whose bytes do not hash to the header's value, a
/// managers block that is no mission's or script versions that are not its own sides' (G176), a
/// command log that is not a replay or names another seed. NEVER throws and never reads out of
/// bounds: it is a fuzz entry point (`fuzz/dump_entry.cpp`).
[[nodiscard]] std::optional<Dump> parse_dump(std::string_view text, std::string* error = nullptr);

/// A replay of a dump: the battle rebuilt from its own map and composition, its command log fed
/// in at the ticks it was taken, stepped to the dump's tick, and the orders the dump held pending
/// enqueued -- so `hash` is comparable with `Dump::hash` and `state` with `Dump::state`.
struct DumpReplay {
    bool ok{false};
    std::string error{};
    sim::Tick tick{};
    std::uint64_t hash{};
    std::string state{};
};

/// G149: somebody at the replay's side. Each is called with the map's ground installed, and all but
/// the last only read, so a watched replay is the replay. Empty members are not called.
struct ReplayWatch {
    /// The battle built, before its first command: with the composition it was built from.
    std::function<void(const sim::ScenarioData&, const sim::Sim&)> opened{};
    std::function<void(const sim::Sim&)> before_step{}; ///< its tick's commands enqueued
    std::function<void(const sim::Sim&)> after_step{};
    /// At the dump's tick, the hash and the state already read: the battle may be moved out.
    std::function<void(sim::Sim&)> finished{};
};

/// Replays `dump`. Installs the map's ground for as long as it runs (`world::ScopedGround`), as the
/// game does for a battle on a map, and takes it away again. Refuses a dump whose map or
/// composition does not read, or whose log runs past its tick.
///
/// THE TRACE (G30): with a `trace` sink the replay is watched -- after each tick from `from`, the
/// sink gets `only`'s `UnitTick` (every unit's when `only` is invalid). A dump replays from tick
/// zero, so this is the whole history that led to the moment the key was pressed, not a snapshot.
/// The battle is the same with or without: the trace reads, and `hash`/`state` say so.
[[nodiscard]] DumpReplay replay_dump(const Dump& dump, const sim::TraceSink& trace = {},
                                     sim::UnitId only = {}, sim::Tick from = 0,
                                     sim::Tick extra_ticks = 0, const ReplayWatch& watch = {});

/// G81: THE ENEMY RE-DERIVED. Rebuilds the battle as `replay_dump` does, but feeds in only the
/// commands given to units that are NOT the enemy's; the enemy's orders come from a
/// `ScriptedCommander` bound to the dump's scenario, thinking at the top of every tick, with each
/// recorded script version applied at its recorded tick -- no model, no file, no clock. G176: of a
/// watch BOTH sides are, and the log feeds in nothing; a manager is run beside its commander and a
/// change that is not the recorded one is refused, naming its tick. The hash
/// equals `Dump::hash` for a battle whose enemy thought on every tick (a scripted run); a battle
/// played at several ticks a frame lets the live commander skip ticks, and only the command log
/// (`replay_dump`) is exact for it. Refuses a version that does not apply, naming its tick.
[[nodiscard]] DumpReplay rederive_dump(const Dump& dump);

/// `extra_ticks` (G37) runs the battle on past the dump's tick, with nobody commanding: what a
/// test asks of a moment the dump froze ("does the turret fire next?"). The state and the hash
/// are then the later ones, not the dump's.

/// The first line at which two state texts differ, as "line N: <a> | <b>"; empty when they are the
/// same. What a failed replay prints, so a mismatch names the unit and the field.
[[nodiscard]] std::string first_difference(std::string_view expected, std::string_view actual);

/// The path the next dump goes to in `dir`: `protekt-dump-seed<S>-tick<T>.txt`, or with `-2`,
/// `-3`... before the extension when that is taken -- a dump never overwrites one already handed
/// over. No clock in the name, so a scripted run names its dump the same way every time.
[[nodiscard]] std::filesystem::path next_dump_path(const std::filesystem::path& dir,
                                                   std::uint64_t seed, sim::Tick tick);

/// Reads a whole file into `text`; false when it cannot be read.
[[nodiscard]] bool read_file(const std::filesystem::path& path, std::string& text);

} // namespace protekt::app
