#include "protekt/app/map_editor.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <utility>

#include "protekt/game/aim.hpp"
#include "protekt/game/menu.hpp"
#include "protekt/game/pick.hpp"
#include "protekt/game/player.hpp"
#include "protekt/input/bindings.hpp"
#include "protekt/sim/scenario.hpp"
#include "protekt/world/ground.hpp"
#include "protekt/world/world.hpp"

namespace protekt::app {

namespace {

/// The still world: the map as the battle would be built on it, with the battle taken out -- no
/// group of any kind, so no unit of either side; no litter. Only the ground, the volumes, the bases
/// and the pools are left, which is everything the scene and the picker read.
[[nodiscard]] sim::Sim still_world(const MapDoc& map, std::uint64_t seed) {
    sim::ScenarioData data = map_scenario_data(map, sim::default_data());
    data.sight = false; // G116: no battle, so no knowledge model, whatever the default is
    data.groups.clear();
    data.human_groups.clear(); // G99: no side's own groups either
    data.alien_groups.clear();
    data.scrap_per_side = 0;
    data.player = sim::SideStart{};
    data.enemy = sim::SideStart{};
    return sim::Sim::create(sim::skirmish(seed, data));
}

[[nodiscard]] std::string tool_name(EditTool tool) {
    switch (tool) {
    case EditTool::Ground:
        return "GROUND";
    case EditTool::Flatten:
        return "FLATTEN";
    case EditTool::PlayerSpawn:
        return "PLAYER SPAWN";
    case EditTool::EnemySpawn:
        return "ENEMY SPAWN";
    case EditTool::Pool:
        return "POOL";
    case EditTool::Terrain:
        return "GROUND TYPE";
    case EditTool::Scenery:
        return "PLANT";
    case EditTool::Smooth:
        return "SMOOTH";
    }
    return {};
}

/// A number right-aligned in `width` characters. THE FIXED WIDTH IS THE POINT: his ruling is that
/// the readout must sit "in a spot that doesn't move when a previous datapoint takes up less
/// space", so a field never slides when a digit count changes (`9` -> `10`, `-9` -> `-140`).
[[nodiscard]] std::string num(int value, std::size_t width = 5) {
    std::string text = std::to_string(value);
    if (text.size() < width) {
        text.insert(0, width - text.size(), ' ');
    }
    return text;
}

/// A word left-justified in `width` characters, so the field after it starts in the same place
/// whatever the tool is called ("PLAYER SPAWN" against "POOL").
[[nodiscard]] std::string word(std::string text, std::size_t width) {
    if (text.size() < width) {
        text.append(width - text.size(), ' ');
    }
    return text;
}

/// G129: the plant cycle. Seven stops: `NONE` first, then the six kinds in their own order. `by`
/// notches on, wrapping either way; `kind` is left as it was while `none` is on, so the cycle's
/// place is `none` first and `kind` after it.
void turn_plant(game::SceneryKind& kind, bool& none, long long by) {
    constexpr long long stops = static_cast<long long>(game::kSceneryKindCount) + 1;
    const long long now = none ? 0 : static_cast<long long>(kind) + 1;
    const long long moved = ((now + by) % stops + stops) % stops;
    none = moved == 0;
    if (!none) {
        kind = static_cast<game::SceneryKind>(moved - 1);
    }
}

[[nodiscard]] int highest_corner(const MapDoc& map) {
    return map.heights.empty() ? 0 : *std::max_element(map.heights.begin(), map.heights.end());
}

} // namespace

std::string terrain_name(world::Terrain kind) {
    switch (kind) {
    case world::Terrain::Flat:
        return "FLAT";
    case world::Terrain::Rough:
        return "ROUGH";
    case world::Terrain::Ridge:
        return "RIDGE";
    case world::Terrain::Crater:
        return "CRATER";
    }
    return {};
}

math::Vec3 terrain_preview_colour(world::Terrain kind) noexcept {
    switch (kind) {
    case world::Terrain::Flat:
        return {0.95F, 0.95F, 0.95F}; // white
    case world::Terrain::Rough:
        return {1.0F, 0.62F, 0.05F}; // orange
    case world::Terrain::Ridge:
        return {0.25F, 0.55F, 1.0F}; // blue
    case world::Terrain::Crater:
        return {0.95F, 0.15F, 0.95F}; // magenta
    }
    return {1.0F, 1.0F, 1.0F};
}

std::string plant_name(game::SceneryKind kind) {
    std::string name{game::scenery_kind_name(kind)};
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return name;
}

std::string plant_name(std::optional<game::SceneryKind> kind) {
    return kind.has_value() ? plant_name(*kind) : "NONE";
}

std::vector<game::MenuRow> edit_menu_rows(EditTool tool, int radius, int flatten_height,
                                          world::Terrain kind,
                                          std::optional<game::SceneryKind> plant) {
    // Every label in the HUD font's own letters: it has no `/`, `[`, `]` or `^`, and a missing
    // glyph draws as a gap. The tool in hand is the lit row; the others are dim.
    const auto tool_row = [&](std::string_view key, EditTool which, std::string verb) {
        game::MenuRow out;
        out.key = key;
        out.verb = std::move(verb);
        out.enabled = which == tool;
        out.reason = out.enabled ? game::MenuDim::None : game::MenuDim::DoesNotApply;
        return out;
    };
    const auto row = [](std::string_view key, std::string verb) {
        game::MenuRow out;
        out.key = key;
        out.verb = std::move(verb);
        return out;
    };
    return {tool_row("1", EditTool::Ground, "RAISE OR LOWER"),
            tool_row("2", EditTool::Flatten, "FLATTEN TO " + std::to_string(flatten_height)),
            tool_row("M", EditTool::Smooth, "SMOOTH"),
            tool_row("3", EditTool::PlayerSpawn, "PLAYER SPAWN"),
            tool_row("4", EditTool::EnemySpawn, "ENEMY SPAWN"),
            tool_row("5", EditTool::Pool, "POOL"),
            tool_row("6", EditTool::Terrain, "PAINT " + terrain_name(kind)),
            row("7 8 9 0", "FLAT ROUGH RIDGE CRATER"),
            tool_row("P", EditTool::Scenery, "PLANT " + plant_name(plant)),
            row("TAB", "NEXT PLANT"),
            row("- +", "BRUSH " + std::to_string(radius)),
            row("CTRL S", "SAVE"),
            row("F12", "SAVE AND PLAY"),
            row("ESC", "DISCARD EDITS AND PLAY"),
            row("CTRL Q", "QUIT")};
}

MapEditor::MapEditor(MapParse parsed, std::filesystem::path path, std::uint64_t seed)
    : parsed_(std::move(parsed)), path_(std::move(path)), seed_(seed) {
    const MapDoc& map = parsed_.map;
    plants_ = scenery_plants(map);
    flyer_.camera.x = static_cast<float>(map.width) * 0.5F * game::kMetresPerTile;
    flyer_.camera.z = static_cast<float>(map.height) * game::kMetresPerTile;
    flyer_.camera.y = (static_cast<float>(highest_corner(map)) * game::kMetresPerHeightUnit)
                      + kEditStartAboveMetres;
    flyer_.camera.yaw = 3.14159265F; // north: toward row 0
    flyer_.camera.pitch = kEditStartPitch;
    ground_changed();
    world_changed();
}

void MapEditor::place_camera(const game::Camera& camera) {
    flyer_.camera = camera;
    flyer_.camera.up = math::Vec3{0.0F, 1.0F, 0.0F};
    const float over = flyer_.camera.y
                       - game::ground_metres(seed_, flyer_.camera.x / game::kMetresPerTile,
                                             flyer_.camera.z / game::kMetresPerTile);
    flyer_.eye_clearance = std::clamp(over, 0.0F, kEditEyeClearanceMetres);
}

void MapEditor::start_over(const game::Camera& battle_eye) {
    // KEPT from the battle: x, z, yaw. RESTORED to the editor's own start: y, pitch, up.
    flyer_.camera.x = battle_eye.x;
    flyer_.camera.z = battle_eye.z;
    flyer_.camera.yaw = battle_eye.yaw;
    flyer_.camera.y = (static_cast<float>(highest_corner(parsed_.map)) * game::kMetresPerHeightUnit)
                      + kEditStartAboveMetres;
    flyer_.camera.pitch = kEditStartPitch;
    flyer_.camera.up = math::Vec3{0.0F, 1.0F, 0.0F};
    flyer_.eye_clearance = kEditEyeClearanceMetres;
}

MapEditor::~MapEditor() { world::clear_ground(); }

void MapEditor::ground_changed() {
    world::install_ground(map_ground(parsed_.map));
    terrain_ = std::make_unique<game::TerrainCache>(seed_);
}

void MapEditor::world_changed() {
    world_ = std::make_unique<sim::Sim>(still_world(parsed_.map, seed_));
    beacons_.clear();
    bool player = false;
    bool enemy = false;
    // The FIRST spawn of each side is its base, and the only one drawn: the rest are unused.
    for (const MapSpawn& spawn : parsed_.map.spawns) {
        bool& seen = spawn.side == "player" ? player : enemy;
        if (!seen) {
            seen = true;
            beacons_.push_back(game::TileBeacon{spawn.x, spawn.y,
                                                spawn.side == "player" ? kEditPlayerSpawnColour
                                                                       : kEditEnemySpawnColour});
        }
    }
}

void MapEditor::adopt_seed_pools() {
    // Only a map that SAYS NOTHING shows (and so adopts) the seed's pools; one that says none
    // shows none, and must not have the seed's written back over it (G29).
    if (parsed_.map.pools.empty() && !parsed_.map.no_pools) {
        parsed_.map.pools = world_->pools();
    }
}

int MapEditor::step(bool shift, bool ctrl) const noexcept {
    return ctrl ? kEditStepFine : shift ? kEditStepCoarse : kEditStep;
}

game::SceneOptions MapEditor::options() const {
    game::SceneOptions options;
    options.seed = seed_;
    options.climate = parsed_.map.climate;
    // G75: THE EDITOR IS A WORKING VIEW, NOT A PREVIEW. It shows noon whatever the map's own
    // time of day says (a dusk or night map hides the heights and edges he is here to see), and
    // no fog (it melts the far ones into the horizon). Both are what is DRAWN: the document keeps
    // its `time_of_day`, which is how the map plays and what a save writes. Only an explicit
    // `--time-of-day` on the command line (`look_as`) asks for another light.
    // Still world: the clock does not run in the editor, so what is shown is the preset itself.
    options.day_time = game::preset_time(look_as_.value_or(game::TimeOfDay::Noon));
    options.fog = false;
    options.camera = flyer_.camera;
    options.extent = extent_;
    options.radius_tiles = kEditViewRadiusTiles;
    options.aim = crosshair_;
    options.terrain = terrain_.get();
    options.terrain_bake = bake_.get();
    options.scenery = plants_;
    options.beacons = beacons_;
    // No unit, so no radar, no instrument, no store, no verdict: the HUD of a battle has nothing
    // to say about a still world.
    options.show_ship_gauge = false;
    options.show_ledger = false;
    options.show_outcome = false;
    options.show_radar_mesh = false;
    // G53: the world map in the bottom-left corner (the one place the editor's HUD leaves free:
    // its notice and menu hang from the TOP-left), with where he is and where he looks.
    options.show_world_map = true;
    options.map_follows_camera = true;
    return options;
}

std::optional<EditAim> MapEditor::aim() const {
    if (!crosshair_.has_value()) {
        return std::nullopt;
    }
    const game::SceneOptions scene_options = options();
    const game::Pick hit = game::pick(*world_, scene_options, crosshair_->x, crosshair_->y);
    if (!hit.has_tile() || hit.tile_x >= parsed_.map.width || hit.tile_y >= parsed_.map.height) {
        return std::nullopt;
    }
    const game::RayPoint point
        = game::ray_point(flyer_.camera, extent_, crosshair_->x, crosshair_->y,
                          hit.distance_tiles * game::kMetresPerTile);
    const int corner_x = static_cast<int>(std::lround(point.x / game::kMetresPerTile));
    const int corner_y = static_cast<int>(std::lround(point.z / game::kMetresPerTile));
    return EditAim{hit.tile_x, hit.tile_y,
                   Corner{std::clamp(corner_x, 0, parsed_.map.width - 1),
                          std::clamp(corner_y, 0, parsed_.map.height - 1)}};
}

bool MapEditor::warned_first(std::string_view warning) {
    if (!unsaved_ || message_ == warning) {
        return false;
    }
    message_ = warning;
    return true;
}

bool MapEditor::warning_stands() const noexcept {
    return message_ == kDiscardWarning || message_ == kQuitWarning;
}

void MapEditor::now_unsaved() {
    unsaved_ = true;
    if (warning_stands()) {
        message_.clear(); // it was about fewer edits than there now are
    }
}

void MapEditor::key(const input::KeyEvent& key, EditRequest& request) {
    if (flyer_.key(key)) {
        return;
    }
    if (!key.pressed) {
        return;
    }
    if (key.ctrl && key.scancode == input::kKeyS) {
        (void)save();
        return;
    }
    // The two ways out that drop his edits (G159), each with its own sentence. A key held down is
    // ONE press: its auto-repeat must not answer the warning it just raised.
    if (key.scancode == input::kKeyEscape) {
        if (!key.repeat && !warned_first(kDiscardWarning)) {
            request = EditRequest::DiscardAndPlay;
        }
        return;
    }
    if (key.ctrl && key.scancode == input::kKeyQ) {
        if (!key.repeat && !warned_first(kQuitWarning)) {
            request = EditRequest::Quit;
        }
        return;
    }
    if (key.scancode == input::kKeyF12) {
        if (save().ok) {
            request = EditRequest::Play;
        }
        return;
    }
    if (key.scancode == input::kKeyM && !key.ctrl) {
        tool_ = EditTool::Smooth;
        return;
    }
    if (key.scancode == input::kKeyP && !key.ctrl) {
        tool_ = EditTool::Scenery;
        return;
    }
    if (key.scancode == input::kKeyTab) {
        // The next stop of the cycle -- NONE, then the six kinds (Shift: the one before) -- and the
        // plant brush in hand with it.
        turn_plant(plant_kind_, plant_none_, key.shift ? -1 : 1);
        tool_ = EditTool::Scenery;
        return;
    }
    const bool wider = key.scancode == input::kKeyRightBracket || key.scancode == input::kKeyEquals;
    const bool narrower
        = key.scancode == input::kKeyLeftBracket || key.scancode == input::kKeyMinus;
    if (wider || narrower) {
        radius_ = std::clamp(radius_ + (wider ? 1 : -1), kBrushRadiusMin, kBrushRadiusMax);
        return;
    }
    if (key.scancode >= input::kKey1 && key.scancode < input::kKey1 + 6 && !key.ctrl) {
        tool_ = static_cast<EditTool>(key.scancode - input::kKey1);
        return;
    }
    // 7 FLAT, 8 ROUGH, 9 RIDGE, 0 CRATER: the kind, and the paint brush in hand with it.
    if (!key.ctrl
        && ((key.scancode >= input::kKey1 + 6 && key.scancode <= input::kKey1 + 8)
            || key.scancode == input::kKey0)) {
        constexpr std::array<world::Terrain, 4> kinds{world::Terrain::Flat, world::Terrain::Rough,
                                                      world::Terrain::Ridge,
                                                      world::Terrain::Crater};
        terrain_kind_ = kinds.at(key.scancode == input::kKey0
                                     ? 3U
                                     : static_cast<std::size_t>(key.scancode - input::kKey1 - 6));
        tool_ = EditTool::Terrain;
    }
}

void MapEditor::fly(const input::InputFrame& hands, float seconds) {
    flyer_.fly(hands, seconds, seed_, parsed_.map.width, parsed_.map.height, kEditViewRadiusTiles);
}

Corner MapEditor::centre(const EditAim& at) const noexcept {
    return tool_ == EditTool::Terrain || tool_ == EditTool::Scenery ? Corner{at.tile_x, at.tile_y}
                                                                    : at.corner;
}

bool MapEditor::brush_at(const Corner& corner, bool left, int step) {
    if (tool_ == EditTool::Scenery) {
        // ERASING, the whole disc at once: the right button, or the left with NONE in hand.
        // Planting never comes here -- it drips (`drip`). `corner` is the TILE (`centre`).
        return remove_scenery_brush(parsed_.map, corner.x, corner.y, radius_) > 0;
    }
    if (tool_ == EditTool::Terrain) {
        return left && paint_terrain(parsed_.map, corner.x, corner.y, radius_, terrain_kind_) > 0;
    }
    if (tool_ == EditTool::Ground) {
        return raise_ground(parsed_.map, corner.x, corner.y, radius_, (left ? 1 : -1) * step) > 0;
    }
    if (tool_ == EditTool::Smooth) {
        return left && smooth_ground(parsed_.map, corner.x, corner.y, radius_) > 0;
    }
    return left && tool_ == EditTool::Flatten
           && flatten_ground(parsed_.map, corner.x, corner.y, radius_, flatten_height_) > 0;
}

bool MapEditor::plants(input::MouseButton button) const noexcept {
    return tool_ == EditTool::Scenery && button == input::MouseButton::Left && !plant_none_;
}

PlantDrip& MapEditor::start_drip(Stroke& held) {
    held.plant = plant_kind_;
    held.next = held.held + plant_drip_seconds(radius_);
    return held.drip.emplace(plant_drip(radius_, drips_++));
}

void MapEditor::drip(Stroke& held, PlantDrip& going) {
    if (going.radius != radius_ || held.plant != plant_kind_) {
        (void)start_drip(
            held); // another brush: its own order, and a whole interval before its first
        return;
    }
    if (held.held < held.next) {
        return;
    }
    const std::optional<EditAim> at = aim();
    const float interval = plant_drip_seconds(radius_);
    bool changed = false;
    for (int beats = 0; held.held >= held.next; ++beats) {
        if (beats == kEditRepeatsPerFrameMax) {
            held.next = held.held + interval;
            break;
        }
        // A beat over a full disc (or off the map) passes with nothing planted: none are saved up.
        held.next += interval;
        changed = (at.has_value()
                   && drip_scenery(parsed_.map, plant_kind_, going, at->tile_x, at->tile_y))
                  || changed;
    }
    if (changed) {
        scenery_edited();
    }
}

void MapEditor::scenery_edited() {
    plants_ = scenery_plants(parsed_.map);
    now_unsaved();
}

void MapEditor::edited(bool ground) {
    if (tool_ == EditTool::Scenery) {
        scenery_edited();
        return;
    }
    if (ground) {
        ground_changed();
    }
    // Built again from the document: a spawn's beacon, a pool, and the pools the seed lays on
    // ground that has just changed shape.
    world_changed();
    now_unsaved();
}

void MapEditor::click(const input::Click& click) {
    if (!click.pressed) {
        if (stroke_.has_value() && stroke_->button == click.button) {
            stroke_.reset();
        }
        return;
    }
    if (click.button == input::MouseButton::Middle) {
        return;
    }
    const std::optional<EditAim> at = aim();
    if (!at.has_value()) {
        message_ = "the crosshair is not on the map";
        return;
    }
    const bool left = click.button == input::MouseButton::Left;
    const Corner corner = centre(*at);
    std::string said;
    bool changed = false;
    switch (tool_) {
    case EditTool::Terrain:
        if (!left) {
            terrain_kind_ = parsed_.map.terrain[parsed_.map.index(corner.x, corner.y)];
            message_ = "ground type " + terrain_name(terrain_kind_);
            return;
        }
        [[fallthrough]];
    case EditTool::Smooth:
        if (!left) {
            return; // nothing for the right button to do
        }
        [[fallthrough]];
    case EditTool::Ground:
    case EditTool::Flatten:
        if (tool_ == EditTool::Flatten && !left) {
            flatten_height_ = corner_height(parsed_.map, corner.x, corner.y);
            message_ = "flatten height " + std::to_string(flatten_height_);
            return;
        }
        changed = brush_at(corner, left, step(click.shift, click.ctrl));
        // The press applies at once; holding it on is a stroke (`stroke`).
        stroke_ = Stroke{click.button, click.shift, click.ctrl};
        break;
    case EditTool::Scenery:
        // The press acts at once -- ONE plant, or the whole disc erased -- and holding it on is a
        // stroke: the plants drip (`drip`), an eraser repeats at the ground brushes' pace.
        stroke_ = Stroke{click.button, click.shift, click.ctrl};
        if (plants(click.button)) {
            changed
                = drip_scenery(parsed_.map, plant_kind_, start_drip(*stroke_), corner.x, corner.y);
            if (!changed) {
                said = "every tile under the brush already carries a plant";
            }
        } else {
            changed = brush_at(corner, left, 0);
            if (!changed) {
                said = "no plant under the brush at tile " + std::to_string(corner.x) + " "
                       + std::to_string(corner.y);
            }
        }
        break;
    case EditTool::PlayerSpawn:
    case EditTool::EnemySpawn:
        if (!left) {
            return;
        }
        said = place_spawn(parsed_.map, tool_ == EditTool::PlayerSpawn ? "player" : "enemy",
                           at->tile_x, at->tile_y);
        changed = said.empty();
        break;
    case EditTool::Pool: {
        const MapDoc before = parsed_.map;
        adopt_seed_pools();
        said = left ? add_pool(parsed_.map, at->tile_x, at->tile_y)
                    : remove_pool(parsed_.map, at->tile_x, at->tile_y);
        changed = said.empty();
        if (!changed) {
            parsed_.map = before; // a refusal changes nothing, not even the adoption
        } else if (parsed_.map.pools.empty()) {
            said = "no pools: this map says it has none";
        }
        break;
    }
    }
    message_ = said;
    if (changed) {
        edited(tool_ == EditTool::Ground || tool_ == EditTool::Flatten || tool_ == EditTool::Smooth
               || tool_ == EditTool::Terrain);
    }
}

void MapEditor::stroke() {
    if (!stroke_.has_value()) {
        return;
    }
    Stroke& held = *stroke_;
    const bool left = held.button == input::MouseButton::Left;
    if (tool_ != EditTool::Ground && tool_ != EditTool::Scenery
        && !((tool_ == EditTool::Flatten || tool_ == EditTool::Terrain || tool_ == EditTool::Smooth)
             && left)) {
        stroke_.reset(); // the tool changed under the button: the stroke is over
        return;
    }
    // A press that planted only ever plants, and one that did not never starts to: the plant tool
    // (or its NONE) taken up or put down under the button ends the stroke, until the next press.
    if (held.drip.has_value() != plants(held.button)) {
        stroke_.reset();
        return;
    }
    if (held.drip.has_value()) {
        drip(held, *held.drip);
        return;
    }
    if (held.held < held.next) {
        return;
    }
    const std::optional<EditAim> at = aim();
    const int brush_step = step(held.shift, held.ctrl);
    bool changed = false;
    if (!held.repeating) {
        // The stroke starts where the brush is when the repeat does: the look inside the delay
        // painted nothing, and paints nothing now.
        held.repeating = true;
        if (at.has_value()) {
            held.last = centre(*at);
        }
    } else if (at.has_value()) {
        // THE DRAG: a dab every `spacing` corners along the way from where it last applied, so a
        // brush moved faster than the repeat still lays an unbroken stroke.
        const int spacing = std::max(1, radius_);
        const Corner here = centre(*at);
        const int dx = here.x - held.last.x;
        const int dy = here.y - held.last.y;
        const int span = std::max(std::abs(dx), std::abs(dy));
        if (span >= spacing) {
            const Corner from = held.last;
            for (int along = spacing; along <= span; along += spacing) {
                const float t = static_cast<float>(along) / static_cast<float>(span);
                held.last
                    = Corner{from.x + static_cast<int>(std::lround(static_cast<float>(dx) * t)),
                             from.y + static_cast<int>(std::lround(static_cast<float>(dy) * t))};
                changed = brush_at(held.last, left, brush_step) || changed;
            }
            held.next = held.held + kEditRepeatSeconds; // a dab just landed: the clock restarts
        }
    }
    // THE REPEAT, standing still or not: the brush again where it now is.
    for (int repeats = 0; held.held >= held.next; ++repeats) {
        if (repeats == kEditRepeatsPerFrameMax) {
            held.next = held.held + kEditRepeatSeconds;
            break;
        }
        held.next += kEditRepeatSeconds;
        if (at.has_value()) {
            held.last = centre(*at);
            changed = brush_at(held.last, left, brush_step) || changed;
        }
    }
    if (changed) {
        edited(true); // (a plant stroke is told apart inside: no ground moved)
    }
}

EditRequest MapEditor::frame(const input::InputFrame& hands, game::Extent extent, float seconds) {
    extent_ = extent;
    EditRequest request = EditRequest::Stay;
    for (const input::KeyEvent& key : hands.keys) {
        this->key(key, request);
        if (request != EditRequest::Stay) {
            return request;
        }
    }
    if (hands.wheel != 0) {
        // G78: the wheel turns whatever the brush in hand paints. Wheel up is the next kind (as TAB
        // is), wheel down the one before, both wrapping; the tools that paint no kind keep the
        // flatten height, as ever.
        const auto turn = [&](std::size_t now, std::size_t count) {
            const long long moved
                = (static_cast<long long>(now) + hands.wheel) % static_cast<long long>(count);
            return static_cast<std::size_t>(moved < 0 ? moved + static_cast<long long>(count)
                                                      : moved);
        };
        if (tool_ == EditTool::Scenery) {
            turn_plant(plant_kind_, plant_none_, hands.wheel);
        } else if (tool_ == EditTool::Terrain) {
            terrain_kind_
                = static_cast<world::Terrain>(turn(static_cast<std::size_t>(terrain_kind_),
                                                   static_cast<std::size_t>(world::kTerrainCount)));
        } else {
            flatten_height_ = std::clamp(
                flatten_height_ + (hands.wheel * step(flyer_.held.shift, flyer_.held.ctrl)),
                world::kMinHeight, world::kMaxHeight);
        }
    }
    fly(hands, seconds);
    crosshair_ = game::aim_from(hands, extent);
    if (stroke_.has_value()) {
        stroke_->held += seconds; // the button was down for the whole of the frame just gone
    }
    for (const input::Click& click : hands.clicks) {
        this->click(click);
    }
    stroke();
    return request;
}

MapSave MapEditor::save() {
    MapSave saved = save_map_file(parsed_, path_);
    if (saved.ok) {
        unsaved_ = false;
        message_ = "saved " + path_.string();
    } else {
        message_ = "not saved: " + saved.error;
    }
    return saved;
}

std::string MapEditor::status_line(const std::optional<EditAim>& at) const {
    // Words and digits the HUD font has (no comma, no slash).
    // The plant tool names what a click will do beside it: `PLANT NONE` erases, `PLANT BUSH`
    // plants.
    const std::string tool = tool_ == EditTool::Scenery
                                 ? tool_name(tool_) + " " + plant_name(current_plant())
                                 : tool_name(tool_);
    std::string status = "EDIT  " + word(tool, 13) + "BRUSH " + num(radius_, 4);
    if (tool_ == EditTool::Terrain) {
        status += "  PAINT " + terrain_name(terrain_kind_);
    } else if (tool_ == EditTool::Scenery) {
        status += "  PLANTS " + num(static_cast<int>(plants_.size()), 4);
    } else if (tool_ != EditTool::Smooth) {
        status += "  STEP " + num(step(flyer_.held.shift, flyer_.held.ctrl), 4);
    }
    if (at.has_value()) {
        // G91: the number he types into a script is the one a file holds. A spawn, a pool, a plant
        // and a paint act on the TILE (the one the crosshair is over, 0-based, as the file writes
        // it); only the height brushes act on a lattice CORNER (the nearest, which is a tile
        // further on in each axis when the crosshair is past the tile's middle). Each tool reads
        // the one it acts on -- and BOTH now carry the offset from each base, because he reads
        // those numbers while editing HEIGHT as well as while placing a spawn.
        const bool by_tile = tool_ == EditTool::Terrain || tool_ == EditTool::Scenery
                             || tool_ == EditTool::PlayerSpawn || tool_ == EditTool::EnemySpawn
                             || tool_ == EditTool::Pool;
        const int x = by_tile ? at->tile_x : at->corner.x;
        const int y = by_tile ? at->tile_y : at->corner.y;
        // The label is padded to ONE width for both tools, and every number is right-aligned in a
        // fixed field, so a value losing a digit never slides the fields after it.
        status += "  " + word(by_tile ? "TILE" : "CORNER", 6) + num(x) + num(y);
        // G93: the same position as a script's relative points name it -- tiles FROM each base, the
        // number to write under [script.points.of.human] / [script.points.of.alien]. A side the map
        // gives no spawn has no base to measure from: that half is left out, never a number
        // measured from somewhere else.
        const std::array<std::optional<sim::BaseTile>, 2> bases = map_bases(parsed_.map);
        const std::array<const char*, 2> sides{"HUMAN", "ALIEN"};
        for (std::size_t side = 0; side < 2; ++side) {
            const std::optional<sim::BaseTile> base = bases.at(side);
            if (base.has_value()) {
                status += std::string("  ") + sides.at(side) + num(x - base->x) + num(y - base->y);
            }
        }
        if (!by_tile) {
            status += "  HEIGHT" + num(corner_height(parsed_.map, at->corner.x, at->corner.y));
        }
        status += "  GROUND "
                  + terrain_name(parsed_.map.terrain[parsed_.map.index(at->tile_x, at->tile_y)]);
    }
    if (unsaved_) {
        status += "  UNSAVED";
    }
    if (warning_stands()) {
        // The readout fills a 1280 px line by itself, and a warning past its end is not one.
        return message_ + "  " + status;
    }
    if (!message_.empty()) {
        status += "  -- " + message_;
    }
    return status;
}

game::Scene MapEditor::scene() {
    game::SceneOptions scene_options = options();
    const std::optional<EditAim> at = aim();
    // The brush where the crosshair meets the ground: the square of corners it can reach, as the
    // deploy grid draws a footprint -- the corners on its lines are the corners a click moves.
    // A placement tool shows the one tile it would place on, red where it would be refused.
    std::vector<game::SceneryPlant> shown;
    if (at.has_value()) {
        const bool brush
            = tool_ == EditTool::Ground || tool_ == EditTool::Flatten || tool_ == EditTool::Smooth;
        if (tool_ == EditTool::Scenery) {
            // THE PREVIEW: what a click will leave standing -- the ONE plant a press will stand, on
            // the tile and in the pose it will have (the next gesture's own order, and
            // `scenery_pose` is a pure function of the tile), or the disc cleared -- inside the
            // brush's own square of tiles, red where the click would change nothing (every tile
            // already carries a plant, or there is none under the brush to clear). While the brush
            // DRIPS only what stands is drawn, so each plant is seen to appear.
            // (only the size and the plants matter to the brush: no copy of the ground per frame)
            MapDoc after;
            after.width = parsed_.map.width;
            after.height = parsed_.map.height;
            after.scenery = parsed_.map.scenery;
            bool changes = false;
            if (plant_none_) {
                changes = remove_scenery_brush(after, at->tile_x, at->tile_y, radius_) > 0;
            } else {
                PlantDrip coming = plant_drip(radius_, drips_);
                changes = drip_scenery(after, plant_kind_, coming, at->tile_x, at->tile_y);
            }
            if (!stroke_.has_value() || !stroke_->drip.has_value()) {
                shown = scenery_plants(after);
                scene_options.scenery = shown;
            }
            scene_options.deploy_preview
                = game::DeployPreview{sim::Footprint{at->tile_x - radius_, at->tile_y - radius_,
                                                     (2 * radius_) + 1, (2 * radius_) + 1},
                                      changes};
        } else if (tool_ == EditTool::Terrain) {
            // The tiles the paint reaches: the brush's own disc, outlined as its bounding square of
            // tiles, in the kind's colour -- what is about to be laid, seen before the click.
            game::DeployPreview preview{sim::Footprint{at->tile_x - radius_, at->tile_y - radius_,
                                                       (2 * radius_) + 1, (2 * radius_) + 1},
                                        true};
            preview.tint = terrain_preview_colour(terrain_kind_);
            scene_options.deploy_preview = preview;
        } else if (brush) {
            scene_options.deploy_preview
                = game::DeployPreview{sim::Footprint{at->corner.x - radius_, at->corner.y - radius_,
                                                     2 * radius_, 2 * radius_},
                                      true};
        } else {
            const bool solid = parsed_.map.solid[parsed_.map.index(at->tile_x, at->tile_y)] != 0;
            scene_options.deploy_preview
                = game::DeployPreview{sim::Footprint{at->tile_x, at->tile_y, 1, 1}, !solid};
        }
    }
    std::string status = status_line(at);
    scene_options.notice = status;
    const std::vector<game::MenuRow> menu
        = edit_menu_rows(tool_, radius_, flatten_height_, terrain_kind_, current_plant());
    scene_options.show_menu = true;
    scene_options.menu = &menu;
    return game::build_scene(*world_, scene_options);
}

} // namespace protekt::app
