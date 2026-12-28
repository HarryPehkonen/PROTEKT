#include "protekt/game/session.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <vector>

#include "protekt/game/navigate.hpp"
#include "protekt/sim/commander.hpp"

namespace protekt::game {

CameraPosition next_camera_position(CameraPosition position) noexcept {
    return static_cast<CameraPosition>((static_cast<std::size_t>(position) + 1U)
                                       % kCameraPositionCount);
}

bool toggle_headlights(const sim::Sim& sim, std::span<const sim::UnitId> selection,
                       sim::UnitId driven, DarkLamps& dark) {
    const std::array<sim::UnitId, 1> alone{driven};
    const std::span<const sim::UnitId> asked
        = selection.empty() ? std::span<const sim::UnitId>{alone} : selection;
    std::vector<sim::UnitId> lamps;
    for (const sim::UnitId id : asked) {
        const sim::Unit* unit = sim.find(id);
        if (unit != nullptr && unit->alive && has_headlights(unit->kind)) {
            lamps.push_back(id);
        }
    }
    if (lamps.empty()) {
        return false;
    }
    const bool any_lit = std::any_of(lamps.begin(), lamps.end(),
                                     [&](sim::UnitId id) { return !dark.is_dark(id); });
    for (const sim::UnitId id : lamps) {
        dark.set(id, any_lit);
    }
    return true;
}

Session::Session(sim::UnitId driven) noexcept : interaction_(driven) {}

void Session::frame(const input::InputFrame& frame, const sim::Sim& sim,
                    const SceneOptions& options, std::vector<sim::Order>& out) {
    if (!headed_) {
        // Face the open ground before the first frame: at seed 42 the player's tank spawns looking
        // straight at four crater tiles, and the simulation is right to refuse to drive into them.
        const sim::Unit* self = sim.find(interaction_.driven());
        if (self != nullptr) {
            player_.set_heading(
                clearest_heading(options.seed, self->x.floor_int(), self->y.floor_int()));
            headed_ = true;
        }
    }
    // A destroyed tank explains the one report a player made that looked like a stuck game: the
    // throttle did nothing and turning still worked. Say it plainly, once.
    if (!destroyed_ && sim.find(interaction_.driven()) == nullptr) {
        destroyed_ = true;
        destroyed_message_ = "your hover tank was destroyed -- the view is a spectator's now";
    }
    // The keyboard is a STATE, not a stream: a tank keeps moving while W is held, and the window
    // sends a key-down for every OS repeat, which must change nothing.
    track_keys(frame);
    for (const input::KeyEvent& key : frame.keys) {
        if (input::camera_cycled(key)) {
            camera_position_ = next_camera_position(camera_position_);
        }
    }

    InputState input{};
    // The movement half of the control set, in one line: W/S is the throttle and A/D turns the
    // BODY; the mouse turns the turret on it (see PlayerCommander). The
    // clicks are in game/interaction.cpp and the table a player reads is README.md.
    input.throttle = destroyed_ ? 0.0F : (keys_.forward ? 1.0F : 0.0F) - (keys_.back ? 1.0F : 0.0F);
    // Increasing the yaw turns toward +X, which is the RIGHT of the screen, so A subtracts.
    input.turn = (keys_.right ? 1.0F : 0.0F) - (keys_.left ? 1.0F : 0.0F);
    if (spectating_) {
        // G135: the keys fly a free camera, not a dead hull; the session still TRACKS them (above),
        // so a key let go in the afterlife is not held on the day he is back in a seat.
        input.throttle = 0.0F;
        input.turn = 0.0F;
    }
    // The same keys strafe a hover tank; the commander reads whichever fits the unit it drives.
    input.strafe = input.turn;
    // E: the boost. The same held key the scene's hover reads (`keys().boost`), so the hull that
    // rises is the hull the ground lets go of (G10).
    input.boost = !destroyed_ && !spectating_ && keys_.boost;
    // The mouse looks. Moving it right looks right, and moving it down looks down.
    input.look_yaw = spectating_ ? 0.0F : frame.mouse_dx * kLookRadiansPerPixel;
    input.look_pitch = spectating_ ? 0.0F : -frame.mouse_dy * kLookRadiansPerPixel;
    player_.set_input(input);

    // The driven tank's own order goes first, so the tank the player is sitting in has moved before
    // anything else is asked to. A destroyed tank is still thought through, for the view's sake;
    // it issues no order.
    const sim::Observation seen = sim::observe(sim, sim::Side::Player);
    player_.think(interaction_.driven(), seen, out);

    if (!destroyed_) {
        const sim::UnitId driven_before = interaction_.driven();
        if (spectating_) {
            interaction_.hop_only(frame, sim, options); // G135: a dead seat's only verb
        } else {
            interaction_.handle(frame, sim, options);
        }
        if (interaction_.driven() != driven_before) {
            player_.reset_helm(); // a new tank starts from a standstill; the view is kept
        }
    }
    // G68: L, after the clicks and keys above so that it reads the selection they left. A look: no
    // order, no message, no sound. Spent on nothing when nothing in reach has a lamp.
    for (const input::KeyEvent& key : frame.keys) {
        if (input::bare_press(key, input::kKeyL)) {
            toggle_headlights(sim, interaction_.selection().units(), interaction_.driven(),
                              dark_lamps_);
        }
    }
    // THE HELM: the sim does not fire a hull on its own once told the player drives it, so it must
    // be told on the first frame and again whenever the swap moves the player to another hull.
    // Compared against what was last SENT, so the first frame and every swap share one path.
    if (!destroyed_ && interaction_.driven() != helm_) {
        helm_ = interaction_.driven();
        out.push_back(sim::Order{helm_, sim::orders::TakeControl{}});
    }
    // The wounded go home after the clicks, so a retreat outranks an order given this frame. It
    // runs for a spectator too: the player's tanks do not stop looking after themselves when he
    // dies.
    interaction_.tend(seen);
    for (const sim::Order& order : interaction_.take_orders()) {
        out.push_back(order);
    }
}

void Session::face(float heading, float view_yaw, float view_pitch) noexcept {
    player_.set_heading(heading);
    player_.set_view(view_yaw, view_pitch);
    headed_ = true;
}

void Session::track_keys(const input::InputFrame& frame) noexcept {
    for (const input::KeyEvent& key : frame.keys) {
        input::apply(keys_, key);
    }
}

bool Session::take_shot_voice() noexcept { return interaction_.take_shot_voice(); }

void Session::release_trigger() noexcept { interaction_.release_trigger(); }

void Session::trigger_refused(const sim::Sim& sim) noexcept { interaction_.trigger_refused(sim); }

sim::UnitId Session::driven() const noexcept { return interaction_.driven(); }

float Session::heading() const noexcept { return player_.heading(); }

float Session::view_yaw() const noexcept { return player_.view_yaw(); }

float Session::view_pitch() const noexcept { return player_.view_pitch(); }

CameraPosition Session::camera_position() const noexcept { return camera_position_; }

const DarkLamps& Session::dark_lamps() const noexcept { return dark_lamps_; }

Weapon Session::weapon() const noexcept { return interaction_.weapon(); }

const cmd::Selection& Session::selection() const noexcept { return interaction_.selection(); }

bool Session::site_said() const noexcept { return interaction_.site_said(); }

std::vector<std::string> Session::take_site_lines() noexcept {
    return interaction_.take_site_lines();
}

bool Session::go_armed() const noexcept { return interaction_.go_armed(); }

bool Session::tilde_steps() const noexcept { return interaction_.tilde_steps(); }

bool Session::attack_armed() const noexcept { return interaction_.attack_armed(); }

bool Session::deploy_armed() const noexcept { return interaction_.deploy_armed(); }

std::optional<Placing> Session::placing() const noexcept { return interaction_.placing(); }

const std::vector<TargetRow>& Session::attack_targets() const noexcept {
    return interaction_.attack_targets();
}

bool Session::construct_armed() const noexcept { return interaction_.construct_armed(); }
bool Session::stance_armed() const noexcept { return interaction_.stance_armed(); }
bool Session::flee_armed() const noexcept { return interaction_.flee_armed(); }

std::uint32_t Session::held_batch() const noexcept { return interaction_.held_batch(); }

bool Session::repair_armed() const noexcept { return interaction_.repair_armed(); }

const std::vector<TargetRow>& Session::repair_targets() const noexcept {
    return interaction_.repair_targets();
}

bool Session::nav_list_armed() const noexcept { return interaction_.nav_list_armed(); }

const std::vector<NavRow>& Session::nav_list() const noexcept { return interaction_.nav_list(); }

bool Session::unit_list_armed() const noexcept { return interaction_.unit_list_armed(); }

const std::vector<TargetRow>& Session::unit_list() const noexcept {
    return interaction_.unit_list();
}

bool Session::unit_key_holds_several(const sim::Sim& sim, const SceneOptions& options) const {
    return interaction_.unit_key_holds_several(sim, options);
}

sim::UnitId Session::assist_target() const noexcept { return interaction_.assist_target(); }

sim::UnitId Session::readout_lock() const noexcept { return interaction_.readout_lock(); }

std::string_view Session::message() const noexcept {
    if (!destroyed_message_.empty()) {
        return destroyed_message_;
    }
    return interaction_.message();
}

bool Session::destroyed() const noexcept { return destroyed_; }

const input::HeldKeys& Session::keys() const noexcept { return keys_; }

} // namespace protekt::game
