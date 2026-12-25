#include "protekt/game/player.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "protekt/game/scene.hpp"

namespace protekt::game {

namespace {

/// One tick of an ease: moves `value` toward `target` by at most `step`, and settles exactly on the
/// target rather than overshooting it. Used once per tick -- see the loop in `think`, which is what
/// keeps the helm independent of the frame rate.
float eased(float value, float target, float step) noexcept {
    const float delta = target - value;
    if (delta > step) {
        return value + step;
    }
    if (delta < -step) {
        return value - step;
    }
    return target;
}

} // namespace

void PlayerCommander::set_input(const InputState& input) noexcept { input_ = input; }
const InputState& PlayerCommander::input() const noexcept { return input_; }
float PlayerCommander::heading() const noexcept { return heading_; }
float PlayerCommander::view_yaw() const noexcept {
    return Camera::wrap_angle(heading_ + turret_yaw_);
}
float PlayerCommander::view_pitch() const noexcept { return view_pitch_; }
float PlayerCommander::turret_yaw() const noexcept { return turret_yaw_; }
float PlayerCommander::turn_rate() const noexcept { return turn_rate_; }
float PlayerCommander::throttle_rate() const noexcept { return throttle_rate_; }
float PlayerCommander::strafe_rate() const noexcept { return strafe_rate_; }

void PlayerCommander::reset_helm() noexcept {
    turn_rate_ = 0.0F;
    throttle_rate_ = 0.0F;
    strafe_rate_ = 0.0F;
    boost_sent_ = false; // the sim gave the hull left behind its grip back (TakeControl)
}

void PlayerCommander::set_heading(float radians) noexcept {
    heading_ = Camera::wrap_angle(radians);
}

void PlayerCommander::set_view(float view_yaw, float view_pitch) noexcept {
    turret_yaw_ = Camera::wrap_angle(view_yaw - heading_);
    view_pitch_ = std::clamp(view_pitch, -kLookPitchLimit, kLookPitchLimit);
}

void PlayerCommander::think(sim::UnitId unit, const sim::Observation& observation,
                            std::vector<sim::Order>& out) {
    // The turret first, and for a dead tank too: looking around from a wreck is the point of a
    // spectator. The mouse's radians for this frame are spent once, here, on the turret alone --
    // the hull never follows it.
    turret_yaw_ = Camera::wrap_angle(turret_yaw_ + input_.look_yaw);
    view_pitch_ = std::clamp(view_pitch_ + input_.look_pitch, -kLookPitchLimit, kLookPitchLimit);
    input_.look_yaw = 0.0F;
    input_.look_pitch = 0.0F;

    const sim::UnitView* self = nullptr;
    for (const auto& view : observation.own) {
        if (view.id == unit) {
            self = &view;
            break;
        }
    }

    // A driven hover tank's hull IS the view: whatever the mouse has turned goes straight into the
    // heading, this tick, with no easing, and the turret sits on the centre line. So the view and
    // the hull can never differ, and `view_yaw()` is unchanged by the fold.
    const bool hover = self != nullptr && self->kind == sim::UnitKind::HoverTank;
    if (hover) {
        heading_ = Camera::wrap_angle(heading_ + turret_yaw_);
        turret_yaw_ = 0.0F;
    }

    // How many ticks this frame is worth, read from the sim's own clock. The first observation has
    // no earlier tick to measure from, so it is worth one -- which is also what the old
    // once-per-call code did, and keeps a capture that steps one tick per frame identical.
    const sim::Tick elapsed = observation.tick > last_tick_ ? observation.tick - last_tick_ : 0;
    const std::uint32_t ticks = clocked_ ? static_cast<std::uint32_t>(elapsed) : 1U;
    clocked_ = true;
    last_tick_ = observation.tick;

    // One step of the helm per tick, IN THE LOOP. Advancing by `ticks * rate` instead would use the
    // rate the helm ended the frame at rather than the rate it had on each tick, and two ticks in
    // one frame would land the tank somewhere two single-tick frames would not -- a smaller version
    // of the same frame-rate dependence this is here to remove. A frame in which no tick ran turns
    // nothing: the loop does not run. The order below is still issued, because the tank's intent is
    // a property of the frame, and a waypoint re-stated is a no-op for the sim.
    for (std::uint32_t tick = 0; tick < ticks; ++tick) {
        if (self == nullptr) {
            continue; // the hull is gone: it cannot be throttled or steered
        }
        // The helm eases toward the key state and turns the HULL at the rate it has reached, so a
        // tap is a nudge rather than a full-lock lurch and letting go eases back to centre. This
        // is the only thing that changes where the tank points, and so where it drives; the
        // turret rides on the hull and is carried round with it.
        if (!hover) { // a hover tank does not turn on a key: A/D strafe it, the mouse turns it
            turn_rate_ = eased(turn_rate_, input_.turn, kTurnEasePerTick);
            heading_ = Camera::wrap_angle(heading_ + (kTurnRatePerTick * turn_rate_));
        }
        if (hover) { // the strafe ramps over a second: not a lurch
            strafe_rate_ = eased(strafe_rate_, input_.strafe, kStrafeEasePerTick);
        }
    }
    if (self == nullptr) {
        // The tank is gone -- destroyed. The turret above still turns; the body does not, and no
        // order is issued.
        return;
    }

    // Yaw 0 points at +y in tile space; throttle scales the lookahead distance and flips it for
    // reverse. Measured from where the tank IS (`raw_x/raw_y`), not from the tile it is in
    // (`x/y` are the tile's floor): from the floor the waypoint sat up to a tile and a half off
    // the heading, towards the tile's north-west corner, and jumped every time a tile line was
    // crossed -- and with no throttle the waypoint WAS that corner, so a strafe east or south was
    // dragged back to it at full speed once it was a tile away (G4, "it jitters").
    // The pedal goes to the sim as the key has it: the vehicle's own acceleration is the ramp
    // (G154). Up, with the hull still under way, the waypoint only says where the hull points; at
    // rest it is the hull's own position, as it always was.
    throttle_rate_ = input_.throttle;
    const bool coasting = throttle_rate_ == 0.0F && (self->raw_vx != 0 || self->raw_vy != 0);
    const float distance = coasting ? kCoastPointTiles : kLookaheadTiles * throttle_rate_;
    const float here_x = static_cast<float>(self->raw_x) / static_cast<float>(sim::Fixed::kOne);
    const float here_y = static_cast<float>(self->raw_y) / static_cast<float>(sim::Fixed::kOne);
    const float target_x = here_x + std::sin(heading_) * distance;
    const float target_y = here_y + std::cos(heading_) * distance;

    out.push_back(
        sim::Order{unit, sim::orders::MoveTo{sim::Fixed::from_raw(static_cast<std::int32_t>(
                                                 std::lround(target_x * sim::Fixed::kOne))),
                                             sim::Fixed::from_raw(static_cast<std::int32_t>(
                                                 std::lround(target_y * sim::Fixed::kOne)))}});

    // ONE STRAFE PER TICK. Unlike the waypoint above, a Strafe is not a no-op when re-stated: the
    // sim moves the hull by a full strafe for EVERY one it is given. Every order enqueued is
    // applied on the next tick, so a frame in which no tick has run since the last one would only
    // stack a second strafe on the one still pending: at 60 frames a second the hull strafed two in
    // one tick and none in the next, and an uneven frame rate gave 0, 1, 2 or 3 (G4, "it jitters").
    if (hover && strafe_rate_ != 0.0F && ticks > 0) {
        // The hull's right: yaw 0 points at +y, so right is +x there, and turns with the heading.
        // The vector's length is the eased rate -- the sim reads it as the throttle -- so it keeps
        // being sent while the rate ramps down after the key is let go.
        out.push_back(sim::Order{
            unit, sim::orders::Strafe{
                      sim::Fixed::from_raw(static_cast<std::int32_t>(
                          std::lround(std::cos(heading_) * strafe_rate_ * sim::Fixed::kOne))),
                      sim::Fixed::from_raw(static_cast<std::int32_t>(
                          std::lround(-std::sin(heading_) * strafe_rate_ * sim::Fixed::kOne)))}});
    }

    // THE BOOST (G10): the grip released or given back, a STATE on the hull, so it is said only
    // when the key changes -- unlike a strafe it is not spent by the tick it lands on, and a frame
    // that steps two ticks boosts both.
    if (input_.boost != boost_sent_) {
        out.push_back(sim::Order{unit, sim::orders::Boost{input_.boost}});
        boost_sent_ = input_.boost;
    }
}

} // namespace protekt::game
