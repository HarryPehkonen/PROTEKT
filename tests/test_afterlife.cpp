// G135: `--afterlife` -- when the seat he drives dies, the camera is his. WASD fly it, Q sinks, E
// rises, Shift triples the pace (the edit mode's own `FlyCamera`); X still hops into another of his
// vehicles, and the hop ends the flight. Nothing here may touch the battle: the sim neither stops
// nor is spoken to by a dead seat.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "protekt/app/afterlife.hpp"
#include "protekt/app/game.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/session.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/sim/sim.hpp"

#if defined(__SANITIZE_THREAD__)
constexpr bool kUnderThreadSanitizer = true;
#else
constexpr bool kUnderThreadSanitizer = false;
#endif

namespace {

namespace fs = std::filesystem;
using namespace protekt;
using input::InputFrame;
using input::KeyEvent;
using sim::Side;
using sim::UnitKind;

constexpr std::uint64_t kSeed = 42;
constexpr game::Extent kExtent{1280, 720};
constexpr int kTiles = sim::kMapTiles;

game::Camera eye_over(float tile_x, float tile_z, float metres_up) {
    game::Camera eye{};
    eye.x = tile_x * game::kMetresPerTile;
    eye.z = tile_z * game::kMetresPerTile;
    eye.y = game::ground_metres(kSeed, tile_x, tile_z) + metres_up;
    return eye;
}

InputFrame holding(std::initializer_list<std::int32_t> scancodes, bool shift = false) {
    InputFrame frame{};
    for (const std::int32_t code : scancodes) {
        frame.keys.push_back(KeyEvent{code, true, false});
    }
    if (shift) {
        frame.keys.push_back(KeyEvent{input::kKeyLShift, true, false});
    }
    return frame;
}

constexpr float kSecond = 1.0F;

// -------------------------------------------------------------------------------- the camera

TEST(Afterlife, WithoutTheFlagADeadSeatChangesNothing) {
    app::Afterlife off(false);
    const game::Camera eye = eye_over(100, 100, 10);
    off.update(true, eye);
    EXPECT_FALSE(off.active());
    EXPECT_TRUE(off.notice().empty());
    off.fly(holding({input::kKeyE}), kSecond, kSeed, kTiles, kTiles);
    EXPECT_FLOAT_EQ(off.camera().y, 0.0F) << "an unarmed afterlife never flies anything";
}

TEST(Afterlife, ALivingSeatKeepsTheBattlesCamera) {
    app::Afterlife on(true);
    on.update(false, eye_over(100, 100, 10));
    EXPECT_FALSE(on.active());
    EXPECT_TRUE(on.notice().empty());
}

TEST(Afterlife, DeathStartsTheFlightWhereTheLivingEyeLastWasAndSaysHeIsASpectator) {
    app::Afterlife on(true);
    const game::Camera eye = eye_over(100, 100, 10);
    on.update(true, eye);
    ASSERT_TRUE(on.active());
    EXPECT_FLOAT_EQ(on.camera().x, eye.x);
    EXPECT_FLOAT_EQ(on.camera().y, eye.y);
    EXPECT_FLOAT_EQ(on.camera().z, eye.z);
    EXPECT_NE(on.notice().find("DEAD"), std::string::npos) << on.notice();
    EXPECT_NE(on.notice().find("SPECTATING"), std::string::npos) << on.notice();
}

TEST(Afterlife, EAndQRiseAndSinkAndTheGroundLevelKeysDoNotChangeTheHeight) {
    app::Afterlife on(true);
    on.update(true, eye_over(100, 100, 10));
    const game::Camera start = on.camera();
    on.fly(holding({input::kKeyE}), 0.5F, kSeed, kTiles, kTiles);
    EXPECT_NEAR(on.camera().y - start.y, app::kEditFlyMetresPerSecond * 0.5F, 1e-3F) << "E rises";
    EXPECT_FLOAT_EQ(on.camera().x, start.x);
    app::Afterlife down(true);
    down.update(true, eye_over(100, 100, 30));
    const float high = down.camera().y;
    down.fly(holding({input::kKeyQ}), 0.5F, kSeed, kTiles, kTiles);
    EXPECT_LT(down.camera().y, high) << "Q sinks";
    app::Afterlife level(true);
    level.update(true, eye_over(100, 100, 10));
    const float y0 = level.camera().y;
    level.fly(holding({input::kKeyW, input::kKeyA}), 0.5F, kSeed, kTiles, kTiles);
    // Height follows the ground only by the floor rule: it never falls, and a flat key adds none.
    EXPECT_GE(level.camera().y, y0 - 1e-3F);
}

TEST(Afterlife, WASDMoveLevelAlongAndAcrossTheViewAndShiftTriplesThePace) {
    app::Afterlife on(true);
    game::Camera eye = eye_over(100, 100, 10);
    eye.yaw = 0.0F; // forward is +z, right is +x
    on.update(true, eye);
    on.fly(holding({input::kKeyW}), 0.5F, kSeed, kTiles, kTiles);
    EXPECT_NEAR(on.camera().z - eye.z, app::kEditFlyMetresPerSecond * 0.5F, 1e-3F) << "W forward";
    EXPECT_NEAR(on.camera().x - eye.x, 0.0F, 1e-3F);

    app::Afterlife fast(true);
    fast.update(true, eye);
    fast.fly(holding({input::kKeyW}, true), 0.5F, kSeed, kTiles, kTiles);
    EXPECT_NEAR(fast.camera().z - eye.z,
                app::kEditFlyMetresPerSecond * app::kEditFlyFastFactor * 0.5F, 1e-3F)
        << "Shift triples it";

    app::Afterlife right(true);
    right.update(true, eye);
    right.fly(holding({input::kKeyD}), 0.5F, kSeed, kTiles, kTiles);
    EXPECT_GT(right.camera().x, eye.x) << "D goes right";
    app::Afterlife left(true);
    left.update(true, eye);
    left.fly(holding({input::kKeyA}), 0.5F, kSeed, kTiles, kTiles);
    EXPECT_LT(left.camera().x, eye.x) << "A goes left";
    app::Afterlife back(true);
    back.update(true, eye);
    back.fly(holding({input::kKeyS}), 0.5F, kSeed, kTiles, kTiles);
    EXPECT_LT(back.camera().z, eye.z) << "S goes back";
}

TEST(Afterlife, TheEyeNeverGoesUnderTheGroundNorHigherThanTheCeiling) {
    app::Afterlife on(true);
    on.update(true, eye_over(100, 100, 10));
    on.fly(holding({input::kKeyQ}), 60.0F, kSeed, kTiles, kTiles); // sinks for a minute
    const game::Camera low = on.camera();
    EXPECT_GE(low.y,
              game::ground_metres(kSeed, low.x / game::kMetresPerTile, low.z / game::kMetresPerTile)
                  + app::kEditEyeClearanceMetres - 1e-3F);
    app::Afterlife up(true);
    up.update(true, eye_over(100, 100, 10));
    up.fly(holding({input::kKeyE}), 60.0F, kSeed, kTiles, kTiles);
    const game::Camera high = up.camera();
    EXPECT_LE(high.y, game::ground_metres(kSeed, high.x / game::kMetresPerTile,
                                          high.z / game::kMetresPerTile)
                          + app::kAfterlifeCeilingMetres + 1e-3F);
    EXPECT_GT(high.y, low.y);
}

TEST(Afterlife, TheEyeStaysOverTheMapOnEveryEdge) {
    const float extent = static_cast<float>(kTiles) * game::kMetresPerTile;
    struct Case {
        std::int32_t key;
        float yaw;
    };
    // Forward at yaw 0 is +z, at pi is -z, at pi/2 is +x, at -pi/2 is -x.
    for (const Case c : {Case{input::kKeyW, 0.0F}, Case{input::kKeyW, 3.14159F},
                         Case{input::kKeyW, 1.5708F}, Case{input::kKeyW, -1.5708F}}) {
        app::Afterlife on(true);
        game::Camera eye = eye_over(10, 10, 10);
        eye.yaw = c.yaw;
        on.update(true, eye);
        on.fly(holding({c.key}, true), 600.0F, kSeed, kTiles, kTiles);
        EXPECT_GE(on.camera().x, 0.0F);
        EXPECT_LE(on.camera().x, extent);
        EXPECT_GE(on.camera().z, 0.0F);
        EXPECT_LE(on.camera().z, extent);
    }
}

TEST(Afterlife, ADeathAfterAHopStartsFromTheNewSeatsEyeWithNoKeyHeld) {
    app::Afterlife on(true);
    on.update(true, eye_over(100, 100, 10));
    on.fly(holding({input::kKeyW}), 0.2F, kSeed, kTiles, kTiles); // W is now held in the flyer
    on.update(false, eye_over(100, 100, 10));                     // he hopped into a vehicle
    EXPECT_FALSE(on.active());
    const game::Camera second = eye_over(50, 60, 8);
    on.update(true, second); // and that one died too
    ASSERT_TRUE(on.active());
    on.fly(InputFrame{}, kSecond, kSeed, kTiles, kTiles);
    EXPECT_FLOAT_EQ(on.camera().x, second.x) << "no key is held over from the last flight";
    EXPECT_FLOAT_EQ(on.camera().z, second.z);
}

// ------------------------------------------------------------------- the dead seat's hands

struct Death {
    sim::Sim sim;
    game::SceneOptions options;
    sim::UnitId doomed{};
    sim::UnitId spare{};
    sim::UnitId enemy{};
};

/// A one-hit-point tank (the seat) with an own tank 4 tiles off, and two enemy tanks that kill it.
Death make_death() {
    Death d{};
    sim::Spawn seat{UnitKind::Tank, Side::Player, 40, 40};
    seat.hp = 1;
    d.sim = sim::Sim::create(sim::Scenario{kSeed,
                                           {seat,
                                            {UnitKind::Tank, Side::Player, 44, 41},
                                            {UnitKind::Tank, Side::Enemy, 43, 44},
                                            {UnitKind::Tank, Side::Enemy, 40, 46}}});
    for (const sim::Unit& unit : d.sim.units()) {
        if (unit.side == Side::Enemy) {
            d.enemy = unit.id;
        } else if (unit.x.floor_int() == 40) {
            d.doomed = unit.id;
        } else {
            d.spare = unit.id;
        }
    }
    d.options.seed = kSeed;
    d.options.extent = kExtent;
    d.options.camera
        = game::Camera{80.0F, game::ground_metres(kSeed, 40, 40) + 3.0F, 60.0F, 0.0F, -0.12F};
    return d;
}

/// Frames the session through the sim, as `app/game.cpp` does: orders in, a tick.
std::vector<sim::Order> run(Death& d, game::Session& session, const InputFrame& frame) {
    std::vector<sim::Order> orders;
    session.frame(frame, d.sim, d.options, orders);
    for (const sim::Order& order : orders) {
        d.sim.enqueue(order);
    }
    d.sim.step();
    return orders;
}

/// The mark on `unit`, seen from the options' camera.
void aim_at(Death& d, sim::UnitId unit) {
    const sim::Unit* u = d.sim.find(unit);
    const float x = static_cast<float>(u->x.raw) / static_cast<float>(sim::Fixed::kOne)
                    * game::kMetresPerTile;
    const float z = static_cast<float>(u->y.raw) / static_cast<float>(sim::Fixed::kOne)
                    * game::kMetresPerTile;
    const game::Projected p = game::project(d.options.camera, kExtent, x,
                                            game::ground_metres(kSeed, u->x, u->y) + 0.9F, z);
    d.options.aim = game::Aim{p.x, p.y};
}

/// A session whose seat has died in the sim, the first live frame already sent (so the helm is
/// set).
struct DeadSeat {
    Death d = make_death();
    game::Session session{d.doomed};
    DeadSeat() {
        run(d, session, InputFrame{});
        int ticks = 0;
        while (d.sim.find(d.doomed)->alive && ticks++ < 3000) {
            run(d, session, InputFrame{});
        }
    }
};

TEST(AfterlifeSeat, ThePremiseTheSimKilledTheSeatAndKeptTheBattleRunning) {
    const DeadSeat dead;
    ASSERT_FALSE(dead.d.sim.find(dead.d.doomed)->alive) << "the enemy never killed the seat";
    EXPECT_TRUE(dead.d.sim.find(dead.d.spare)->alive || dead.d.sim.tick() > 0);
}

TEST(AfterlifeSeat, ASpectatingSeatIssuesNoOrderWhateverKeyOrClickItIsGiven) {
    DeadSeat dead;
    dead.session.spectate(true);
    InputFrame everything{};
    for (const std::int32_t key :
         {input::kKeyW, input::kKeyA, input::kKeyS, input::kKeyD, input::kKeyQ, input::kKeyE,
          input::kKeyG, input::kKeyM, input::kKeyF, input::kKeyT, input::kKeySpace, input::kKeyTab,
          input::kKeyEscape, input::kKeyGrave}) {
        everything.keys.push_back(KeyEvent{key, true, false});
    }
    everything.mouse_dx = 40.0F;
    everything.mouse_dy = -25.0F;
    everything.clicks.push_back(input::Click{640, 360, input::MouseButton::Left, true, false});
    everything.clicks.push_back(input::Click{640, 360, input::MouseButton::Right, true, false});
    aim_at(dead.d, dead.d.spare);
    const float yaw = dead.session.view_yaw();
    const float pitch = dead.session.view_pitch();
    for (int i = 0; i < 5; ++i) {
        const std::vector<sim::Order> orders = run(dead.d, dead.session, everything);
        EXPECT_TRUE(orders.empty()) << "frame " << i << " carried an order from a dead seat";
    }
    EXPECT_EQ(dead.session.driven(), dead.d.doomed);
    EXPECT_FLOAT_EQ(dead.session.view_yaw(), yaw)
        << "the mouse flies the camera, not a dead turret";
    EXPECT_FLOAT_EQ(dead.session.view_pitch(), pitch);
    EXPECT_TRUE(dead.session.selection().empty());
}

TEST(AfterlifeSeat, XHopsIntoAnOwnVehicleWithOneTakeControlAndNoOrderForTheWreck) {
    DeadSeat dead;
    dead.session.spectate(true);
    aim_at(dead.d, dead.d.spare);
    const std::vector<sim::Order> orders = run(dead.d, dead.session, holding({input::kKeyX}));
    EXPECT_EQ(dead.session.driven(), dead.d.spare);
    ASSERT_EQ(orders.size(), 1U) << "the hop and nothing else";
    EXPECT_EQ(orders.front().unit, dead.d.spare);
    EXPECT_TRUE(std::holds_alternative<sim::orders::TakeControl>(orders.front().payload));
}

TEST(AfterlifeSeat, XOnAnEnemyOrOnNothingHopsNowhere) {
    DeadSeat dead;
    dead.session.spectate(true);
    aim_at(dead.d, dead.d.enemy);
    EXPECT_TRUE(run(dead.d, dead.session, holding({input::kKeyX})).empty());
    EXPECT_EQ(dead.session.driven(), dead.d.doomed);
    dead.d.options.aim = std::nullopt;
    EXPECT_TRUE(run(dead.d, dead.session, holding({input::kKeyX})).empty());
    EXPECT_EQ(dead.session.driven(), dead.d.doomed);
}

TEST(AfterlifeSeat, AfterTheHopTheSeatDrivesAndTakesOrdersAgain) {
    DeadSeat dead;
    dead.session.spectate(true);
    aim_at(dead.d, dead.d.spare);
    run(dead.d, dead.session, holding({input::kKeyX}));
    dead.session.spectate(false); // what the game does once the new seat lives
    const std::vector<sim::Order> orders = run(dead.d, dead.session, holding({input::kKeyW}));
    EXPECT_FALSE(orders.empty()) << "a living seat drives on W";
}

TEST(AfterlifeSeat, WithTheFlagOffADeadSeatIsTodaysSession) {
    // spectate() is never called without the flag: the same frames give the same orders as a
    // session that does not know the word. (Today's dead seat still gets its hop, with the Stop.)
    DeadSeat a;
    DeadSeat b;
    b.session.spectate(false);
    aim_at(a.d, a.d.spare);
    aim_at(b.d, b.d.spare);
    const std::vector<sim::Order> one = run(a.d, a.session, holding({input::kKeyX}));
    const std::vector<sim::Order> two = run(b.d, b.session, holding({input::kKeyX}));
    EXPECT_EQ(one.size(), two.size());
    EXPECT_GE(one.size(), 2U) << "today's hop also stops the hull it left";
}

// ------------------------------------------------------------------------- the command line

struct Ran {
    int code{};
    std::string out;
    std::string err;
    std::string ppm;
    std::string tick_and_hash() const {
        const std::size_t at = out.find(", tick ");
        return at == std::string::npos ? std::string{"-"} : out.substr(at, out.find(')', at) - at);
    }
};

fs::path scratch(const std::string& name) {
    static int counter = 0;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir
        = fs::temp_directory_path()
          / ("protekt-g135-" + std::to_string(stamp) + "-" + std::to_string(++counter));
    fs::create_directories(dir);
    return dir / name;
}

Ran play(std::uint32_t frames, std::vector<std::string> extra) {
    const fs::path ppm = scratch("frame.ppm");
    std::vector<std::string> words{
        "--headless", "--no-sound", "--autodrive",          "--width",   "64",        "--height",
        "48",         "--frames",   std::to_string(frames), "--capture", ppm.string()};
    for (std::string& word : extra) {
        words.push_back(std::move(word));
    }
    const std::vector<std::string_view> args(words.begin(), words.end());
    std::ostringstream out;
    std::ostringstream err;
    Ran ran;
    ran.code = app::run_game_cli(args, out, err);
    ran.out = out.str();
    ran.err = err.str();
    std::ifstream in(ppm, std::ios::binary);
    ran.ppm.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return ran;
}

TEST(AfterlifeCli, TheFlagIsAcceptedAndAWholeLivingBattleIsTheSameBattleWithIt) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Ran plain = play(8, {});
    const Ran armed = play(8, {"--afterlife"});
    ASSERT_EQ(armed.code, 0) << armed.err;
    EXPECT_EQ(armed.tick_and_hash(), plain.tick_and_hash());
    EXPECT_TRUE(armed.ppm == plain.ppm) << "a living seat's picture must not change a pixel";
}

// An autodriven tank at 30 ticks a frame is dead well before frame 60 (a run of 60 frames is tick
// 1800): the death view is what these compare. `--ticks-per-frame` is the only clock a scripted
// run has, so the battle's length is the same on every line.
const std::vector<std::string> kLongRun{"--ticks-per-frame", "30"};

std::vector<std::string> with(std::vector<std::string> base, std::vector<std::string> more) {
    base.insert(base.end(), more.begin(), more.end());
    return base;
}

TEST(AfterlifeCli, ADeadSeatWithTheFlagFliesAndTheBattleIsTheSameBattleToTheHash) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Ran off = play(60, kLongRun);
    const Ran on = play(60, with(kLongRun, {"--afterlife"}));
    ASSERT_EQ(on.code, 0) << on.err;
    EXPECT_EQ(on.tick_and_hash(), off.tick_and_hash())
        << "the battle must not know whether he is watching it from a wreck or from the air";
    EXPECT_NE(off.tick_and_hash().find("tick 1800,"), std::string::npos) << off.out;
    EXPECT_TRUE(on.ppm != off.ppm) << "the seat died, so the view must be the free camera's";
}

TEST(AfterlifeCli, TheMouseFliesTheCameraAndNothingElseOnADeadSeat) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const Ran still = play(60, with(kLongRun, {"--afterlife"}));
    const Ran turned = play(60, with(kLongRun, {"--afterlife", "--look", "59", "400", "-150"}));
    ASSERT_EQ(turned.code, 0) << turned.err;
    EXPECT_EQ(turned.tick_and_hash(), still.tick_and_hash())
        << "a look reached the sim: it must change the camera and nothing else";
    EXPECT_TRUE(turned.ppm != still.ppm) << "the mouse turned nothing: the eye did not move";
}

TEST(AfterlifeCli, AWatchRefusesItByName) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const fs::path file = scratch("both.toml");
    std::ofstream(file) << R"([[group]]
kind = "tank"
count = 1
dx = 6
dy = 0

[[group]]
kind = "recycler"
count = 1
dx = 0
dy = 0

[script.alien]
[[script.alien.waves]]
name  = "scout"
to    = "human"
units = ["tank"]
at    = 30

[script.human]
[script.human.points.of.alien]
yard = [0, 0]
[[script.human.waves]]
name  = "assault"
to    = "yard"
units = ["tank"]
at    = 30
)";
    const Ran refused = play(2, {"--watch", "--scenario", file.string(), "--afterlife"});
    EXPECT_EQ(refused.code, 2);
    EXPECT_NE(refused.err.find("--watch takes no --afterlife"), std::string::npos) << refused.err;
}

} // namespace