#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "protekt/sim/fixed.hpp"
#include "protekt/sim/projectile.hpp"
#include "protekt/sim/units.hpp"

namespace protekt::sim {

/// THE WEAPON AXIS: what a unit shoots with. RANGE BELONGS TO THE WEAPON, not to the hull that
/// carries it (Harri, 2026-11-03: "'Rocket tank' has a long range because it has ROCKETS, not
/// because it's a rocket tank. Other vehicles that use rockets also get the same range."). A kind's
/// row names its weapon and nothing else about reach; `UnitSpec::range()` reads the weapon, so two
/// kinds carrying one weapon cannot disagree.
///
/// G199: AND SO DOES EVERYTHING ELSE ABOUT THE SHOT -- damage, reload, ballistics, price: a row of
/// `kWeaponSpecs`. A hull lists what it may carry (`UnitSpec::mounts`), and one unit may carry
/// another of them than its kind's own (`Unit::weapon`, read through `weapon_of`).
enum class WeaponId : std::uint8_t {
    None,      ///< unarmed: range zero is what makes a kind unarmed everywhere in the sim
    TankGun,   ///< the tank's cannon: tank, hover tank
    TurretGun, ///< the turret's cannon: the turret, deployed or not
    Minigun,   ///< the light gun: scout
    Mortar,    ///< the lobbed shell: the mortar bike, the bomber's bomb
    Rocket,    ///< the rocket: the rocket tank, the missile scout, and a rocket carried by any hull
    Shotgun,   ///< the carried shotgun
    WalkerGun, ///< the Walker's heavy cannon: the longest reach of any vehicle (APPENDED: no id
               ///< moved)
    TowerGun,  ///< the Gun Tower's cannon (round 18, K5; APPENDED: no id moved)
    // G199: the damage and the reload are the WEAPON's, so two hulls that fire one gun differently
    // carry two MARKS of it: one name, one range, a row each (APPENDED: no id moved).
    TankGunHeavy, ///< the assault tank's tankgun: half again the damage of the tank's
    MinigunApc,   ///< the APC's minigun: the scout's, with a longer reload
    Bouncer,      ///< G200: a shell that skips along the ground and bursts on the hull it meets: a
                  ///< gun the mortar bike may carry (APPENDED: no id moved)
};
inline constexpr std::size_t kWeaponCount = 12;

/// THE RANGES, each authored once and nowhere else. Tiles, raw Q16.16.
inline constexpr std::int32_t kMortarRangeRaw = 14 << 16;
/// The scout's minigun: a reach of 10 tiles, below the tank's 12 (`kTankRangeRaw`).
inline constexpr std::int32_t kMinigunRangeRaw = kTankRangeRaw * 5 / 6;
/// The rocket: 18 tiles, the longest reach in the game, past the turret's 16 (Harri, 2026-10-27:
/// "can the rocket have more reach? I know that's cheating, but I want to try that"). Every
/// vehicle that fires a rocket reaches this far.
inline constexpr std::int32_t kRocketRangeRaw = 18 << 16;
/// The shotgun's 6 tiles, where the fan is still a few tiles wide.
inline constexpr std::int32_t kShotgunRangeRaw = 6 << 16;

/// THE WALKER'S GUN: 20 tiles, past the rocket's 18, the mortar's 14 and the tank's 12 -- "a very
/// powerful and far-reaching weapon" (Harri, 2026-11-10). Its own weapon, not the tank's: the
/// tank's gun is untouched and every tank reaches 12 as before. PROVISIONAL, a balance number.
inline constexpr std::int32_t kWalkerGunRangeRaw = 20 << 16;
/// How far the Walker's bolt flies: two tiles past its reach, so it does not fizzle short of it.
inline constexpr std::int32_t kWalkerGunTravelRaw = 22 << 16;

/// THE GUN TOWER'S GUN (round 18, K5): "static buildings that fire very powerful weapons" (Harri,
/// 2026-11-12). He gave no figures. PROVISIONAL, balance numbers: 18 tiles (the rocket's reach,
/// past the turret's 16 and the tank's 12, short of the walker's 20), 36 damage (three times the
/// turret's 12) and a 40-tick reload (twice the turret's 20), so half again the turret's damage a
/// second, and the heavier hit that "very powerful" asks for. The bolt flies two tiles past its
/// reach so it never fizzles short of it.
inline constexpr std::int32_t kTowerGunRangeRaw = 18 << 16;
inline constexpr std::int32_t kTowerGunTravelRaw = 20 << 16;
inline constexpr std::uint16_t kTowerGunDamage = 36;        // PROVISIONAL
inline constexpr std::uint16_t kTowerGunCooldownTicks = 40; // PROVISIONAL

/// THE KICKBACK CLASSES (A3, RECOIL). Harri, 2026-11-25: "two or more 'classes' of kickback. In
/// the heaviest one, the hull actually moves! In a lighter weapon, it's only a stationary visual
/// effect where the hull stays in place -- the x and y coordinates don't change -- but the view
/// moves up for an instant." The class is the WEAPON's, a column of `kWeaponSpecs`, the way its
/// range is: two hulls carrying one weapon kick alike.
///   * LIGHT is render-only. Its row below carries no hull distance, and the sim's kick
///   (`Sim::step`
///     4a, `kick_step`) moves a hull by that distance and nothing else, so a light weapon cannot
///     move a hull without this table saying so. Its look -- the view's heave and the flash -- is
///     the presentation's (`game/kick.hpp`) and never reaches the sim.
///   * HEAVY is a SIM RULE: on the tick the shot leaves, the hull is carried `hull_back` straight
///     back from the line it fired along.
/// Appended values only: the class is not hashed (its EFFECT, the hull's position, is).
enum class Kick : std::uint8_t {
    Light, ///< the hull stays put; the view heaves and the muzzle flashes
    Heavy, ///< the hull is driven back along the line of fire
};
inline constexpr std::size_t kKickCount = 2;

/// THE HEAVY KICK: a quarter tile (0.5 m) back per shot. PROVISIONAL -- Harri gave the rule, not
/// the number. What it COSTS, against the shove's precedent (`kShoveSpeedNumerator`, which takes a
/// third of the pusher's step for every tick it pushes -- 1/15 tile a tick for a tank): the walker,
/// the one heavy gun today, walks 0.1 tiles a tick and fires once in 30, so firing on the move it
/// gives back 0.25 of every 3 tiles it covers (a twelfth of its advance), and firing from a
/// standstill it is driven back a quarter tile a second, 15 tiles a minute of sustained fire.
inline constexpr std::int32_t kHeavyKickRaw = Fixed::kOne / 4;

/// One kickback class: what it does to the HULL, and only that. Indexed by the value of `Kick`.
struct KickSpec {
    const char* name{};
    Fixed hull_back{}; ///< tiles the hull is carried back per shot; zero is "the hull stays put"
};
inline constexpr std::array<KickSpec, kKickCount> kKickSpecs{{
    {"light", Fixed::zero()},
    {"heavy", Fixed::from_raw(kHeavyKickRaw)},
}};

[[nodiscard]] constexpr const KickSpec& kick_spec(Kick kick) noexcept {
    return kKickSpecs.at(static_cast<std::size_t>(kick));
}

/// Every armed kind today shoots at kProjectileSpeedRaw with a climb ceiling of 2.0.
inline constexpr std::int32_t kBoltArcRaw = 2 * Fixed::kOne;
/// Every kind keeps the engine's old bolt range: the turret's 16 tiles.
inline constexpr Fixed kBoltTravel = kProjectileRange;

/// The mortar bike's mortar: a lob (gravity 2.25 height units per tick squared; peak ~3 tiles over
/// a 7-tile shot, ~12 over its 14), a 1.5-tile splash, two fifths of the tank's hp and 5/4 of its
/// speed (fast and thin, Harri 2026-11-03), twice its damage, three times its cooldown; range 14
/// sits between the tank's 12 and the turret's 16.
inline constexpr std::int32_t kMortarGravityRaw = 9 * Fixed::kOne / 4;
inline constexpr std::int32_t kMortarArcRaw = 4 * Fixed::kOne;
inline constexpr std::int32_t kMortarSplashRaw = 3 * Fixed::kOne / 2;

/// The floor of the square root of `n`, usable in a constant expression (the sim's `isqrt` is not).
[[nodiscard]] constexpr std::int64_t constexpr_isqrt(std::int64_t n) noexcept {
    std::int64_t lo = 0;
    std::int64_t hi = std::int64_t{1} << 31;
    while (lo < hi) {
        const std::int64_t mid = (lo + hi + 1) / 2;
        if (mid * mid <= n) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    return lo;
}
/// THE MORTAR'S MUZZLE SPEED, raw tiles per tick: the shell leaves the barrel at one speed whatever
/// the elevation, and the elevation splits it between reach and climb. Calibrated so a 45 degree
/// shot peaks at the mortar's own range: on level ground the range is v^2/g, so v = sqrt(range *
/// gravity), with gravity in tiles per tick squared (`kMortarGravityRaw` is height units, 64 to the
/// tile). In raw Q16.16 that is sqrt(range_tiles * gravity_raw * 65536 / 64) = sqrt(14 * 147456 *
/// 1024) = 45977.49, floored to 45977: about 21.05 tiles a second.
inline constexpr std::int32_t kMortarMuzzleSpeedRaw = static_cast<std::int32_t>(constexpr_isqrt(
    static_cast<std::int64_t>(kMortarRangeRaw >> 16) * kMortarGravityRaw * Fixed::kOne / 64));
/// THE BOUNCER'S MAX TRAVEL, tiles across the map from the barrel to where it may rest: 18, against
/// the shell's 16 (`kBoltTravel`), which its bounces used to carry it past (~30). Harri's number
/// (2026-10-31: "Give it a separate max travel. Maybe 18 tiles for now."), so PROVISIONAL. The
/// shell that has bounced and would fly further comes to rest where the cap is spent.
inline constexpr Fixed kBouncerTravel = Fixed::from_raw(18 << 16);
/// THE BOUNCER ROUND (M3), all of it data. It leaves the barrel with the mortar's own ballistics,
/// so its FIRST landing is the mortar's; then it bounces, rests, spins and pulses.
struct BouncerSpec {
    Fixed restitution{};         ///< fraction of the fall speed kept as the rebound
    Fixed horizontal_keep{};     ///< fraction of the horizontal speed kept by each bounce
    std::uint32_t max_bounces{}; ///< contacts it bounces off; the next one brings it to rest
    Fixed min_bounce_vz{}; ///< a rebound slower than this (height units a tick) is not a bounce
    std::uint32_t rest_ticks{};     ///< how long it spins at rest, then vanishes
    std::uint32_t pulse_interval{}; ///< ticks between shrapnel pulses; the last ends the rest
    Fixed pulse_radius{};         ///< tiles; every living unit of either side inside takes a pulse
    std::uint16_t pulse_damage{}; ///< at the centre; falls off linearly to zero at the radius
};
inline constexpr BouncerSpec kBouncer{Fixed::from_raw(Fixed::kOne / 2),
                                      Fixed::from_raw(Fixed::kOne * 3 / 4),
                                      3,
                                      Fixed::from_raw(6 * Fixed::kOne),
                                      90,
                                      15,
                                      Fixed::from_raw(3 * Fixed::kOne),
                                      12};

/// G200, HOW A WEAPON'S SHELL BOUNCES: a column of `kWeaponSpecs`, all zero for a shell that does
/// not. NOT `kBouncer` above, which is the driven craft's carried ROUND: that one glances off
/// hulls, comes to rest and pulses; this one is a gun's shell, and it bursts on the first hull it
/// meets.
struct BounceSpec {
    std::uint32_t count{}; ///< how many times it may bounce; the contact after the last stops it
    Fixed up_keep{};       ///< fraction of the vertical speed each bounce keeps, turned upward
    Fixed along_keep{};    ///< fraction of the speed across the map each bounce keeps
    Fixed least_up{};      ///< a rebound slower than this (height units a tick) is a roll: it stops
};
/// THE BOUNCER (G200; Harri, 2027-01-01: "Mortar bikes could have mortars OR bouncers"). EVERY
/// number is PROVISIONAL and his to set. Against the mortar: two tiles less reach (12 against 14),
/// three quarters of the damage in two thirds of the splash, the same reload, price and gravity,
/// and a muzzle speed found the way the mortar's is (45 degrees peaks at the range). What it gets
/// for that is the bounce: three of them, each keeping 7/10 of the fall and 3/4 of the run, so each
/// peak is about half the last one and each hop about half as long.
inline constexpr std::int32_t kBouncerGunRangeRaw = 12 << 16;
inline constexpr std::int32_t kBouncerGunSpeedRaw = static_cast<std::int32_t>(constexpr_isqrt(
    static_cast<std::int64_t>(kBouncerGunRangeRaw >> 16) * kMortarGravityRaw * Fixed::kOne / 64));
/// All its hops together, tiles: room for the throw that carries farthest, 45 degrees, and its
/// three bounces off level ground (about 26), so there it is the count that stops it and not this.
inline constexpr std::int32_t kBouncerGunTravelRaw = 28 << 16;
inline constexpr BounceSpec kBouncerGunBounce{3, Fixed::from_raw(Fixed::kOne * 7 / 10),
                                              Fixed::from_raw(Fixed::kOne * 3 / 4),
                                              Fixed::from_raw(3 * Fixed::kOne)};

/// The rocket TANK (`UnitKind::RocketTank`): the tank's hp and speed, the ROCKET's range, three
/// times the damage, five times the cooldown, three quarters of the bolt speed, a straight flight,
/// no splash.

/// THE SHOTGUN (Harri's ruling, 2026-10-27: "the amount of damage depends on vicinity and aim"),
/// a CARRIED WEAPON's numbers rather than a unit kind's (A): it rides the driven craft like the
/// rocket and the mortar, fired through `orders::FireFan`. Seven pellets in a cone whose
/// half-angle has tangent 1/4 (~14 degrees), so neighbouring pellets drift 1/12 of a tile apart
/// per tile flown. A tank is struck by a pellet passing within half a tile of its centre: all
/// seven at 2 tiles, three at 6, one at 8. Vicinity IS the pellet count, with no falloff curve to
/// double-count it. Range 6 is where the fan is still a few tiles wide; travel 8 is the
/// "shortness of range", not a new mechanic. Per-pellet damage 3 (21 point-blank against a tank
/// bolt's 8). FLAT (gravity zero) so a hill eats its pellets. The reload is tripled because a shot
/// is seven bolts. All provisional: its own numbers are Harri's to set in a balance pass. B turns
/// these constants into a weapon table keyed by a weapon id.
inline constexpr std::int32_t kShotgunTravelRaw = 8 << 16;
inline constexpr std::int32_t kShotgunConeRaw = Fixed::kOne / 4;
inline constexpr std::uint16_t kShotgunPellets = 7;
inline constexpr std::uint16_t kShotgunPelletDamage = 3;
/// Ticks the shotgun reloads for: a shot is seven bolts, so three times the tank's cooldown.
inline constexpr std::uint16_t kShotgunReloadTicks = kTankCooldownTicks * 3;

/// THE ROCKET AS A CARRIED WEAPON (B), the second row on the weapon axis after the shotgun: the
/// numbers a rocket fired from ANY hull uses, read by `orders::FireRocket`. Harri asked for it to
/// reach further than the gun he is firing it from (2026-10-27: "can the rocket have more reach? I
/// know that's cheating, but I want to try that"), so its range (`kRocketRangeRaw`, 18 tiles) is
/// the longest reach in the game, past the turret's 16, and EVERY kind that fires a rocket has it:
/// the rocket tank and the missile scout read it from this weapon too. Its other
/// numbers are the rocket tank's own, because the round IS that rocket: three times the tank's
/// damage, five times its reload, three quarters of the bolt speed, a straight flight, no splash.
/// `max_travel` must be at least `range` or the bolt fizzles before it reaches the distance the
/// engagement test allows, which is why travel is 20 and not the engine's `kBoltTravel` (16); a
/// kind that fires the rocket flies it that far too.
/// All provisional: these are Harri's to set in a balance pass.
inline constexpr std::int32_t kRocketCarriedTravelRaw = 20 << 16;
inline constexpr std::uint16_t kRocketCarriedDamage = kTankDamage * 3;
inline constexpr std::uint16_t kRocketCarriedReloadTicks = kTankCooldownTicks * 5;

/// G201: HOW A SHOT LOOKS: three names on the weapon's row, each a row of a table of looks the
/// scene draws by (`game/shot_looks.hpp`, which has the sizes and the colours). Names only: the sim
/// reads none of them, and a new weapon gets its look by writing three of them here.
enum class MuzzleLook : std::uint8_t {
    None,       ///< no flash, and the smallest shell
    Crack,      ///< a flat white crack and a thin fast tracer: the tank's gun
    HeavyCrack, ///< the same family, heavier, with a flame to either side: the turret's
    Stutter,    ///< a small flash gone before the next: a minigun's
    Thump,      ///< little fire and a ball of grey smoke: a mortar's
    Backblast,  ///< fire and smoke BEHIND the launcher: a rocket's
    Scatter,    ///< a wide fan of short flames: a shotgun's
    Blaze,      ///< the biggest, the brightest and the slowest to go: the walker's and the tower's
    Pop,        ///< a green puff of light: the bouncer's
};
inline constexpr std::size_t kMuzzleLookCount = 9;
/// What follows the shell.
enum class TrailLook : std::uint8_t {
    None,      ///< nothing
    Smoke,     ///< smoke along the arc it flew
    Exhaust,   ///< a flame and a straight plume
    Corkscrew, ///< the exhaust, wound round the line of flight
    Dulling,   ///< the shell's own colour, which goes grey as its bounces spend it
};
inline constexpr std::size_t kTrailLookCount = 5;
/// The burst where it lands.
enum class ImpactLook : std::uint8_t {
    None,    ///< nothing
    Spark,   ///< a minigun's: a speck of light
    Small,   ///< the tank gun's
    Medium,  ///< the turret gun's
    Heavy,   ///< the walker's and the tower's
    Splash,  ///< the mortar's: a fireball, a cloud of thrown earth and sparks
    Fire,    ///< the rocket's: a ball of fire and black smoke
    Spatter, ///< one pellet's: low, wide and short
    Flare,   ///< the bouncer's: green light and a low cloud
};
inline constexpr std::size_t kImpactLookCount = 9;

/// ONE WEAPON: its reach, its shot, its price, and how it kicks. Indexed by the value of
/// `WeaponId`.
///
/// WHICH WEAPON KICKS HOW (PROVISIONAL: Harri gave the rule, these are the proposal). HEAVY is the
/// WALKER'S GUN alone: "a very powerful and far-reaching weapon" (2026-11-10), the heaviest cannon
/// any vehicle carries, on a hull that is slow enough for a shove back to matter and big enough for
/// it to be seen. Everything else is LIGHT, each for a reason of its own:
///   * the tank's gun, the minigun and the shotgun: the common guns, on hulls whose shove back
///   would
///     read as a stutter, not a blow -- and the tank's gun is in nearly every recorded battle;
///   * the rocket: a rocket is recoilless -- the motor pushes the rocket, not the launcher;
///   * the mortar: its bike shoots and scoots (`scoots`), and a shove back would only fight the
///     relocation it makes after every shot; the bomber's bomb falls, it is not fired;
///   * the turret's gun and the Gun Tower's: a mounted turret is planted (`planted`) and a tower is
///     a building -- neither hull can move, so light is the honest name for what they do.
struct WeaponSpec {
    WeaponId id{};          ///< its own index: a shot fired from a row can say which weapon it was
    const char* name{};     ///< what a file and the HUD call it; two MARKS of one gun share it
    Fixed range{};          ///< tiles; zero means unarmed
    Kick kick{};            ///< how a shot kicks the hull that fires it (`kKickSpecs`)
    std::uint16_t damage{}; ///< per pellet, when it has `pellets`
    std::uint16_t cooldown{}; ///< ticks between shots
    // The ballistics. Zero for no weapon.
    /// Raw tiles per tick. For a flat gun it is the speed in the map plane's direction of aim. For
    /// the MORTAR it is the MUZZLE speed, along the barrel: the aim's elevation splits it between
    /// reach across the map and climb (`mortar_climb`), so the horizontal speed is not constant.
    Fixed bolt_speed{};
    /// The steepest climb a bolt may be launched at: tiles of rise per tile of run (a slope),
    /// Q16.16. The launch aims the bolt straight at the aim point; this only caps how steeply it
    /// may climb. For a flat gun that is `vz` raw <= arc * bolt_speed * kHeightUnitsPerTile, so 2.0
    /// is a 63 degree ceiling. For the mortar the cap is on the ELEVATION, taken as the aim's slope
    /// clamped to `arc` before the muzzle speed is split: the shell leaves at most atan(arc) above
    /// the horizon, so 4.0 is a 76 degree ceiling. (The bolt's `vz` can then never exceed
    /// bolt_speed * kHeightUnitsPerTile, the whole muzzle speed pointed straight up.)
    Fixed arc{};
    /// How far a bolt flies before it fizzles, tiles (see Projectile::max_travel).
    Fixed max_travel{};
    /// Tiles around the end of a flight in which every unit takes the bolt's damage; zero is
    /// single-target.
    Fixed splash_radius{};
    /// Height units per tick squared, Q16.16; zero is a straight flight, a mortar's is a lob.
    Fixed gravity{};
    /// Pellets in one shot (the shotgun's shape, with `cone_half_tan` and `damage`, which is
    /// PER PELLET). Zero or one is an ordinary single bolt. At most `kMaxPellets`.
    std::uint8_t pellets{};
    /// The cone's half-angle as a TANGENT, Q16.16 (no trigonometry in the sim): the outermost
    /// pellet leaves at this many tiles of sideways drift per tile flown. `pellet_fan` derives
    /// every pellet from it, so no pellet can leave the cone.
    Fixed cone_half_tan{};
    /// G199: WHAT IT COSTS, in scrap: a unit is priced by the gun on it (`price_of`). Zero for the
    /// shotgun, which is carried by the driven craft and never built.
    std::uint16_t cost{};
    // G201: what it looks like: the flash at the barrel, what follows the shell, where it lands.
    MuzzleLook muzzle{};
    TrailLook trail{};
    ImpactLook impact{};
    /// G200: how its shell bounces; none for every weapon but the bouncer.
    BounceSpec bounce{};
};
inline constexpr std::array<WeaponSpec, kWeaponCount> kWeaponSpecs{{
    {WeaponId::None, "none", Fixed::zero(), Kick::Light, 0, 0, Fixed::zero(), Fixed::zero(),
     kBoltTravel, Fixed::zero(), Fixed::zero(), 0, Fixed::zero(), 0, MuzzleLook::None,
     TrailLook::None, ImpactLook::None},
    {WeaponId::TankGun, "tankgun", Fixed::from_raw(kTankRangeRaw), Kick::Light, kTankDamage,
     kTankCooldownTicks, Fixed::from_raw(kProjectileSpeedRaw), Fixed::from_raw(kBoltArcRaw),
     kBoltTravel, Fixed::zero(), Fixed::zero(), 0, Fixed::zero(), 55, MuzzleLook::Crack,
     TrailLook::None, ImpactLook::Small},
    {WeaponId::TurretGun, "turretgun", Fixed::from_raw(kTurretRangeRaw), Kick::Light, kTurretDamage,
     kTurretCooldownTicks, Fixed::from_raw(kProjectileSpeedRaw), Fixed::from_raw(kBoltArcRaw),
     kBoltTravel, Fixed::zero(), Fixed::zero(), 0, Fixed::zero(), 40, MuzzleLook::HeavyCrack,
     TrailLook::None, ImpactLook::Medium},
    {WeaponId::Minigun, "minigun", Fixed::from_raw(kMinigunRangeRaw), Kick::Light,
     (kTankDamage + 1) / 2, kTankCooldownTicks / 3, Fixed::from_raw(kProjectileSpeedRaw),
     Fixed::from_raw(kBoltArcRaw), kBoltTravel, Fixed::zero(), Fixed::zero(), 0, Fixed::zero(), 50,
     MuzzleLook::Stutter, TrailLook::None, ImpactLook::Spark},
    {WeaponId::Mortar, "mortar", Fixed::from_raw(kMortarRangeRaw), Kick::Light, kTankDamage * 2,
     kTankCooldownTicks * 3, Fixed::from_raw(kMortarMuzzleSpeedRaw), Fixed::from_raw(kMortarArcRaw),
     kBoltTravel, Fixed::from_raw(kMortarSplashRaw), Fixed::from_raw(kMortarGravityRaw), 0,
     Fixed::zero(), 45, MuzzleLook::Thump, TrailLook::Smoke, ImpactLook::Splash},
    {WeaponId::Rocket, "rocket", Fixed::from_raw(kRocketRangeRaw), Kick::Light,
     kRocketCarriedDamage, kRocketCarriedReloadTicks, Fixed::from_raw(kProjectileSpeedRaw * 3 / 4),
     Fixed::from_raw(kBoltArcRaw), Fixed::from_raw(kRocketCarriedTravelRaw), Fixed::zero(),
     Fixed::zero(), 0, Fixed::zero(), 45, MuzzleLook::Backblast, TrailLook::Corkscrew,
     ImpactLook::Fire},
    {WeaponId::Shotgun, "shotgun", Fixed::from_raw(kShotgunRangeRaw), Kick::Light,
     kShotgunPelletDamage, kShotgunReloadTicks, Fixed::from_raw(kProjectileSpeedRaw),
     Fixed::from_raw(kBoltArcRaw), Fixed::from_raw(kShotgunTravelRaw), Fixed::zero(), Fixed::zero(),
     kShotgunPellets, Fixed::from_raw(kShotgunConeRaw), 0, MuzzleLook::Scatter, TrailLook::None,
     ImpactLook::Spatter},
    {WeaponId::WalkerGun, "walkergun", Fixed::from_raw(kWalkerGunRangeRaw), Kick::Heavy,
     kTankDamage * 2, kTankCooldownTicks * 2, Fixed::from_raw(kProjectileSpeedRaw),
     Fixed::from_raw(kBoltArcRaw), Fixed::from_raw(kWalkerGunTravelRaw), Fixed::zero(),
     Fixed::zero(), 0, Fixed::zero(), 100, MuzzleLook::Blaze, TrailLook::None, ImpactLook::Heavy},
    {WeaponId::TowerGun, "towergun", Fixed::from_raw(kTowerGunRangeRaw), Kick::Light,
     kTowerGunDamage, kTowerGunCooldownTicks, Fixed::from_raw(kProjectileSpeedRaw),
     Fixed::from_raw(kBoltArcRaw), Fixed::from_raw(kTowerGunTravelRaw), Fixed::zero(),
     Fixed::zero(), 0, Fixed::zero(), 50, MuzzleLook::Blaze, TrailLook::None, ImpactLook::Heavy},
    {WeaponId::TankGunHeavy, "tankgun", Fixed::from_raw(kTankRangeRaw), Kick::Light,
     kTankDamage * 3 / 2, kTankCooldownTicks, Fixed::from_raw(kProjectileSpeedRaw),
     Fixed::from_raw(kBoltArcRaw), kBoltTravel, Fixed::zero(), Fixed::zero(), 0, Fixed::zero(), 70,
     MuzzleLook::Crack, TrailLook::None, ImpactLook::Small},
    {WeaponId::MinigunApc, "minigun", Fixed::from_raw(kMinigunRangeRaw), Kick::Light,
     kTankDamage / 2, kTankCooldownTicks / 2, Fixed::from_raw(kProjectileSpeedRaw),
     Fixed::from_raw(kBoltArcRaw), kBoltTravel, Fixed::zero(), Fixed::zero(), 0, Fixed::zero(), 50,
     MuzzleLook::Stutter, TrailLook::None, ImpactLook::Spark},
    {WeaponId::Bouncer, "bouncer", Fixed::from_raw(kBouncerGunRangeRaw), Kick::Light,
     kTankDamage * 3 / 2, kTankCooldownTicks * 3, Fixed::from_raw(kBouncerGunSpeedRaw),
     Fixed::from_raw(kMortarArcRaw), Fixed::from_raw(kBouncerGunTravelRaw),
     Fixed::from_raw(Fixed::kOne), Fixed::from_raw(kMortarGravityRaw), 0, Fixed::zero(), 45,
     MuzzleLook::Pop, TrailLook::Dulling, ImpactLook::Flare, kBouncerGunBounce},
}};

/// Each row sits at its own id, and no weapon's bolt fizzles short of the reach it engages at.
[[nodiscard]] constexpr bool weapon_rows_are_sound() noexcept {
    for (std::size_t i = 0; i < kWeaponSpecs.size(); ++i) {
        const WeaponSpec& row = kWeaponSpecs.at(i);
        if (static_cast<std::size_t>(row.id) != i || row.max_travel.raw < row.range.raw) {
            return false;
        }
    }
    return true;
}
static_assert(weapon_rows_are_sound(),
              "a weapon's row is out of its id's place, or its bolt fizzles short of its range");

/// G200: a shell in the air says THAT it skips (`Round::Skip`), and the flight reads the bouncer's
/// row for the numbers; the weapon it carries since G201 is for the eye alone and not hashed. A
/// second bouncing weapon has to be read from the shell first. And what bounces falls.
[[nodiscard]] constexpr bool only_the_bouncer_bounces() noexcept {
    for (const WeaponSpec& row : kWeaponSpecs) {
        if ((row.bounce.count > 0) != (row.id == WeaponId::Bouncer)
            || (row.bounce.count > 0 && row.gravity.raw <= 0)) {
            return false;
        }
    }
    return true;
}
static_assert(only_the_bouncer_bounces(),
              "a weapon bounces that a shell in the air cannot name, or that never comes down");

[[nodiscard]] constexpr const WeaponSpec& weapon_spec(WeaponId weapon) noexcept {
    return kWeaponSpecs.at(static_cast<std::size_t>(weapon));
}

/// THE TWO WEAPONS THE DRIVEN CRAFT CARRIES BESIDE ITS HULL'S GUN, by the names the orders that
/// fire them use (`orders::FireFan`, `orders::FireRocket`): their rows of the one table.
inline constexpr const WeaponSpec& kShotgunSpec
    = kWeaponSpecs.at(static_cast<std::size_t>(WeaponId::Shotgun));
inline constexpr const WeaponSpec& kRocketSpec
    = kWeaponSpecs.at(static_cast<std::size_t>(WeaponId::Rocket));

/// G199: THE WEAPONS A HULL MAY CARRY, one bit a `WeaponId`.
using MountMask = std::uint16_t;
static_assert(kWeaponCount <= 16, "a mount mask has a bit for every weapon");

/// The mask of the weapons named.
template <typename... Weapons>
[[nodiscard]] constexpr MountMask mounts_of(Weapons... weapons) noexcept {
    return static_cast<MountMask>((0U | ... | (1U << static_cast<unsigned>(weapons))));
}

/// One unit kind's stats, as data. Q16.16 and integers only: this table is read by the tick loop.
struct UnitSpec {
    const char* name{};
    std::uint16_t hp{};
    Fixed max_speed{}; ///< tiles per tick; zero means it never moves
    WeaponId weapon{}; ///< the kind's OWN gun: what a unit with no weapon of its own shoots with
    /// G199: WHAT THE HULL MAY CARRY (`mounts_of`), its own gun always in it; empty for an unarmed
    /// kind. A weapon that is not here is refused by name where it is written (`may_mount`).
    MountMask mounts{};
    /// May a side build this kind in play. False for every kind today; the build menu fills it,
    /// and the build queue reads it.
    bool buildable{};
    /// G199: the scrap the HULL adds to its weapon's price (`WeaponSpec::cost`): the whole price of
    /// an unarmed kind, and nothing for a hull that is no dearer than its gun.
    std::uint16_t hull_cost{};
    /// Ticks spent building. Zero: it is never built, so it has no price either (`cost`).
    std::uint16_t build_ticks{};
    /// HOW FAST IT TURNS, in tenths of a degree per tick (30 ticks a second). ZERO IS TODAY'S RATE:
    /// no limit, the hull points wherever it is sent at once. Only the Walker is limited (15 = 1.5
    /// degrees a tick, 45 a second, a half turn in four seconds): see `steer`, the one place a
    /// machine's heading is turned. "It moves slowly. That includes turning."
    std::uint16_t turn_decidegrees{};

    /// The kind's own gun's row: its damage, its reload and its ballistics.
    [[nodiscard]] constexpr const WeaponSpec& gun() const noexcept { return weapon_spec(weapon); }
    /// How far it shoots, tiles; zero means unarmed. Read from the weapon, never authored here.
    [[nodiscard]] constexpr Fixed range() const noexcept { return gun().range; }
    /// What the kind costs with its own gun, in the loads C3 counts (`price_of` for another).
    [[nodiscard]] constexpr std::uint16_t cost() const noexcept {
        return build_ticks == 0 ? std::uint16_t{0}
                                : static_cast<std::uint16_t>(hull_cost + gun().cost);
    }
};

/// Indexed by the value of `UnitKind`, which stays the index type; the order below is the enum's.
inline constexpr std::array<UnitSpec, static_cast<std::size_t>(kUnitKindCount)> kUnitSpecs{{
    {"tank", kTankHp, Fixed::from_raw(kTankSpeedRaw), WeaponId::TankGun,
     mounts_of(WeaponId::TankGun), false, 0, 900},
    // The turret is a vehicle until it deploys, so the recycler's row 3 queues THIS kind: cost 40
    // (Harri's recycler list) and the 20 ticks a scrap the other rows use.
    {"turret", kTurretHp, Fixed::from_raw(kTurretSpeedRaw), WeaponId::TurretGun,
     mounts_of(WeaponId::TurretGun, WeaponId::Rocket), false, 0, 800},
    // The FACTORY's row carries a price and a build time since K3: it is the panel's row 2,
    // 55 scrap, and a placed one is a site that counts these ticks down (20 a scrap). It is NOT
    // queueable for it (`is_queueable` refuses every placeable kind), so no producer makes one.
    {"factory", kFactoryHp, Fixed::zero(), WeaponId::None, 0, false, 55, 1100},
    // The hover tank has the tank's numbers: the look and the controls differ, not the stats.
    {"hovertank", kTankHp, Fixed::from_raw(kTankSpeedRaw), WeaponId::TankGun,
     mounts_of(WeaponId::TankGun), false, 0, 0},
    // Harri's ruling (2026-11-03): "quite fast", with "next to no shields", so it has to be fast
    // and nimble not to be hit. Second only to the bomber in speed among the named four.
    {"mortarbike", kTankHp * 2 / 5, Fixed::from_raw(kTankSpeedRaw * 5 / 4), WeaponId::Mortar,
     mounts_of(WeaponId::Mortar, WeaponId::Bouncer), false, 0, 900},
    // Harri's ruling (2026-11-03): moves "fairly slowly, but not as slowly as walkers" -- 3/4 of
    // the tank's speed, between the mortar bike's 5/4 and the walker's 1/2.
    {"rockettank", kTankHp, Fixed::from_raw(kTankSpeedRaw * 3 / 4), WeaponId::Rocket,
     mounts_of(WeaponId::Rocket), false, 20, 1300},
    // The scavenger (C2): no gun, no range, no damage -- `range` zero is what makes it unarmed
    // everywhere in the sim (fire, targeting, the AI's threat list). It is fast ENOUGH to reach
    // wreckage, not fast enough to outrun what killed it.
    {"scavenger", kScavengerHp, Fixed::from_raw(kScavengerSpeedRaw), WeaponId::None, 0, false, 20,
     300},
    // The recycler: unarmed like the scavenger (`range` zero, and the ballistics block with it).
    // Its hp and speed are BORROWED, not designed: the tank's hull (`kRecyclerHp`), so a base does
    // not die too easily, and the hauler's speed, so it can reach a deploy site. Its own numbers
    // are Harri's to set in a balance pass.
    {"recycler", kRecyclerHp, Fixed::from_raw(kScavengerSpeedRaw), WeaponId::None, 0, false, 0, 0},
    // The deployed recycler (DEPLOY): a building. Speed zero (it never moves), unarmed (no range,
    // damage or cooldown), and the recycler's hull, `kDeployedRecyclerHp`, a default of his.
    {"deployedrecycler", kDeployedRecyclerHp, Fixed::zero(), WeaponId::None, 0, false, 0, 0},
    // The scout (VIS): light armour and fast, with the tank's bolt as a minigun -- half the tank's
    // hp, half again its speed (the fastest vehicle here: it has to scout), a 10-tile reach, half
    // the damage rounded up, a third of the cooldown, and the tank's straight single-target bolt.
    // Outgunned by any tank, but it shoots back. Every number is DERIVED from the tank's and is
    // provisional: its own numbers are Harri's to set in a balance pass. Not buildable: the build
    // menu (RB3) is what fills that flag, and its display-only `SCOUT` row does not.
    {"scout", kTankHp / 2, Fixed::from_raw(kTankSpeedRaw * 3 / 2), WeaponId::Minigun,
     mounts_of(WeaponId::Minigun), false, 0, 900},
    // The four kinds Harri's factory menu adds (2026-10-30). EVERY number below is PROVISIONAL,
    // derived from the tank's (hp 100, damage 8, cooldown 15, speed 0.2 tiles/tick, range 12) so
    // the ladder stays readable; costs are from his own menu screenshot, and build times follow one
    // rule, 20 ticks per scrap (the scout's 45 -> 900), as the four rows above do bar the tank's
    // 900. The assault tank: the tank's gun at 3/2 the hull and 3/2 the damage, a straight bolt.
    {"assaulttank", kTankHp * 3 / 2, Fixed::from_raw(kTankSpeedRaw), WeaponId::TankGunHeavy,
     mounts_of(WeaponId::TankGunHeavy), false, 0, 1400},
    // The walker: twice the tank's hull and damage and twice its cooldown, at half its speed (it
    // walks) and a turn rate to match (15 tenths of a degree a tick); its OWN gun, reaching 20
    // tiles, and a straight bolt.
    {"walker", kTankHp * 2, Fixed::from_raw(kTankSpeedRaw / 2), WeaponId::WalkerGun,
     mounts_of(WeaponId::WalkerGun), false, 0, 2000, 15},
    // The APC: the tank's hull, 3/2 its speed (the fastest ground vehicle, level with the scout),
    // the scout's 10-tile range. It has no troop-carrying role yet, so it carries a light gun --
    // half the tank's damage and half its cooldown -- rather than being a unit that cannot fight at
    // all. A straight bolt.
    {"apc", kTankHp, Fixed::from_raw(kTankSpeedRaw * 3 / 2), WeaponId::MinigunApc,
     mounts_of(WeaponId::MinigunApc), false, 0, 1000},
    // The bomber: 3/4 the tank's hull and TWICE its speed (Harri, 2026-11-03: "the fastest-moving
    // vehicle in the game", so past the scout's and the APC's 3/2), the mortar's 14-tile range,
    // twice the tank's damage and three times its cooldown. The bomb IS the existing lobbed shell
    // -- the mortar's gravity, arc, muzzle speed and 1.5-tile splash -- so the bomber needs no new
    // ballistics. It is an AIRCRAFT dropping the mortar's shell, which is why its `bolt_speed` is
    // the mortar's `kMortarMuzzleSpeedRaw` and not a number of its own: one shell, one flight
    // model, whoever lets it go. (The bomber's own flight speed is the `speed` field above and is
    // not this.)
    {"bomber", kTankHp * 3 / 4, Fixed::from_raw(kTankSpeedRaw * 2), WeaponId::Mortar,
     mounts_of(WeaponId::Mortar), false, 30, 1500},
    // The missile scout: the scout's own hull and speed carrying the rocket tank's rocket (its
    // range, damage, cooldown and bolt speed, a straight flight). EVERY number here is PROVISIONAL
    // and Harri's to set: he plays it and corrects it. The cost, 45, is his factory menu's; the
    // build time follows the same 20 ticks a scrap as the rows above (45 -> 900).
    {"mslscout", kTankHp / 2, Fixed::from_raw(kTankSpeedRaw * 3 / 2), WeaponId::Rocket,
     mounts_of(WeaponId::Rocket), false, 0, 900},
    // The deployed scavenger: a fixture on a biometal pool. Speed zero, unarmed, and the
    // scavenger's own hull -- deploying neither heals nor wounds it. Not buildable: it is a
    // scavenger that has finished a deploy, never a row.
    {"deployedscavenger", kScavengerHp, Fixed::zero(), WeaponId::None, 0, false, 0, 0},
    // The deployed turret (TURRET-CMD): the turret's gun and hull, fixed to its spot. Speed zero is
    // what makes it immobile everywhere in the sim; every other number is the turret's own, so
    // deploying neither heals, wounds nor re-arms it. Not buildable: it is a turret that has
    // finished a deploy, never a row.
    {"deployedturret", kTurretHp, Fixed::zero(), WeaponId::TurretGun,
     mounts_of(WeaponId::TurretGun, WeaponId::Rocket), false, 0, 0},
    // The four support vehicles of the human recycler's list. All are unarmed (`range` zero, and
    // the ballistics block with it) and EVERY number is PROVISIONAL and Harri's to set; the costs
    // are his recycler list's (Tug 45, Constructor 40, Service Truck 50, Service Pod 2) and the
    // build time follows the 20 ticks a scrap of the rows above. The tug, constructor and truck
    // have the tank's hull and three quarters of its speed (the scavenger's); the pod, a small
    // craft, has half the hull and the tank's speed.
    {"tug", kTankHp, Fixed::from_raw(kTankSpeedRaw * 3 / 4), WeaponId::None, 0, false, 45, 900},
    {"constructor", kTankHp, Fixed::from_raw(kTankSpeedRaw * 3 / 4), WeaponId::None, 0, false, 40,
     800},
    {"servicetruck", kTankHp, Fixed::from_raw(kTankSpeedRaw * 3 / 4), WeaponId::None, 0, false, 50,
     1000},
    {"servicepod", kTankHp / 2, Fixed::from_raw(kTankSpeedRaw), WeaponId::None, 0, false, 2, 40},
    // POWER (round 17, J3), the Constructor's first building: unarmed, never moves, the tank's
    // hull as a default. Cost 30 is the owner's (confirmed off his capture, 2026-11-11). Its
    // `build_ticks` is the 20-ticks-a-scrap the other rows use (30 -> 600) and is the length of
    // a building's construction (K2): PROVISIONAL, the owner has given no number. A placed site
    // counts it down while a Constructor is near (`orders::Place`, `build_site_step`). It is not
    // `buildable` and `is_queueable` refuses it, so no producer's queue can make it as a unit.
    {"power", kPowerHp, Fixed::zero(), WeaponId::None, 0, false, 30, 600},
    // The seven buildings of K3 (the panel's rows 3 to 9; the Factory's row is above). Every cost
    // is the owner's (docs/BASE.md). The hull is the tank's, a DEFAULT like POWER's, his to set in
    // a balance pass; `build_ticks` is the 20-ticks-a-scrap every row uses, PROVISIONAL until he
    // gives a number. Unarmed, never moving: THEIR FUNCTIONS ARE NOT BUILT.
    {"relaybunker", kPlacedBuildingHp, Fixed::zero(), WeaponId::None, 0, false, 50, 1000},
    {"armory", kPlacedBuildingHp, Fixed::zero(), WeaponId::None, 0, false, 60, 1200},
    {"servicebay", kPlacedBuildingHp, Fixed::zero(), WeaponId::None, 0, false, 50, 1000},
    // The GUN TOWER (K5) is the one ARMED building: the turret's fixed gun made heavier (36 damage,
    // 40-tick reload, 18 tiles: PROVISIONAL, see `kTowerGunRangeRaw`), the same straight bolt, and
    // speed zero so it cannot move. The sim's one fire step drives it as it drives every gun.
    {"guntower", kPlacedBuildingHp, Fixed::zero(), WeaponId::TowerGun,
     mounts_of(WeaponId::TowerGun), false, 0, 1000},
    {"trainingcentre", kPlacedBuildingHp, Fixed::zero(), WeaponId::None, 0, false, 70, 1400},
    {"techcentre", kPlacedBuildingHp, Fixed::zero(), WeaponId::None, 0, false, 80, 1600},
    {"bomberbay", kPlacedBuildingHp, Fixed::zero(), WeaponId::None, 0, false, 100, 2000},
    // The ALIEN Builder's six (K6), in the panel's order. Costs are the owner's capture; the hull
    // is the same DEFAULT every placed building has and `build_ticks` the 20-ticks-a-scrap,
    // PROVISIONAL. UNARMED but the Gun Spire (N3): THEIR FUNCTIONS ARE NOT BUILT.
    {"kiln", kPlacedBuildingHp, Fixed::zero(), WeaponId::None, 0, false, 60, 1200},
    // THE GUN SPIRE SHOOTS (N3), so there is a gun for its Lung to switch off: the Gun Tower's gun
    // exactly (same damage, reload, range and bolt), PROVISIONAL like the tower's -- the owner has
    // given the alien tower no figures of its own.
    {"gunspire", kPlacedBuildingHp, Fixed::zero(), WeaponId::TowerGun,
     mounts_of(WeaponId::TowerGun), false, 25, 1500},
    {"antenna", kPlacedBuildingHp, Fixed::zero(), WeaponId::None, 0, false, 60, 1200},
    {"dower", kPlacedBuildingHp, Fixed::zero(), WeaponId::None, 0, false, 50, 1000},
    {"stronghold", kPlacedBuildingHp, Fixed::zero(), WeaponId::None, 0, false, 70, 1400},
    {"jammer", kPlacedBuildingHp, Fixed::zero(), WeaponId::None, 0, false, 50, 1000},
    // THE POWER LUNG (N3): a component, not a building. It costs nothing to BUILD (it comes with
    // its structure) and has no build time; restoring a dead one is `kLungRestoreCost` and
    // `kLungRestoreTicks`, not these. Cost and build time zero keep it out of every queue.
    {"powerlung", kLungHp, Fixed::zero(), WeaponId::None, 0, false, 0, 0},
}};

[[nodiscard]] constexpr const UnitSpec& spec_of(UnitKind kind) noexcept {
    return kUnitSpecs.at(static_cast<std::size_t>(kind));
}

// --- G199: which gun is on it

/// Whether a `kind` may carry `weapon`. Out of range (an order off the wire) is no.
[[nodiscard]] constexpr bool may_mount(UnitKind kind, WeaponId weapon) noexcept {
    return static_cast<std::size_t>(weapon) < kWeaponCount && weapon != WeaponId::None
           && (spec_of(kind).mounts & mounts_of(weapon)) != 0;
}

/// Every hull carries its own gun, an unarmed one nothing, and no two weapons of one hull share a
/// name, so a name says one of them (`mount_named`).
[[nodiscard]] constexpr bool mounts_are_sound() noexcept {
    for (std::size_t k = 0; k < kUnitSpecs.size(); ++k) {
        const auto kind = static_cast<UnitKind>(k);
        const WeaponId own = spec_of(kind).weapon;
        if (own == WeaponId::None ? spec_of(kind).mounts != 0 : !may_mount(kind, own)) {
            return false;
        }
        for (const WeaponSpec& one : kWeaponSpecs) {
            for (const WeaponSpec& other : kWeaponSpecs) {
                if (one.id < other.id && may_mount(kind, one.id) && may_mount(kind, other.id)
                    && std::string_view{one.name} == std::string_view{other.name}) {
                    return false;
                }
            }
        }
    }
    return true;
}
static_assert(mounts_are_sound(), "a hull's mounts lack its own gun, or name one weapon twice");

/// What a unit of `kind` asked to carry `weapon` holds in `Unit::weapon`: none for the kind's own
/// gun (so a unit that is written out in full is the unit that is not), and none for one the hull
/// may not carry -- which the parser and `order_is_valid` have refused before it gets here.
[[nodiscard]] constexpr WeaponId mount_of(UnitKind kind, WeaponId weapon) noexcept {
    return may_mount(kind, weapon) && weapon != spec_of(kind).weapon ? weapon : WeaponId::None;
}

/// THE GUN ON IT: the one a unit of `kind` shoots with when its own `mount` is that.
[[nodiscard]] constexpr WeaponId weapon_of(UnitKind kind, WeaponId mount) noexcept {
    return mount == WeaponId::None ? spec_of(kind).weapon : mount;
}
[[nodiscard]] constexpr WeaponId weapon_of(const Unit& unit) noexcept {
    return weapon_of(unit.kind, unit.weapon);
}
[[nodiscard]] constexpr const WeaponSpec& gun_of(const Unit& unit) noexcept {
    return weapon_spec(weapon_of(unit));
}

/// THE PRICE of a `kind` with `mount` on it (none: its own gun): the weapon's, and what the hull
/// adds. Zero for a kind that is never built.
[[nodiscard]] constexpr std::uint16_t price_of(UnitKind kind, WeaponId mount) noexcept {
    const UnitSpec& hull = spec_of(kind);
    return hull.build_ticks == 0 ? std::uint16_t{0}
                                 : static_cast<std::uint16_t>(
                                       hull.hull_cost + weapon_spec(weapon_of(kind, mount)).cost);
}

/// The weapon a file calls `name` among those a `kind` may carry, or none of them.
[[nodiscard]] constexpr std::optional<WeaponId> mount_named(UnitKind kind,
                                                            std::string_view name) noexcept {
    for (const WeaponSpec& row : kWeaponSpecs) {
        if (may_mount(kind, row.id) && name == row.name) {
            return row.id;
        }
    }
    return std::nullopt;
}

/// G154, HOW LONG A DRIVEN VEHICLE TAKES FROM REST TO ITS `max_speed`, in ticks (30 a second), on
/// open ground with the helm held. Harri, 2026-12-24: "It's only when driving a vehicle. All
/// vehicles! I suppose the heavier, the slower the acceleration ... Mortar bikes should accelerate
/// quickly!" The number comes from what the kind IS: light hulls first, heavy ones last. The top
/// speed is not touched, and only the HELM reads this (`helm_steer`): the AI's mover drives at
/// `max_speed` from its first tick, as it always did.
///
/// A switch with no default, so a new kind does not compile until somebody has said how heavy it
/// is. Every number is PROVISIONAL, his to correct after a drive.
[[nodiscard]] constexpr std::int32_t ticks_to_top_speed(UnitKind kind) noexcept {
    switch (kind) {
    case UnitKind::MortarBike: // a bike: next to no weight behind its engine, the quickest
        return 8;
    case UnitKind::Scout:      // half a tank's hull, built to scout: only the bike is quicker away
    case UnitKind::ServicePod: // a small craft with half a tank's hull and nothing aboard
        return 12;
    case UnitKind::MslScout: // the scout's hull with a rocket rack on it
        return 14;
    case UnitKind::Bomber: // an aircraft: light for its engines, but the highest top speed to reach
        return 18;
    case UnitKind::Apc:       // a tank's hull on wheels, thinner armour and the bigger engine
    case UnitKind::Scavenger: // an open hauler, lighter than a tank and no racer
        return 24;
    case UnitKind::Tank:      // THE REFERENCE: one second to top speed
    case UnitKind::HoverTank: // the tank's own numbers, and as quick ahead as its strafe is
        return 30;
    case UnitKind::Tug:          // a tank's hull geared to pull, not to sprint
    case UnitKind::Constructor:  // a tank's hull with the building plant on its back
    case UnitKind::ServiceTruck: // a tank's hull loaded with spares
        return 36;
    case UnitKind::Turret:     // a fixed gun being crawled to its site: heavy, on a small engine
    case UnitKind::RocketTank: // a tank with the launcher and its rockets on top
        return 40;
    case UnitKind::AssaultTank: // half again a tank's armour on a tank's engine
        return 45;
    case UnitKind::Walker: // two tanks' weight on legs: the sluggish one
        return 60;
    case UnitKind::Recycler: // a base on wheels, the heaviest thing that drives
        return 75;
    case UnitKind::Factory:
    case UnitKind::DeployedRecycler:
    case UnitKind::DeployedScavenger:
    case UnitKind::DeployedTurret:
    case UnitKind::Power:
    case UnitKind::RelayBunker:
    case UnitKind::Armory:
    case UnitKind::ServiceBay:
    case UnitKind::GunTower:
    case UnitKind::TrainingCentre:
    case UnitKind::TechCentre:
    case UnitKind::BomberBay:
    case UnitKind::Kiln:
    case UnitKind::GunSpire:
    case UnitKind::Antenna:
    case UnitKind::Dower:
    case UnitKind::Stronghold:
    case UnitKind::Jammer:
    case UnitKind::PowerLung:
        return 0; // never moves
    }
    return 0; // not a kind
}

/// G154: THE ACCELERATION itself, raw tiles a tick, gained every tick the helm is held and lost
/// every tick it is not: `max_speed` over `ticks_to_top_speed`, rounded UP so the top is reached on
/// the tick the table names and not one after. Zero for a kind that never moves.
[[nodiscard]] constexpr std::int32_t helm_gain_raw(UnitKind kind) noexcept {
    const std::int32_t ticks = ticks_to_top_speed(kind);
    return ticks == 0 ? 0 : (spec_of(kind).max_speed.raw + ticks - 1) / ticks;
}

/// G154: the helm pushed AGAINST the way the vehicle is going (S at speed) takes the speed off this
/// many times as fast as letting go does: the engine and the coast both work against it.
inline constexpr std::int32_t kHelmBrakeFactor = 2;

/// What recycling a unit of `kind` (with `mount` on it: none is its own gun) returns to its side's
/// store: `kRecycleRefundDivisor`-th of its build cost, never less than `kRecycleOre`.
[[nodiscard]] constexpr std::uint16_t recycle_refund(UnitKind kind,
                                                     WeaponId mount = WeaponId::None) noexcept {
    const int half = static_cast<int>(price_of(kind, mount)) / kRecycleRefundDivisor;
    return static_cast<std::uint16_t>(half > kRecycleOre ? half : kRecycleOre);
}

/// Whether a producer's queue may take this kind: it has a scrap cost AND a build time. Zero in
/// either means not buildable -- the signal the queue reads, so a kind with no ruled price is never
/// queued for nothing. A value that is not a kind at all (an order off the wire) is not queueable
/// either, rather than an out-of-range read of the table. A BUILDING (a kind with a footprint) is
/// never queueable even though its row carries a price and a time: a producer's queue makes units
/// that drive out beside it, and a building is placed by a Constructor (`orders::Place`).
[[nodiscard]] constexpr bool is_queueable(UnitKind kind) noexcept {
    const auto index = static_cast<std::size_t>(kind);
    return index < kUnitSpecs.size() && kUnitSpecs.at(index).cost() != 0
           && kUnitSpecs.at(index).build_ticks != 0 && !has_footprint(kind) && !is_placeable(kind);
}

/// G147: WHETHER A UNIT OF `kind` IS HIS TO COMMAND -- the one rule for what counts against the
/// unit cap (his ruling: "only count the units that I can select with a function key ... Count all
/// turrets, but not DEPLOYED scavengers"). A PROPERTY, not a list, so a new kind lands on the right
/// side by itself: it can be sent somewhere. It drives, or it is a turret, whose deployed form has
/// no speed but takes a move order by packing up first. Every structure (the gun tower included),
/// the deployed recycler, the deployed scavenger and a Power Lung can never be sent anywhere. A
/// factory's `Build` is an order to a queue, not to a unit.
[[nodiscard]] constexpr bool is_commandable(UnitKind kind) noexcept {
    return spec_of(kind).max_speed.raw > 0 || is_turret(kind);
}

/// Whether `unit` counts against its side's cap (`kMaxSideUnits`): living, and commandable. A wreck
/// is not a unit (it is `Scrap`, in no unit table at all); a unit mid-deploy is still the kind it
/// was, so a scavenger gives its place back on the tick it becomes a fixture, not before.
[[nodiscard]] constexpr bool counts_toward_cap(const Unit& unit) noexcept {
    return unit.alive && is_commandable(unit.kind);
}

/// How many units `side` has, for the cap.
[[nodiscard]] constexpr int side_unit_count(std::span<const Unit> units, Side side) noexcept {
    int count = 0;
    for (const Unit& unit : units) {
        count += (unit.side == side && counts_toward_cap(unit)) ? 1 : 0;
    }
    return count;
}

// --- G163: who is shot first (`target_choice.hpp`)

/// ARMED is a property of the KIND: it carries a weapon. Not whether it could fire now (a turret on
/// wheels, a tower whose Lung is dead and a gun still being built are all armed).
[[nodiscard]] constexpr bool is_armed(UnitKind kind) noexcept {
    return spec_of(kind).weapon != WeaponId::None;
}

/// Whether `choice` puts `kind` in its first rank. Under `Nearest` every kind is in one rank.
[[nodiscard]] constexpr bool chosen_first(TargetChoice choice, UnitKind kind) noexcept {
    switch (choice) {
    case TargetChoice::Nearest:
        return true;
    case TargetChoice::ArmedFirst:
        return is_armed(kind);
    case TargetChoice::UnarmedFirst:
        return !is_armed(kind);
    }
    return true;
}

/// THE ORDER: whether a target of `kind` at squared distance `d2` is shot before the `best` so far:
/// the rank first, then the distance. STRICT, so over units walked in ascending id a tie keeps the
/// lowest id, as it always did.
[[nodiscard]] constexpr bool shot_before(TargetChoice choice, UnitKind kind, std::int64_t d2,
                                         UnitKind best, std::int64_t best_d2) noexcept {
    const bool first = chosen_first(choice, kind);
    return first == chosen_first(choice, best) ? d2 < best_d2 : first;
}

} // namespace protekt::sim
