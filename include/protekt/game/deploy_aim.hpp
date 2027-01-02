#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "protekt/game/interaction.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/sim/sim.hpp"

/// WHAT SPACE DEPLOYS: the place the crosshair is on, for the selection that can deploy there, or
/// nothing at all.
///
/// One function answers for the order (`Interaction`) and for the menu's `SPACE Deploy` row, so the
/// prompt the player is offered and the thing SPACE does can never be two different places -- the
/// same arrangement as `attack_target`, and for the same reason. The prompt exists ONLY in the
/// context that makes it true (Harri, 2026-11-01): it is a row the menu computes from this answer,
/// never one of the permanent rows.
namespace protekt::game {

/// What SPACE would deploy onto.
enum class DeploySite : std::uint8_t {
    Pool, ///< a biometal pool under the pointing cone: ONE selected scavenger drives there and
          ///< deploys
    Spot, ///< bare ground under the crosshair: the selected turrets drive there and deploy
};

struct DeployOffer {
    DeploySite site{DeploySite::Spot};
    int tile_x{};
    int tile_y{};
};

/// The offer for `selected`, or nothing.
///
///  * A SCAVENGER: exactly ONE unit is selected, it is a living scavenger of the player's that is
///    not `driven`, and a pool the sim would still accept (`sim::pool_taken` is false) lies within
///    `sim::kPointingConeDegrees` of the crosshair's ray -- the cone the AI's deploy points with
///    and the player's assist takes, pinned equal to it (`kAssistConeDegrees`); there is no second
///    arc -- and within the radar's reach of the viewer, measured by the radar's own number
///    (`viewer_radar_radius`). A GROUP is never offered it, and neither is a scavenger with no pool
///    under the cone. When two pools are in the cone the one nearest the ray wins, ties to the
///    first listed.
///  * TURRETS: every selected unit that can be ordered (the player's, living, not `driven`) is a
///    turret, plain or deployed, there is at least one, and the crosshair is on bare ground the
///    sim would let a turret stand on. A unit under the crosshair is not bare ground: it is a
///    follow or an attack.
/// Needs `options.aim`: with no crosshair there is nothing to point with.
[[nodiscard]] std::optional<DeployOffer> deploy_offer(const sim::Sim& sim,
                                                      const SceneOptions& options,
                                                      std::span<const sim::UnitId> selected,
                                                      sim::UnitId driven) noexcept;

/// What he is told when `roster` is sent to deploy: `deploying.`, and G199, of turrets, the guns
/// they will raise: `deploying the turretgun and the rocket.`, each once, in the roster's order.
[[nodiscard]] std::string deploying_message(const sim::Sim& sim,
                                            std::span<const sim::UnitId> roster);

/// EVERY BUILDING MUST BE CONNECTED BY TOUCHING (round 19, L5; supersedes K4's power-only rule).
/// A spot is connected when it touches a hub (the deployed recycler or a relay bunker) or a
/// building that touches one (`site_connected`). Exempt: a RELAY BUNKER (stands touching nothing),
/// a RECYCLER (almost anywhere), and the ALIEN kinds (no grid). The preview's colour and SPACE's
/// refusal both ask this; it applies to NEW placements only.
[[nodiscard]] bool placement_connected(const sim::Sim& sim, const Placing& placing, int tile_x,
                                       int tile_y);
inline constexpr std::string_view kRefusalNotConnected
    = "Needs power: nothing powered touches that spot.";

/// THE ANCHOR (G143): the rectangle a building of `size` takes when the player points at tile
/// (`tile_x`, `tile_y`). The pointed tile is its CENTRE tile. An even side has two, and the pointed
/// one is the NORTH-WEST of them: a side of n tiles starts (n - 1) / 2 before the pointed tile, so
/// a 2x2 reaches one tile east and south of it, and a 4x4 one west and north, two east and south.
/// Never clipped: a rectangle off the map is returned as it is, and `placement_fits` refuses it.
/// The preview and SPACE both get their rectangle here (through `placement_preview`), and the
/// sim's `Place` order is given its north-west corner.
[[nodiscard]] constexpr sim::Footprint placement_site(sim::FootprintSize size, int tile_x,
                                                      int tile_y) noexcept {
    return sim::Footprint{tile_x - ((size.width - 1) / 2), tile_y - ((size.height - 1) / 2),
                          size.width, size.height};
}

/// Whether `placing` can come to stand on `site`: wholly on the map (never slid back onto it), and
/// either the sim would take it now (`sim::place_ok`) or, G180, only vehicles of the player's that
/// can be swept off it are in the way (`read_site`, which says why not). `driven` is the unit he is
/// in, which is not swept. Power's reach is `placement_connected`'s question.
[[nodiscard]] bool placement_fits(const sim::Sim& sim, const Placing& placing,
                                  const sim::Footprint& site, sim::UnitId driven = sim::UnitId{});

/// The preview an armed building (`Interaction::placing`) draws at the tile the reticle meets
/// (`tile_x`, `tile_y`): `placement_site` round that tile, and `valid` -- `placement_fits` and
/// `placement_connected`, so the colour is a claim about what SPACE will do. The same function the
/// app draws from, SPACE places from and the tests read.
[[nodiscard]] DeployPreview placement_preview(const sim::Sim& sim, const Placing& placing,
                                              int tile_x, int tile_y,
                                              sim::UnitId driven = sim::UnitId{});

} // namespace protekt::game
