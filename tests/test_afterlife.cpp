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

// ------------------------------------------------------------- the app's own loop (G150)

/// The Proving Ground with the two bases 16 tiles apart: four enemy tanks are sent at once and
/// kill the seat at tick 318. A second tank of his stands on flat
/// ground at (54, 8), 38 tiles from it, where none of them
/// goes for some seconds after the death.
fs::path close_quarters_map() {
    std::ifstream in(fs::path(PROTEKT_SOURCE_DIR) / "assets" / "maps" / "proving_ground.map");
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto move = [&text](const std::string& from, const std::string& to) {
        const std::size_t at = text.find(from);
        ASSERT_NE(at, std::string::npos) << from;
        text.replace(at, from.size(), to);
    };
    move("side = \"player\"\nx = 6\ny = 6\n", "side = \"player\"\nx = 24\ny = 32\n");
    move("side = \"enemy\"\nx = 57\ny = 57\n", "side = \"enemy\"\nx = 40\ny = 32\n");
    fs::path path = scratch("near.map");
    std::ofstream(path) << text;
    return path;
}

constexpr std::string_view kSeatAndSpare = R"([[human.group]]
kind = "tank"
player = true
dx = 0
dy = 0

[[human.group]]
kind = "tank"
count = 1
dx = 30
dy = -24

[[alien.group]]
kind = "tank"
count = 4
dx = 0
dy = 0

[script.alien]
[[script.alien.waves]]
name  = "kill"
to    = "human"
units = ["tank", "tank", "tank", "tank"]
at    = 1
)";

/// That battle saved at tick 240, a few seconds before the seat dies: a loaded save reaches the
/// death on the WALL CLOCK without a test waiting out the whole battle.
fs::path dying_save() {
    static const fs::path kSave = [] {
        const fs::path scenario = scratch("dying.toml");
        std::ofstream(scenario) << kSeatAndSpare;
        const std::string map = close_quarters_map().string();
        const std::string composition = scenario.string();
        const std::string dir = scenario.parent_path().string();
        const std::vector<std::string_view> args{"--headless", "--no-sound", "--width",
                                                 "64",         "--height",   "48",
                                                 "--frames",   "9",          "--ticks-per-frame",
                                                 "30",         "--mapfile",  map,
                                                 "--scenario", composition,  "--key",
                                                 "9",          "p",          "--dump-dir",
                                                 dir};
        std::ostringstream out;
        std::ostringstream err;
        EXPECT_EQ(app::run_game_cli(args, out, err), 0) << err.str();
        for (const auto& entry : fs::directory_iterator(scenario.parent_path())) {
            if (entry.path().extension() == ".txt") {
                return entry.path();
            }
        }
        ADD_FAILURE() << "no dump was written: " << out.str();
        return fs::path{};
    }();
    return kSave;
}

/// One afterlife line of the script trace, as the instrument prints it.
struct Seen {
    int lines{};
    float x{};
    float y{};
    float z{};
    float yaw{};
    float pitch{};
    std::string text;
};

Seen last_seen(const std::string& trace) {
    Seen seen;
    std::istringstream in(trace);
    for (std::string line; std::getline(in, line);) {
        if (line.find("] afterlife: ") == std::string::npos) {
            continue;
        }
        ++seen.lines;
        seen.text = line;
        std::istringstream eye(line.substr(line.find(" eye ") + 5));
        std::string word;
        eye >> seen.x >> seen.y >> seen.z >> word >> seen.yaw >> word >> seen.pitch;
    }
    return seen;
}

/// The mouse motion that puts the crosshair on the middle of the spare tank from where he is.
void look_at_the_spare(const Seen& seen, InputFrame& hands) {
    const float dx = (54.0F * game::kMetresPerTile) - seen.x;
    const float dz = (8.0F * game::kMetresPerTile) - seen.z;
    const float yaw = std::atan2(dx, dz);
    const float pitch = std::atan2(0.9F - seen.y, std::hypot(dx, dz));
    hands.mouse_dx = game::Camera::wrap_angle(yaw - seen.yaw) / game::kLookRadiansPerPixel;
    hands.mouse_dy = (seen.pitch - pitch) / game::kLookRadiansPerPixel;
}

/// What one visit to the afterlife did, played through `run_game_cli`'s own frame loop.
struct Visit {
    Seen arrived;  ///< the frame he looked, and pressed F1 and Tab; before any flight key
    Seen forward;  ///< after W was held, looking at the spare tank
    Seen risen;    ///< after E was held
    bool hopped{}; ///< X, with the crosshair on the spare, drove it
    std::string trace;
    int code{};
};

/// A PLAYER'S run (`--frames 0`: the wall clock, which a scripted run never reads) from the save
/// to the seat's death, then the hands of a man at the keyboard, then Ctrl+Q.
Visit visit(const std::vector<std::string>& extra) {
    const std::string save = dying_save().string();
    std::vector<std::string> words{"--headless",      "--no-sound", "--width",        "64",
                                   "--height",        "48",         "--frames",       "0",
                                   "--load",          save,         "--script-trace", "-",
                                   "--slow-frame-ms", "0"};
    words.insert(words.end(), extra.begin(), extra.end());
    const std::vector<std::string_view> args(words.begin(), words.end());
    std::ostringstream out;
    std::ostringstream err;
    Visit visit;
    const auto started = std::chrono::steady_clock::now();
    const auto tap = [](InputFrame& hands, std::int32_t code) {
        hands.keys.push_back(KeyEvent{code, true, false});
        hands.keys.push_back(KeyEvent{code, false, false});
    };
    // Each key is held until he has flown a metre by it, or for a second and a half: a slow machine
    // is not hurried and a fast one is not asked to cover ground in a count of short frames.
    enum class Step : std::uint8_t { Alive, Looked, Forward, Rising, Hopping };
    Step step = Step::Alive;
    auto since = started;
    const auto held_for = [&since](float seconds) {
        return std::chrono::steady_clock::now() - since > std::chrono::duration<float>(seconds);
    };
    const auto next = [&](Step to) {
        step = to;
        since = std::chrono::steady_clock::now();
    };
    visit.code = app::run_game_cli(args, out, err, [&](std::uint32_t, InputFrame& hands) {
        const Seen seen = last_seen(err.str());
        visit.hopped = seen.text.find("swapped") != std::string::npos;
        if (visit.hopped || held_for(step == Step::Alive ? 60.0F : 5.0F)) {
            hands.keys.push_back(KeyEvent{input::kKeyQ, true, false, true}); // Ctrl+Q
        } else if (step == Step::Alive && seen.lines > 0) {
            look_at_the_spare(seen, hands);
            tap(hands, input::kKeyF1);
            tap(hands, input::kKeyTab);
            next(Step::Looked);
        } else if (step == Step::Looked) {
            visit.arrived = seen;
            hands.keys.push_back(KeyEvent{input::kKeyW, true, false});
            next(Step::Forward);
        } else if (step == Step::Forward
                   && (std::hypot(seen.x - visit.arrived.x, seen.z - visit.arrived.z) > 1.0F
                       || held_for(1.5F))) {
            visit.forward = seen;
            hands.keys.push_back(KeyEvent{input::kKeyW, false, false});
            hands.keys.push_back(KeyEvent{input::kKeyE, true, false});
            next(Step::Rising);
        } else if (step == Step::Rising && (seen.y > visit.forward.y + 1.0F || held_for(1.5F))) {
            visit.risen = seen;
            hands.keys.push_back(KeyEvent{input::kKeyE, false, false});
            next(Step::Hopping);
        } else if (step == Step::Hopping) {
            look_at_the_spare(seen, hands);
            tap(hands, input::kKeyX);
        }
    });
    visit.trace = err.str();
    return visit;
}

/// `--inspect` beside it is how the keys died (G150): two free cameras read one stopwatch.
void expect_he_flies_and_hops(const std::vector<std::string>& flags) {
    const Visit v = visit(flags);
    ASSERT_EQ(v.code, 0) << v.trace;
    ASSERT_GT(v.risen.lines, 0) << "the seat never died, or the loop never flew: " << v.trace;
    EXPECT_NE(v.forward.text.find("held W------"), std::string::npos) << v.forward.text;
    EXPECT_NEAR(v.arrived.yaw, 2.2455F, 0.01F) << "the mouse looks";
    EXPECT_GT(v.forward.x, v.arrived.x + 0.5F) << "a held W must fly him forward\n"
                                               << v.forward.text;
    EXPECT_LT(v.forward.z, v.arrived.z - 0.5F) << "... along the view\n" << v.forward.text;
    EXPECT_GT(v.risen.y, v.forward.y + 0.5F) << "a held E must raise him\n" << v.risen.text;
    EXPECT_TRUE(v.hopped) << "X over his own tank must seat him in it\n" << v.trace;
    // A spectator takes no orders: F1 and Tab reach the reader, and it says and does nothing.
    EXPECT_NE(v.arrived.text.find("hop reader 4 keys [58+ 58- 43+ 43-] driving 1"),
              std::string::npos)
        << v.arrived.text;
    EXPECT_EQ(v.arrived.text.substr(v.arrived.text.size() - 9), "driving 1") << "no message";
}

TEST(AfterlifeLoop, OnThePlayersClockWFliesERisesAndXHops) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    expect_he_flies_and_hops({"--afterlife"});
}

TEST(AfterlifeLoop, WithInspectArmedTooWStillFliesERisesAndXHops) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    expect_he_flies_and_hops({"--afterlife", "--inspect"});
}

TEST(AfterlifeLoop, WithoutTheFlagAHeldWOnADeadSeatMovesNothing) {
    if (kUnderThreadSanitizer) {
        GTEST_SKIP() << "the Vulkan driver races inside itself under ThreadSanitizer";
    }
    const auto run = [](bool holding_w) {
        const fs::path ppm = scratch("dead.ppm");
        const std::string save = dying_save().string();
        const std::string picture = ppm.string();
        const std::vector<std::string_view> args{
            "--headless", "--no-sound", "--width",           "64", "--height", "48",
            "--frames",   "60",         "--ticks-per-frame", "3",  "--load",   save,
            "--capture",  picture,      "--script-trace",    "-"};
        std::ostringstream out;
        std::ostringstream err;
        Ran ran;
        ran.code = app::run_game_cli(args, out, err, [&](std::uint32_t frame, InputFrame& hands) {
            // (Not E: today it lifts even a wreck's eye, `Hover::advance`.)
            if (holding_w && frame == 45) { // tick 375: dead since 318
                hands.keys.push_back(KeyEvent{input::kKeyW, true, false});
            }
        });
        ran.out = out.str();
        ran.err = err.str();
        std::ifstream in(ppm, std::ios::binary);
        ran.ppm.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return ran;
    };
    const Ran still = run(false);
    const Ran held = run(true);
    ASSERT_EQ(held.code, 0) << held.err;
    ASSERT_FALSE(held.ppm.empty());
    EXPECT_EQ(held.err.find("] afterlife: "), std::string::npos) << "the instrument is the flag's";
    EXPECT_EQ(held.tick_and_hash(), still.tick_and_hash());
    EXPECT_TRUE(held.ppm == still.ppm) << "the view stays on the wreck";
}

} // namespace
