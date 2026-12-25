#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "protekt/app/fly_camera.hpp"
#include "protekt/app/map_edit.hpp"
#include "protekt/app/map_file.hpp"
#include "protekt/game/scene.hpp"
#include "protekt/game/terrain_bake.hpp"
#include "protekt/game/terrain_cache.hpp"
#include "protekt/input/input.hpp"
#include "protekt/sim/sim.hpp"

namespace protekt::app {

/// THE EDIT MODE (G21). Harri, 2026-11-22: "a Minecraft-like editor where I can go up and down in
/// elevation at will ... left-click elevates and right-click lowers the ground ... Of course no
/// enemies would be present in edit mode. I could even designate spawn points for both sides,
/// biometal pools, whatever."
///
/// A STILL WORLD. The map's ground is installed as the world (`world::install_ground`) and drawn by
/// the game's own renderer, with a `sim::Sim` built from the map that has NO UNITS AT ALL -- no
/// enemies, no tank, no litter -- and is NEVER STEPPED: its tick stays 0. It exists only so the
/// scene builder and the picker have the world they read, and so the pools the game would play are
/// the pools the mode shows. Nothing of a battle exists here, so nothing of a battle can be saved.
///
/// A FREE CAMERA, starting high over the map's south edge looking north and down, so a hill never
/// hides what is behind it: the mouse looks, W/A/S/D fly level along the view, E rises and Q sinks,
/// Shift held flies three times as fast. The eye never goes below `kEditEyeClearanceMetres` over
/// the ground under it.
///
/// THE TOOLS, on the number keys; the crosshair is the brush, as it is the gun in a battle:
///   1 GROUND   left click RAISES, right click LOWERS the corners under the brush, with a falloff
///              (`raise_ground`): 8 height units (a quarter metre) at the centre per click, Shift
///              32 (a metre), Ctrl 1. HELD, it keeps going and paints where the crosshair goes
///              (`kEditRepeatDelaySeconds`).
///   2 FLATTEN  left click SETS every corner under the brush to the chosen height
///              (`flatten_ground`), and held paints a pad as GROUND does; right click PICKS UP the
///              height of the corner under the crosshair as the chosen height. The wheel nudges the
///              chosen height by 8 a notch (Shift 32, Ctrl 1) in every tool that paints no kind;
///              with 6 or P in hand (G78) the wheel turns the kind instead: up is the next, down
///              the one before, wrapping, as TAB does for plants.
///   3 PLAYER SPAWN, 4 ENEMY SPAWN  left click moves that side's spawn to the tile (`place_spawn`).
///   5 POOL     left click puts a pool on the tile, right click takes one off (`add_pool`,
///              `remove_pool`).
///   6 GROUND TYPE  left click PAINTS the tiles under the brush with the chosen kind
///   (`paint_terrain`),
///              and held paints along the drag as GROUND does; right click PICKS UP the kind of the
///              tile under the crosshair. 7 FLAT, 8 ROUGH, 9 RIDGE, 0 CRATER choose the kind (and
///              take the tool in hand). The preview is the brush's square drawn in the kind's own
///              colour (`terrain_preview_colour`), the HUD and the menu name the kind (G44).
///   P PLANT   (G49b, G129) left click STANDS ONE plant of the chosen kind on a free tile
///              under the brush (the very disc and the very radius the ground tools read; a tile
///              that already carries a plant is passed over, so never doubled); HELD, it DRIPS
///              (G160): one more each `plant_drip_seconds` -- 0.25 s in a 5-wide brush, sooner in a
///              wider one -- in an order shuffled anew each press, wherever the crosshair is, until
///              the disc is full. Right click ERASES every plant under the brush at once
///              (`remove_scenery_brush`). TAB chooses the next stop of the cycle (Shift+TAB the one
///              before; the WHEEL turns it too, G78): NONE, tree, rock, shrub, grass, bush,
///              thicket. With NONE chosen a LEFT click erases as the right does; the HUD and the
///              menu read `PLANT NONE` or `PLANT <kind>`. BEFORE THE CLICK what it will leave
///              standing is drawn -- the one plant, on the very tile and in the very pose it will
///              have -- inside the brush's square of tiles, which is red where the click would
///              change nothing; while it drips only what stands is drawn. A held ERASER keeps the
///              ground brushes' cadence (G25). A plant is drawn and nothing else: it may go on any
///              tile, solid or not.
///   M SMOOTH  (G74) left click takes the edge off the ground under the brush (`smooth_ground`);
///              HELD, it keeps going: one pass at the press, then one a `kEditRepeatSeconds` (10 a
///              second) after `kEditRepeatDelaySeconds` -- on the clock, never per frame -- so
///              hovering longer takes out more of the sharp edges, strongest at the brush's centre
///              and easing to nothing at its rim, which never grows. Right click does nothing. The
///              preview is the brush's square, as GROUND's.
///   [ and ], or - and =   the brush radius, 0..8 corners (`kBrushRadiusMin`..`kBrushRadiusMax`),
///              2 to start.
///
/// SAVING is the round trip's own (`save_map_file`) -- one writer, its refusals inherited: a file
/// with a comment after `[map]` is refused, and nothing is written. Ctrl+S saves. F12 saves and,
/// only if the save was kept, LEAVES into a fresh battle on the file as it now is on disk. Escape
/// DISCARDS (G159): it leaves into the same fresh battle and writes nothing, so the map is as it
/// was last saved. Ctrl+Q ends the program. With edits unsaved the first press of either only says
/// what the next press of THAT key will do, and a second does it.
///
/// THE POOLS THE SEED LAYS. A map with no `[[pool]]` plays the seed's pools (G20), and the mode
/// shows those. The first pool he places or takes off on such a map writes the seed's pools down
/// first, so the ones he can see do not vanish when one more is added. Taking the LAST pool off
/// leaves a map that SAYS NONE (G29, `MapDoc::no_pools`, `pools = "none"` in the file): it plays
/// with no pools and the seed's are not written back -- absence is not emptiness. On such a map a
/// left click names one pool (and only it), and a right click is refused "there is no pool".
enum class EditTool : std::uint8_t {
    Ground,
    Flatten,
    PlayerSpawn,
    EnemySpawn,
    Pool,
    Terrain,
    Scenery, ///< G49b: the plant brush (P)
    Smooth   ///< G74: the smoothing brush (M)
};

/// What a frame of the edit mode asks of the loop that runs it.
enum class EditRequest : std::uint8_t {
    Stay,           ///< keep editing
    Quit,           ///< Ctrl+Q: leave the game
    Play,           ///< F12, and the save was kept: leave into a battle on the saved file
    DiscardAndPlay, ///< Escape (G159): leave into a battle on the file as it is, the edits dropped
};

/// What the first press of each exit says over unsaved edits (G159): two exits, two sentences.
inline constexpr std::string_view kDiscardWarning
    = "unsaved edits: CTRL S saves them, ESC again discards them and returns to the game";
inline constexpr std::string_view kQuitWarning
    = "unsaved edits: CTRL S saves them, CTRL Q again discards them and ends the program";

/// How far the edit mode draws, in tiles about the camera: the whole of a 64-tile map from any edge
/// of it. The fog is total at the meshed rim (`game::fog_far_metres`), so this is also what keeps
/// the far side of the map out of the haze -- a battle's 40 hides half of it from up high. The cost
/// is (2 * 64 + 1)^2 tiles of mesh against a battle's (2 * 40 + 1)^2: the mode has no units, no
/// sim and no frame rate to hold.
inline constexpr int kEditViewRadiusTiles = 64;

// The free camera's pace and clearance are `FlyCamera`'s (fly_camera.hpp), shared with the watch.
/// Where the camera starts: this high over the map's highest corner, at its south edge, looking
/// north this far down.
inline constexpr float kEditStartAboveMetres = 30.0F;
inline constexpr float kEditStartPitch = -0.75F;

/// THE HELD BRUSH (G25). A ground brush -- GROUND either button, FLATTEN's left -- whose button is
/// held past `kEditRepeatDelaySeconds` repeats the same brush (tool, radius, and the step the press
/// chose) every `kEditRepeatSeconds` after that, at wherever the crosshair NOW is; and while it
/// repeats, a brush that has moved `max(1, radius)` corners since it last applied applies again
/// along the way, so a fast drag paints an unbroken stroke rather than a row of dabs. Inside the
/// delay nothing repeats and a drag paints nothing: a tap that jiggles is still one tap.
inline constexpr float kEditRepeatDelaySeconds = 0.30F;
inline constexpr float kEditRepeatSeconds = 0.10F;
/// A stalled frame does not dump a second of repeats on one spot.
inline constexpr int kEditRepeatsPerFrameMax = 3;

/// The beacon colours: `protekt-map draw`'s spawn discs, green for the player and red the enemy.
inline constexpr math::Vec3 kEditPlayerSpawnColour{0.15F, 0.85F, 0.25F};
inline constexpr math::Vec3 kEditEnemySpawnColour{0.9F, 0.15F, 0.12F};

/// G44: the word the HUD and the menu use for a ground type (in the HUD font's own letters), and
/// the colour its preview grid is drawn in: four colours apart enough to tell at a glance, none of
/// them the green or red the placement tools use for "allowed" and "refused".
[[nodiscard]] std::string terrain_name(world::Terrain kind);
[[nodiscard]] math::Vec3 terrain_preview_colour(world::Terrain kind) noexcept;

/// Where the crosshair meets the ground: the TILE it is over (what a placement names) and the
/// lattice CORNER nearest the point it hits (what a brush is centred on).
struct EditAim {
    int tile_x{};
    int tile_y{};
    Corner corner{};
};

class MapEditor {
public:
    /// Opens `parsed` -- read from `path`, which is where a save writes -- with the world seed
    /// `seed` (the map's own unless the command line named another). Installs the map's ground as
    /// the world for as long as the editor lives.
    MapEditor(MapParse parsed, std::filesystem::path path, std::uint64_t seed);
    /// Draw the map lit as `time_of_day` (nothing, the map's own). Looking only: never saved.
    void look_as(std::optional<game::TimeOfDay> time_of_day) { look_as_ = time_of_day; }
    ~MapEditor();
    MapEditor(const MapEditor&) = delete;
    MapEditor& operator=(const MapEditor&) = delete;
    MapEditor(MapEditor&&) = delete;
    MapEditor& operator=(MapEditor&&) = delete;

    /// One frame of hands: the keys, the look, the flight (`seconds` of it) and the clicks, in that
    /// order, so a click goes where the crosshair is after this frame's look.
    EditRequest frame(const input::InputFrame& hands, game::Extent extent, float seconds);

    /// The picture of the mode as it now stands, at the extent the last frame was given.
    [[nodiscard]] game::Scene scene();

    /// Saves through `save_map_file`. On success the edits are no longer unsaved.
    MapSave save();

    /// Where the crosshair meets the ground now, if it does.
    [[nodiscard]] std::optional<EditAim> aim() const;

    /// The HUD's one status line, as `scene()` shows it now (the tool, the brush, and where the
    /// crosshair is).
    [[nodiscard]] std::string status_line() const { return status_line(aim()); }

    [[nodiscard]] const MapDoc& doc() const noexcept { return parsed_.map; }
    [[nodiscard]] const sim::Sim& world() const noexcept { return *world_; }
    [[nodiscard]] const game::Camera& camera() const noexcept { return flyer_.camera; }
    [[nodiscard]] EditTool tool() const noexcept { return tool_; }
    [[nodiscard]] int radius() const noexcept { return radius_; }
    [[nodiscard]] int flatten_height() const noexcept { return flatten_height_; }
    [[nodiscard]] world::Terrain terrain_kind() const noexcept { return terrain_kind_; }
    [[nodiscard]] game::SceneryKind plant_kind() const noexcept { return plant_kind_; }
    /// The plant cycle's stop: the kind in hand, or none at all (`NONE`).
    [[nodiscard]] std::optional<game::SceneryKind> current_plant() const noexcept {
        return plant_none_ ? std::nullopt : std::optional<game::SceneryKind>{plant_kind_};
    }
    /// G129: `NONE` is chosen in the plant cycle: a left click ERASES instead of planting.
    [[nodiscard]] bool plant_none() const noexcept { return plant_none_; }
    [[nodiscard]] bool unsaved() const noexcept { return unsaved_; }
    /// What the last action said ("saved ...", a refusal); empty when it said nothing.
    [[nodiscard]] std::string_view message() const noexcept { return message_; }

    /// Puts the camera somewhere: a test or a capture that must look at a given patch, and (G73)
    /// the eye he leaves the battle with. The view is the free camera's -- world up, whatever the
    /// hull's was -- and the flight floor is the lower of `kEditEyeClearanceMetres` and the
    /// clearance the eye comes in with, so the first frame does not lift it.
    void place_camera(const game::Camera& camera);

    /// G77: the start the battle's eye gives the editor. It keeps the eye's PLACE on the map (x, z)
    /// and its HEADING (yaw); the HEIGHT and the PITCH are the editor's own start (the highest
    /// corner of the map plus `kEditStartAboveMetres`, looking down at `kEditStartPitch`), so the
    /// camera is over the highest ground anywhere -- never below the terrain under it -- and a hill
    /// never hides what is behind it. Roll is the free camera's (none), and the flight floor stays
    /// `kEditEyeClearanceMetres`.
    void start_over(const game::Camera& battle_eye);

private:
    MapParse parsed_;
    std::filesystem::path path_;
    std::uint64_t seed_;
    std::unique_ptr<sim::Sim> world_;
    std::unique_ptr<game::TerrainCache> terrain_;
    /// The baked ground (G47b). It OUTLIVES `terrain_`, which is remade on every edit: the bake
    /// checks its tiles against the new cache and rebuilds only the ones the edit changed.
    std::unique_ptr<game::TerrainBake> bake_{std::make_unique<game::TerrainBake>()};
    /// The map's scenery as the scene is told of it (G49a): shown in the edit view so a map's
    /// plants are seen where they stand. The plant brush (G49b) changes the document and this is
    /// made again from it.
    std::vector<game::SceneryPlant> plants_{};
    game::SceneryKind plant_kind_{game::SceneryKind::Bush};
    bool plant_none_{false}; ///< G129: the cycle's first stop, `NONE`: left click erases
    FlyCamera flyer_{};      ///< the camera and its keys (G98: one flyer, the watch's too)
    game::Extent extent_{1280, 720};
    std::optional<game::Aim> crosshair_{};
    EditTool tool_{EditTool::Ground};
    int radius_{kBrushRadiusDefault};
    int flatten_height_{0};
    world::Terrain terrain_kind_{world::Terrain::Rough};
    bool unsaved_{false};
    /// What the last action said. A warning about unsaved edits is armed exactly while it stands
    /// here, where he can read it (`warned_first`).
    std::string message_{};
    std::vector<game::TileBeacon> beacons_{};
    /// A brush whose button is down (G25): which button, the step its press chose, how long it has
    /// been held, when it next repeats, and where it last applied once repeating. A press that
    /// PLANTS carries its drip too (G160): the order it goes in and the kind it plants, `next`
    /// being when the next plant falls. It lives and dies with the stroke, so nothing of it is left
    /// to fire later: the release, another press, and a change of tool all end it.
    struct Stroke {
        input::MouseButton button{input::MouseButton::Left};
        bool shift{};
        bool ctrl{};
        float held{};
        float next{kEditRepeatDelaySeconds};
        bool repeating{};
        Corner last{};
        std::optional<PlantDrip> drip{};
        game::SceneryKind plant{};
    };
    std::optional<Stroke> stroke_{};
    /// How many drips there have been: the seed of the next one's order, so each press has its own
    /// and the preview knows the one that is coming.
    std::uint64_t drips_{};

    [[nodiscard]] game::SceneOptions options() const;
    /// G50: the time of day to DRAW, in place of the map's own (`--time-of-day`). For looking only:
    /// the document keeps its own value, and so does a save.
    std::optional<game::TimeOfDay> look_as_{};
    /// True when leaving would drop edits and `warning` was not already on the screen: it is now,
    /// and the exit waits for a second press. Anything said in its place takes it back.
    bool warned_first(std::string_view warning);
    /// One of the two warnings is what the line says now.
    [[nodiscard]] bool warning_stands() const noexcept;
    /// The document changed: it is unsaved, and a warning about the edits before this one is over.
    void now_unsaved();
    void key(const input::KeyEvent& key, EditRequest& request);
    void fly(const input::InputFrame& hands, float seconds);
    void click(const input::Click& click);
    /// The held brush's frame: its repeats and its drag, once past the delay.
    void stroke();
    /// Whether `button` stands plants as the editor now is: the plant tool, a kind in hand, left.
    [[nodiscard]] bool plants(input::MouseButton button) const noexcept;
    /// Gives `held` a fresh drip of the brush in hand, its next plant a whole interval away.
    PlantDrip& start_drip(Stroke& held);
    /// The held plant brush's frame (G160): a plant for each interval gone by. `going` is the
    /// stroke's own drip.
    void drip(Stroke& held, PlantDrip& going);
    /// One application of the brush in hand (ground, or the plant eraser) at `corner`, the document
    /// only; true if it changed. The caller installs the changed ground once for however many it
    /// made.
    bool brush_at(const Corner& corner, bool left, int step);
    /// The document's ground changed: install it, rebuild the world, and mark the edit unsaved.
    void edited(bool ground);
    /// The ground changed: install it again, and forget the memo of the old one.
    void ground_changed();
    /// A plant was placed or erased: the scene's list is made again from the document. No ground
    /// moved and no pool or spawn, so the still world is NOT rebuilt.
    void scenery_edited();
    /// The pools or spawns changed: build the still world and the beacons again.
    void world_changed();
    /// A map naming no pool plays the seed's; before the first pool edit, write those down.
    void adopt_seed_pools();
    [[nodiscard]] int step(bool shift, bool ctrl) const noexcept;
    /// What the brush in hand is centred on: the TILE under the crosshair for the ground-type
    /// brush (a tile's letter), the nearest CORNER for the height brushes.
    [[nodiscard]] Corner centre(const EditAim& at) const noexcept;
    [[nodiscard]] std::string status_line(const std::optional<EditAim>& at) const;
};

/// G49b: the kind's name in the HUD font's own letters ("BUSH", "THICKET").
[[nodiscard]] std::string plant_name(game::SceneryKind kind);
/// G129: the same for the plant cycle's stops: a kind, or `NONE` (no kind: a click erases).
[[nodiscard]] std::string plant_name(std::optional<game::SceneryKind> kind);

/// The rows the edit mode's left menu draws: the seven tools (the one in hand marked `>`), the
/// brush, and the three ways out. A pure function of the editor's state.
[[nodiscard]] std::vector<game::MenuRow> edit_menu_rows(EditTool tool, int radius,
                                                        int flatten_height, world::Terrain kind,
                                                        std::optional<game::SceneryKind> plant);

} // namespace protekt::app
