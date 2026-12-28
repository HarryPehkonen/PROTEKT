#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "protekt/game/faction.hpp"
#include "protekt/sim/orders.hpp"
#include "protekt/sim/sim.hpp"

/// G180: A FRIENDLY VEHICLE IN THE WAY IS SWEPT OFF A SITE (Harri: "Is it possible to "sweep" any
/// vehicles out of the way? Not buildings, but just vehicles, including deployed turrets."). The
/// sim's law is not touched: `sim::place_ok` still refuses a site anybody stands on. The sweep is
/// the player's own orders BEFORE it: each vehicle of his on the site is told to step aside
/// (`orders::StepAside`), and the `Place` is given the tick the last one is off.
namespace protekt::game {

/// A BUILDING ARMED FOR PLACEMENT (round 17, J3): what the Constructor's panel row armed and what
/// the next SPACE would place. `size` is the footprint AS TURNED -- the kind's rectangle with width
/// and height swapped once `~ Rotate Buildings` has quarter-turned it -- and `cost` is the spec
/// row's, the price the sim charges when the building stands.
struct Placing {
    sim::UnitKind kind{};
    bool turned{false};
    int cost{};
    sim::FootprintSize size{};
};

/// What keeps a building off a site: the first of these that is true, in this order.
enum class SiteBlock : std::uint8_t {
    None,      ///< nothing, or only vehicles that can be swept
    Ground,    ///< off the map, or ground no unit may enter
    Driven,    ///< the unit the player is in: his hands are on it
    Extractor, ///< a deployed scavenger: it can never move
    Building,  ///< a building, or one still being built
    Enemy,     ///< a unit of the other side
    Pool,      ///< a biometal pool
    NoRoom,    ///< a vehicle of his with no free tile to go to
};

/// One vehicle to be swept: where it stands and the tile it goes to.
struct Swept {
    sim::UnitId unit{};
    sim::TileXY from{};
    sim::TileXY to{};
};

/// THE ANSWER for one site, for the preview's colour, for SPACE and for the wait. `sweep` is empty
/// unless `block` is `None`; empty as well, the site is clear and the sim would take it now.
struct SiteReading {
    SiteBlock block{SiteBlock::None};
    sim::UnitId blocker{}; ///< none for ground and for a pool
    sim::TileXY at{};      ///< the blocker's tile (a building's first one on the site)
    /// The blocker is an enemy the player's side does not see: the trace names it, he is not told.
    bool unseen{false};
    std::vector<Swept> sweep;

    [[nodiscard]] bool fits() const noexcept { return block == SiteBlock::None; }
};

/// Reads `site` for `placing`. `driven` is the player's own unit; `builder` the Constructor that
/// would build (none while the site is only previewed).
///
/// WHERE A SWEPT UNIT GOES: the nearest tile to it that is off the site, `standable`, held by
/// nobody and given to nobody before it, and reached by the planner's own route
/// (`sim::seat_reached`). Of two as near, the one farther from the builder; then the lower row;
/// then the lower column. In ascending unit id, so the same battle sweeps the same way. A unit
/// already stepping aside keeps the tile it has.
[[nodiscard]] SiteReading read_site(const sim::Sim& sim, const Placing& placing,
                                    const sim::Footprint& site, sim::UnitId driven,
                                    sim::UnitId builder = sim::UnitId{});

/// One sentence for the notice line, in the characters its font has (no comma, no bracket).
[[nodiscard]] std::string site_refusal(const sim::Sim& sim, const SiteReading& reading,
                                       const Factions& factions);

/// What SPACE says when somebody has to move first.
[[nodiscard]] std::string site_waits(std::size_t vehicles);

/// How long a unit that has come to rest on the site, or was never moved, is left before it is
/// told again; and how often it is told before the building is called off.
inline constexpr sim::Tick kSweepAgainTicks = sim::kThinkBeatTicks;
inline constexpr int kSweepTries = 8;

/// THE SITES THAT WAIT FOR THEIR TILES. Player intent, held here and never in the sim: what the sim
/// hears is `StepAside`, and the `Place` when `read_site` finds nobody left. Nothing is ever
/// buried. The Constructor is held for it meanwhile (`holds`). It is called off, out loud, when the
/// site stops fitting, the builder dies or is given something else to do, or the scrap is gone.
class SiteSweeps {
public:
    /// SPACE on a site that `reading` says needs a sweep: the first orders go into `orders`.
    void begin(const sim::Sim& sim, const Placing& placing, const sim::Footprint& site,
               sim::UnitId builder, const SiteReading& reading, std::vector<sim::Order>& orders);

    /// A refusal at the press goes on the trace too.
    void refused(const sim::Sim& sim, const SiteReading& reading);

    /// Once a frame, after the hands and with their orders in `orders`: gives the orders that are
    /// due, once a tick at most. Returns the sentence to say, if there is one.
    [[nodiscard]] std::optional<std::string> update(const sim::Sim& sim, sim::UnitId driven,
                                                    const Factions& factions,
                                                    std::vector<sim::Order>& orders);

    [[nodiscard]] bool holds(sim::UnitId builder) const noexcept;

    /// The trace lines since the last call, without the tick.
    [[nodiscard]] std::vector<std::string> take_lines() noexcept;

private:
    struct Told {
        sim::UnitId unit{};
        sim::TileXY from{};
        sim::Tick at{};
        int tries{};
        bool was_deployed{}; ///< a deployed turret whose coming down has not been told yet
    };
    struct Held {
        Placing placing{};
        sim::Footprint site{};
        sim::UnitId builder{};
        sim::Tick since{};
        sim::Tick acted{};
        std::vector<Told> told;
    };
    /// Tells each of `sweep` that needs telling. False when one has been told too often.
    bool tell(const sim::Sim& sim, Held& held, const std::vector<Swept>& sweep,
              std::vector<sim::Order>& orders);
    /// One held site's frame: the sentence, and whether it is finished with.
    struct Outcome {
        std::optional<std::string> said;
        bool over{};
    };
    [[nodiscard]] Outcome tend(const sim::Sim& sim, Held& held, sim::UnitId driven,
                               const Factions& factions, std::vector<sim::Order>& orders);

    std::vector<Held> held_;
    std::vector<std::string> lines_;
};

} // namespace protekt::game
