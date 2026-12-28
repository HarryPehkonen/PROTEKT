#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/game/interaction.hpp"
#include "protekt/game/lamps.hpp"
#include "protekt/game/player.hpp"
#include "protekt/game/weapon.hpp"
#include "protekt/input/bindings.hpp"

namespace protekt::game {

/// WHERE THE EYE SITS, of the three the camera rotates between. The numbers behind each are
/// `app::eye_placement`'s; the choice is the player's view state, so it lives beside the look.
enum class CameraPosition : std::uint8_t {
    Barrel,    ///< on the barrel's own line: what the game shipped with
    Chase,     ///< a few metres behind the hull, at about the barrel's height
    HighChase, ///< further back and well above, so the hull and the ground round it read
};
inline constexpr std::size_t kCameraPositionCount = 3;

/// The position after `position`, round to the first after the last.
[[nodiscard]] CameraPosition next_camera_position(CameraPosition position) noexcept;

/// G68: `L`. The units asked are the selection's if there is one, else `driven` alone. Of those
/// only the living ones with a lamp (`has_headlights`) count; none of them means nothing happens
/// and `false` comes back -- a selection of buildings does NOT fall back to the driven unit. If any
/// asked lamp is lit they all go dark, otherwise they all light. Says nothing and sends no order.
bool toggle_headlights(const sim::Sim& sim, std::span<const sim::UnitId> selection,
                       sim::UnitId driven, DarkLamps& dark);

/// The player's whole side of one frame: the tank he is sitting in, and the units he is commanding.
///
/// This exists because of a gap that mattered: the window opened, the simulation ran, and the tank
/// pumped by `app/game.cpp`, which calls `frame` between events and presentation -- so everything
/// that decides anything is here, under test, and the untestable part is only the pumping.
///
/// One entry point, one ordering rule: the driven tank's own order comes first, then the commanded
/// units in ascending id order.
class Session {
public:
    explicit Session(sim::UnitId driven) noexcept;

    /// Turn one frame of input into orders, appended to `out`.
    void frame(const input::InputFrame& frame, const sim::Sim& sim, const SceneOptions& options,
               std::vector<sim::Order>& out);

    /// G149: a loaded battle's driver, put back facing and looking as he was. Before the first
    /// `frame`, which would else choose the open ground's heading, as at a spawn.
    void face(float heading, float view_yaw, float view_pitch) noexcept;

    /// Only the keyboard's STATE: which of the movement keys are down, and nothing else. A paused
    /// game feeds the session no frames, so without this a key let go during the pause would still
    /// read as held when play resumes.
    void track_keys(const input::InputFrame& frame) noexcept;

    /// Whether the last frame pulled the trigger: a bolt is queued as a FireTowards order, and the
    /// shot is heard through `shot_voice` -- the sim reports no Fired event for it.
    /// Drained by reading.
    [[nodiscard]] bool take_shot_voice() noexcept;

    /// The pause lets go of a held trigger (G51); see `Interaction::release_trigger`.
    void release_trigger() noexcept;
    /// The sim declined the trigger: set the message that says why. See `Interaction`.
    void trigger_refused(const sim::Sim& sim) noexcept;

    [[nodiscard]] sim::UnitId driven() const noexcept;
    /// The hull's heading: where the tank points and drives. Only A/D turn it. Presentation state,
    /// never read by the sim.
    [[nodiscard]] float heading() const noexcept;
    /// Where the turret is looking, in radians: the hull's heading plus the mouse's turret angle.
    /// Alive after death, from the wreck's last heading.
    [[nodiscard]] float view_yaw() const noexcept;
    [[nodiscard]] float view_pitch() const noexcept;
    /// Where the eye sits (V rotates it). It moves the eye and nothing else: the view's yaw and
    /// pitch, the shot and the sim are the same in all three.
    [[nodiscard]] CameraPosition camera_position() const noexcept;
    /// Whose headlights `L` has switched off (G68); the scene reads it.
    [[nodiscard]] const DarkLamps& dark_lamps() const noexcept;
    /// The weapon the driven craft has up (Q cycles it): the reticle and the HUD label read it.
    [[nodiscard]] Weapon weapon() const noexcept;
    [[nodiscard]] const cmd::Selection& selection() const noexcept;
    /// The interaction's refusal, for a HUD: "you are driving that one", "nothing selected".
    [[nodiscard]] std::string_view message() const noexcept;
    /// G180: `Interaction::site_said` and `Interaction::take_site_lines`.
    [[nodiscard]] bool site_said() const noexcept;
    [[nodiscard]] std::vector<std::string> take_site_lines() noexcept;
    /// G is armed and waiting for its mark number (N3): the HUD must say so while it is.
    [[nodiscard]] bool go_armed() const noexcept;
    /// `~` belongs to the stepping through a function key's group, not to the nav menu (see
    /// `Interaction::tilde_steps`).
    [[nodiscard]] bool tilde_steps() const noexcept;
    /// The attack list is armed and waiting for its row key (BZ2A), and the rows it offers.
    [[nodiscard]] bool attack_armed() const noexcept;
    [[nodiscard]] const std::vector<TargetRow>& attack_targets() const noexcept;
    /// The service truck's repair list (AC): open from `3 Repair` until a key settles it.
    [[nodiscard]] bool repair_armed() const noexcept;
    /// The Constructor's CONSTRUCT panel is open (round 17, J1): the menu IS the panel.
    [[nodiscard]] bool construct_armed() const noexcept;
    /// G126: the STANCE panel / the FLEE ON panel is open (see `Interaction::stance_armed`).
    [[nodiscard]] bool stance_armed() const noexcept;
    [[nodiscard]] bool flee_armed() const noexcept;
    /// A shift run still being typed (see `Interaction::held_batch`): its token, or 0.
    [[nodiscard]] std::uint32_t held_batch() const noexcept;
    [[nodiscard]] const std::vector<TargetRow>& repair_targets() const noexcept;
    /// `2 Go to Nav` (AX): the list of the nav points is open, and its rows.
    [[nodiscard]] bool nav_list_armed() const noexcept;
    [[nodiscard]] const std::vector<NavRow>& nav_list() const noexcept;
    /// `~` on a function key (AV): the key's unit list is open, and its rows.
    [[nodiscard]] bool unit_list_armed() const noexcept;
    [[nodiscard]] const std::vector<TargetRow>& unit_list() const noexcept;
    /// Whether `~` has a list to open, which is also whether `~ Select Unit` is live.
    [[nodiscard]] bool unit_key_holds_several(const sim::Sim& sim,
                                              const SceneOptions& options) const;
    /// The hostile asset `T` latched for the assist dot, or none (see
    /// `Interaction::assist_target`).
    [[nodiscard]] sim::UnitId assist_target() const noexcept;
    /// The asset whose readout `T` holds up (see `Interaction::readout_lock`).
    [[nodiscard]] sim::UnitId readout_lock() const noexcept;
    /// `3 DEPLOY` has armed the deploy on the selected recycler (DEPLOY): the menu reads
    /// `SPACE DEPLOY <distance>` and the footprint is previewed while it is.
    [[nodiscard]] bool deploy_armed() const noexcept;
    /// The building the CONSTRUCT panel has armed for placement, if one is.
    [[nodiscard]] std::optional<Placing> placing() const noexcept;
    [[nodiscard]] const input::HeldKeys& keys() const noexcept;
    /// True once the driven tank has been destroyed: the view is a spectator's from then on.
    [[nodiscard]] bool destroyed() const noexcept;

    /// G135 (`--afterlife`): the seat is dead and the view is a free camera. While true the hull
    /// takes no throttle, turn or boost, the mouse turns no turret, and of every key and click only
    /// X is read, to hop into another of his vehicles (`Interaction::hop_only`). The caller sets it
    /// each frame from the sim; a hop that lands in a living unit ends it on the next call. False
    /// is today's session, byte for byte.
    void spectate(bool on) noexcept { spectating_ = on; }
    [[nodiscard]] bool spectating() const noexcept { return spectating_; }

private:
    PlayerCommander player_;
    Interaction interaction_;
    input::HeldKeys keys_{};
    CameraPosition camera_position_{CameraPosition::Barrel};
    DarkLamps dark_lamps_;
    bool headed_{false}; ///< the spawn heading is chosen once, from the terrain, on the first frame
    bool destroyed_{false};
    bool spectating_{false}; ///< G135: a dead seat flying free; never set unless `--afterlife`
    sim::UnitId helm_{};     ///< the hull the sim was last told the player drives (TakeControl)
    std::string_view destroyed_message_{};
};

} // namespace protekt::game
