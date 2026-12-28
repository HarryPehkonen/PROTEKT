#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/ai/scripted.hpp"
#include "protekt/sim/commander.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::app {

/// G81: THE SCRIPT CAN CHANGE MID-BATTLE, and the change is a recorded INPUT, like a typed order.
///
/// An LLM (or a hand, or a text editor) writes a scenario file; nothing model-shaped runs inside
/// the simulation. The sim reads no file at all: the GAME, between two ticks, notices a newer
/// file, and hands its text to the enemy commander. What makes the battle replayable is that
/// (1) every order the commander gives is in the command log, so a replay needs no script, and
/// (2) the TEXT of every script version and the tick it went live are in the dump, so a
/// commander can be re-run from the dump alone (`rederive_dump`) and give the same orders.
///
/// A version's tick is the tick whose `think` it governs: it is applied before that think.
/// Version 1 is the scenario the battle opened with (the dump's `scenario-text`); the ones here
/// are 2, 3, ... in the order they went live.
///
/// G176: one a side's MANAGER swapped in is that side's alone, and says which people's it is and
/// what state it is; a file's (`--watch-script`) says neither.
struct ScriptVersion {
    sim::Tick tick{};
    std::string text{};
    std::optional<std::size_t> people{}; ///< 0 human, 1 alien
    std::string state{};
    bool operator==(const ScriptVersion&) const = default;
};

/// How often the file is looked at, in ticks: once a second of game time at 30 ticks a second.
inline constexpr sim::Tick kScriptPollTicks = 30;

/// The result of offering a script's text to the commander.
struct ScriptApply {
    bool ok{false};
    std::string error{}; ///< the parser's own message ("line N: ..."), or the commander's
    int unfilled{0};     ///< units new waves asked for that no held unit could fill
};

/// Reads `text` as a scenario -- or, G174, when it has no group table, as a PLAN (`load_plan_data`)
/// -- and gives its script to `commander`, the reload rules of `ScriptedCommander::reload`. The
/// points are checked against the ground of `seed` and a world `width` x `height` tiles. G85: a
/// script with layouts is folded the way a battle's opening was
/// (`resolve_layout`, `layout` being the forced name or empty for the seed's pick). G93: a point
/// written relative to a base (`[script.points.of.alien]`) is resolved against `bases`, the
/// battle's own (`sim::base_tiles`); with none given, such a point is refused by name. On any
/// refusal the commander is untouched. G97: `playing_alien` picks the live section of a file with
/// `[script.alien]` / `[script.human]` (`sim::choose_script`). Pure: no file, no clock.
[[nodiscard]] ScriptApply apply_script_version(std::string_view text,
                                               ai::ScriptedCommander& commander,
                                               const sim::Observation& now, std::uint64_t seed,
                                               int width, int height, std::string_view layout = {},
                                               const sim::Bases* bases = nullptr,
                                               bool playing_alien = false);

/// G158: THE SAME FOR A `--watch`, WHERE BOTH SIDES ARE SCRIPTED: `[script.human]` goes to `player`
/// and `[script.alien]` to `enemy` (`sim::choose_watch_scripts`), each on its own side's
/// observation of one tick. ALL OR NOTHING: the file must still be one a watch could open on
/// (`sim::watch_refusal`), both scripts pass every check, and both reloads are rehearsed on copies
/// before either commander is touched; on any refusal BOTH are as they were. `unfilled` is the two
/// sides' together.
[[nodiscard]] ScriptApply
apply_watched_scripts(std::string_view text, ai::ScriptedCommander& player,
                      const sim::Observation& player_now, ai::ScriptedCommander& enemy,
                      const sim::Observation& enemy_now, std::uint64_t seed, int width, int height,
                      std::string_view layout, const sim::Bases& bases);

/// Watches ONE file for a newer script. THE COST: one `last_write_time` and one `file_size`
/// (two stat calls, no read) every `kScriptPollTicks` ticks -- about two syscalls a second, and
/// nothing on the other 29 ticks of 30. A changed file is read and parsed once (well under a
/// millisecond for a script-sized file), and only when its stamp changed.
///
/// HOW A FILE ARRIVING AT AN UNPREDICTABLE MOMENT STILL GIVES A DETERMINISTIC BATTLE: the file's
/// arrival is not an input; the TICK at which the game applied it, and its bytes, are. Those are
/// recorded (`versions`) and written into the dump.
class ScriptWatch {
public:
    /// `live_text` is the file's bytes as the battle opened on them (version 1).
    ScriptWatch(std::string path, std::string live_text);

    /// At the top of tick `now.tick`: when a poll is due and the file changed, offers it. Returns
    /// true when a new version went live. A refusal is said once on `err`, naming the file and the
    /// parser's message, and the previous version stays live; the battle goes on either way.
    bool poll(const sim::Observation& now, ai::ScriptedCommander& commander, std::uint64_t seed,
              int width, int height, std::ostream& out, std::ostream& err,
              std::string_view layout = {});

    /// G158: `poll` for a `--watch`: the same file, period and record, offered to both sides'
    /// commanders (`apply_watched_scripts`). Nothing when there was nothing new to offer, else what
    /// came of the offer -- so the watcher can be told on the screen as well as on `out` / `err`.
    /// Needs `set_bases`.
    std::optional<ScriptApply> poll_watched(const sim::Observation& player_now,
                                            ai::ScriptedCommander& player,
                                            const sim::Observation& enemy_now,
                                            ai::ScriptedCommander& enemy, std::uint64_t seed,
                                            int width, int height, std::ostream& out,
                                            std::ostream& err, std::string_view layout = {});

    /// G93: the battle's bases, for a newer script's relative points (`resolve_points`).
    void set_bases(const sim::Bases& bases) noexcept { bases_ = bases; }
    /// G97: the side the player drives, which picks the live section of a newer script.
    void set_alien(bool playing_alien) noexcept { alien_ = playing_alien; }

    [[nodiscard]] const std::vector<ScriptVersion>& versions() const noexcept { return versions_; }

private:
    struct Stamp {
        std::filesystem::file_time_type time{};
        std::uintmax_t size{};
        bool operator==(const Stamp&) const = default;
    };
    [[nodiscard]] std::optional<Stamp> stamp() const;
    /// The file's bytes when a look is due at `tick` and they are not the live version's.
    [[nodiscard]] std::optional<std::string> newer_text(sim::Tick tick);
    /// Records `text` as the version live from `tick`, and says so.
    void accept(std::string text, sim::Tick tick, int unfilled, std::ostream& out);
    /// Says once that the newer text was refused; returns the sentence a trace repeats.
    std::string refuse(std::string_view error, sim::Tick tick, std::ostream& err) const;

    std::string path_;
    std::string live_text_;
    std::optional<Stamp> seen_{};
    std::optional<sim::Bases> bases_{};
    bool alien_{false};
    sim::Tick next_poll_{0};
    std::vector<ScriptVersion> versions_{};
};

} // namespace protekt::app
