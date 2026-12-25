#pragma once

#include <vector>

#include "protekt/sim/commander.hpp"
#include "protekt/sim/sim.hpp"

/// The player, as a commander.
///
/// This is the architecture claim made concrete: a human driving a tank enters the simulation
/// through the SAME interface and the same orders as the scripted opponent. Nothing in the sim
/// knows a human is present.
namespace protekt::game {

/// The helm's rates, all measured in SIM TICKS. Exposed here rather than hidden in the .cpp so
/// that a test asserts the property instead of restating the number.
inline constexpr float kTurnRatePerTick
    = 0.05F; ///< radians per tick at full lock: a tank, not a spin
inline constexpr float kLookaheadTiles = 8.0F;
/// The helm eases: the turn rate goes to the stop it is asked for, and comes off it, over a SECOND
/// rather than in one tick. The sim runs at 30 ticks per second (kTankSpeedRaw is 0.2 tiles/tick,
/// documented as 6 tiles/second), so 1/30 of full lock per tick is 30 ticks -- one second -- to
/// full lock and the same back to centre.
inline constexpr float kTurnEasePerTick = 1.0F / 30.0F;
/// The hover tank's strafe eases the same way, over the same second.
inline constexpr float kStrafeEasePerTick = 1.0F / 30.0F;
/// THE THROTTLE DOES NOT EASE HERE (G154). It is the pedal, down or up, and the VEHICLE builds the
/// speed up and coasts it off, each kind in its own time (`sim::ticks_to_top_speed`). The ease that
/// was here only moved the waypoint, and the sim drove at full speed at any waypoint past its
/// arrival radius: W did nothing for three ticks and then everything, and letting go drove on at
/// full speed for most of a second and then stopped dead.
///
/// With the throttle up and the hull still under way, the waypoint is this far along the heading:
/// inside the sim's arrival radius (a tile), so it is no throttle, but it says which way the hull
/// points, so that a coasting tank turned on A/D goes where it points.
inline constexpr float kCoastPointTiles = 0.5F;

/// Mouse look: radians of view per pixel of relative mouse movement. Exposed so a test asserts the
/// property (right turns the yaw up, down looks down) and not the number.
inline constexpr float kLookRadiansPerPixel = 0.0025F;
/// The view's pitch is held within +-this many radians: far enough to see the ground under the nose
/// and the sky above the horizon, and no further, so the view cannot roll over the top.
inline constexpr float kLookPitchLimit = 1.3F;
/// The pitch the view starts at: a slight downward tilt, the ground ahead beating empty sky.
inline constexpr float kLookPitchStart = -0.12F;

struct InputState {
    float throttle{}; ///< -1 (reverse) to +1 (full ahead)
    float turn{};     ///< -1 (left) to +1 (right)
    /// -1 (left) to +1 (right): sideways drift. Only a driven HoverTank reads it, and then it
    /// replaces `turn` -- the same A/D keys, a strafe instead of a turn.
    float strafe{};
    /// E, held (G10): the driver takes the vehicle off the ground's grip -- the hull lifts (the
    /// scene's `Hover`) and friction is zero (`sim::orders::Boost`). One key, one act.
    bool boost{};
    float look_yaw{}; ///< radians to add to the view's yaw this frame; spent by the next `think`
    float
        look_pitch{}; ///< radians to add to the view's pitch this frame; spent by the next `think`
    bool quit{};
};

class PlayerCommander final {
public:
    PlayerCommander() = default;

    void set_input(const InputState& input) noexcept;
    [[nodiscard]] const InputState& input() const noexcept;
    /// The HULL's heading: where the tank points and where it drives. Only A/D turn it; the mouse
    /// never does.
    [[nodiscard]] float heading() const noexcept;
    /// Where the player is LOOKING, in radians: the hull's heading plus the turret's angle, so
    /// turning the body carries the view with it. It keeps answering after the tank is destroyed.
    [[nodiscard]] float view_yaw() const noexcept;
    [[nodiscard]] float view_pitch() const noexcept;
    /// The turret's angle relative to the hull, in radians, wrapped: the mouse turns this, it is
    /// not clamped, and it does not decay back to centre.
    [[nodiscard]] float turret_yaw() const noexcept;
    /// The eased turn, -1..+1: what it has reached, as against what the keys are asking for.
    /// Exposed so a test can see the ease rather than infer it from a waypoint.
    [[nodiscard]] float turn_rate() const noexcept;
    /// The throttle the last `think` sent, -1..+1: the key's own, with no ease (G154).
    [[nodiscard]] float throttle_rate() const noexcept;
    /// The eased strafe, -1..+1 (+ is right): what A/D have reached on a driven hover tank. Its
    /// magnitude is the length of the Strafe vector the sim is given.
    [[nodiscard]] float strafe_rate() const noexcept;

    /// Point the tank somewhere before the player takes the wheel. Used once, at spawn, to choose a
    /// heading with ground ahead of it: the sim will not drive into a crater, and a player whose
    /// first keypress does nothing has been told the game is broken.
    void set_heading(float radians) noexcept;
    /// G149: and look where he was looking: the view's world yaw and its pitch (clamped), over the
    /// heading as it stands. A loaded battle's.
    void set_view(float view_yaw, float view_pitch) noexcept;

    /// The player has moved to another tank: zero the throttle and the eased turn and strafe, so
    /// the new tank does not lurch with the old one's helm (the way it has on is the sim's, G154).
    /// The heading and the turret yaw stay -- the player keeps looking where they were looking.
    /// This is helm state, not the driven id; `Interaction` owns that.
    void reset_helm() noexcept;

    /// One order per TICK, for `unit` and no other (the caller owns which tank is driven; this
    /// class keeps only the driver's helm state): a `MoveTo` to a waypoint ahead of the
    /// tank. Turning is applied here, because the sim moves a unit toward a destination and has no
    /// throttle -- the tank follows the waypoint.
    ///
    /// Everything here is clocked by the sim tick read from the observation, never by the call. The
    /// frame loop steps the sim zero, one or two times per frame depending on the wall clock, so a
    /// value advanced once per call is advanced once per FRAME: a turn rate written as radians per
    /// tick became radians per frame, which at 120 frames per second is four times the tank's turn
    /// rate and exactly the "aiming is difficult, the turn happens so quickly" report. A frame in
    /// which no tick ran therefore turns nothing -- the order is still issued, because the tank's
    /// intent is a property of the frame.
    ///
    /// It never issues an `Attack`. An explicit attack target outranks auto-engagement and makes
    /// the unit PURSUE, which would take the steering wheel out of the player's hands; the player's
    /// weapons still fire in range, because that is the sim's job. Attack-on-command is the
    /// commander layer's (M4).
    void think(sim::UnitId unit, const sim::Observation& observation, std::vector<sim::Order>& out);

private:
    InputState input_{};
    float heading_{};
    float turret_yaw_{}; ///< relative to the hull
    float view_pitch_{kLookPitchStart};
    float turn_rate_{};     ///< eased -1..+1, what the helm has reached
    float throttle_rate_{}; ///< -1..+1, the throttle as last sent (G154: not eased)
    float strafe_rate_{};   ///< eased -1..+1, what the strafe has reached (hover only)
    /// The boost the sim was last told for the driven hull (G10): the order is a state, sent when
    /// the key's changes, and a new hull (`reset_helm`) has been told nothing yet.
    bool boost_sent_{false};
    sim::Tick last_tick_{};
    bool clocked_{false}; ///< false until the first observation gives the clock a starting point
};

} // namespace protekt::game
