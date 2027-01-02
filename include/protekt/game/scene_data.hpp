#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

/// Plain data the game builds and the renderer consumes. The game owns these definitions so the
/// layers below the renderer never include it.
namespace protekt::game {

struct Extent {
    std::uint32_t width{};
    std::uint32_t height{};
};

/// The inset of the bottom-left panel corner, in pixels of a 720-high frame. The radar and the
/// world map both live in that corner and swap places in it, so they share one margin rather than
/// each carrying its own.
inline constexpr float kPanelMarginPixels = 24.0F;

/// One vertex of a scene: position in world metres, a colour (the surface's UNLIT colour where it
/// has a normal), an alpha, a texture coordinate, a fog amount and a normal. The layout is part of
/// the contract because the vertex buffer is uploaded verbatim. The fragment stage multiplies the
/// texel at (u, v) by the colour and outputs the alpha, so a quad drawn with an alpha under 1
/// blends with whatever is already behind it. Alpha defaults to 1, so every existing caller is
/// unchanged and every world triangle stays opaque.
struct SceneVertex {
    std::array<float, 3> position{};
    std::array<float, 3> colour{};
    float alpha{1.0F};
    float u{};
    float v{};
    /// How much of the distance fog covers this vertex, 0..1 (`fog_amount`). The fragment shader
    /// mixes the fog colour in AFTER the texture; 0 is the old expression exactly.
    float fog{};
    /// The surface's outward unit normal, for the fragment stage's light (AP). All zero means "not
    /// lit by a normal": the sky, every HUD plate, the particles and the shadows keep exactly the
    /// colour they carry, so the zero default leaves every existing caller as it was.
    std::array<float, 3> normal{};
};

/// G49a: ONE PLANT OF A KIND, as the GPU reads it per instance: where it stands (world metres, x
/// east, y up, z north), how far it is turned about the up axis (radians), its size multiplier, and
/// its fog amount (0..1, the same `fog_amount` a vertex carries, taken at the plant's foot). Six
/// floats, uploaded verbatim as the instance-rate vertex stream.
struct SceneryInstance {
    float x{};
    float y{};
    float z{};
    float yaw{};
    float scale{1.0F};
    float fog{};
};

/// G49a: EVERY PLANT OF ONE KIND: the kind's mesh (model space, built once and kept by the game --
/// a view, not a copy) and where each instance stands. The renderer draws a batch with ONE
/// instanced draw call, however many plants it holds.
struct SceneryBatch {
    std::span<const SceneVertex> mesh{};
    std::vector<SceneryInstance> instances{};
};

/// G50: THE LIGHT the lit surfaces are drawn with, in the fragment stage's own terms. Built from a
/// `DayLook`; the light and the sun disc read the same direction.
struct SceneLight {
    std::array<float, 3> sun_direction{};
    std::array<float, 3> sun_colour{};
    std::array<float, 3> moon_direction{};
    float moon_light{};
    float ambient{};
    float exposure{};
};

/// G52a: HOW MANY LAMPS THE FRAGMENT STAGE CAN SEE AT ONCE. Eight: a convoy's worth of headlights
/// plus a flash or two, at a cost the shader pays per pixel per lamp (docs/FRAMECOST.md). The
/// shader's `MAX_LIGHTS` is this number, and the uniform block is 16 + 64 x this bytes of the
/// 16 KiB Vulkan guarantees, so raising it is a one-line change in both places.
inline constexpr std::size_t kMaxSceneLights = 8;

/// G52a: ONE LAMP, in the world's metres: a point, or a SPOT when `cos_outer` is above -1. The
/// game lists EVERY lamp it has (a headlight per vehicle, later a flash, a fire, a rocket's
/// exhaust); the renderer picks the `kMaxSceneLights` nearest the eye (`pick_lamps`, lamps.hpp).
/// A look and only a look: the sim never sees one, and a lamp casts no shadow (there is no shadow
/// map), so it lights through a wall.
struct SceneLamp {
    std::array<float, 3> position{};
    std::array<float, 3> axis{0.0F, 0.0F, 1.0F}; ///< unit vector the spot points along
    /// The cone: full strength inside `cos_inner`, none outside `cos_outer`, a smooth fall between.
    /// A `cos_outer` of -1 or less is a POINT lamp that shines every way.
    float cos_outer{-1.0F};
    float cos_inner{-1.0F};
    std::array<float, 3> colour{1.0F, 1.0F, 1.0F};
    float intensity{1.0F}; ///< added to the surface's light (1 is a surface lit as bright as noon)
    float radius{10.0F};   ///< metres; the light is exactly zero from here out
    /// G198: a LINE of light, when over 0 (point lamps only): it shines from every point between
    /// `position` and `position + axis * length`, so a surface is lit by the nearest of them. 0 is
    /// the lamp at `position` it always was.
    float length{0.0F};
    /// Who owns it (a unit's id for a headlight), so the nearest-N pick can stay with the lamps
    /// it chose last frame rather than flicker between two at nearly the same distance.
    std::uint32_t id{};
    /// G69: a flash (a muzzle's, an impact's) rather than a lamp that stays. The pick gives these
    /// their own few places (`kMaxFlashLamps`, lamps.hpp) and never lets them crowd out the rest.
    bool transient{false};
    /// G198: the light of a repair beam. The pick serves these first (`kMaxBeamLamps`, lamps.hpp),
    /// or eight parked headlights nearer the eye would leave a beam that lights nothing.
    bool beam{false};
};

/// G198: a run of `Scene::vertices` that GLOWS: `count` vertices from `first`, whole triangles.
/// The renderer leaves it out of the world's draw and adds it afterwards as light: unshaded (the
/// night does not dim it), brightest where the surface faces the eye, hidden by what stands in
/// front of it and hiding nothing itself. Its normals are read as directions, never lit.
struct GlowRun {
    std::size_t first{};
    std::size_t count{};
};

/// A frame's worth of geometry, already in world space, plus whose camera it is.
struct Scene {
    std::vector<SceneVertex> vertices;       ///< triples: three vertices per triangle
    std::array<float, 16> view_projection{}; ///< column-major, what GLSL's mat4 expects
    /// How many of the leading vertices are the WORLD (sky, terrain, units, effects); the rest are
    /// the HUD. The renderer smooths the world's edges and draws the HUD after, so no panel, glyph,
    /// dot or reticle is ever softened. The default means everything is world, which is what a
    /// hand-built scene with no HUD wants. Both lists are triples, so a boundary is a multiple
    /// of 3.
    std::size_t world_vertex_count{SIZE_MAX};
    /// What the distance fog fades TO: the climate's horizon (`fog_colour`). Absent on a hand-built
    /// scene, which the renderer fogs with the original sky horizon.
    std::optional<std::array<float, 3>> fog_colour{};
    /// G50: the light of the map's time of day. Absent on a hand-built scene, which the renderer
    /// lights with the original noon (`kSunDirection`, `kShadeFloor`).
    std::optional<SceneLight> light{};
    /// G49a: the SCENERY, one batch per kind that has a plant in view, drawn in the world pass
    /// after `vertices` and before the filter. Never part of `vertices` (so never part of the
    /// terrain's bake and never smoothed with it). Empty draws nothing, so a scene that never heard
    /// of it is byte-identical to what it was.
    std::vector<SceneryBatch> scenery{};
    /// G52a: the lamps, every one the game has (the renderer keeps the nearest `kMaxSceneLights`),
    /// and where the eye is, which "nearest" is measured from. Empty draws exactly the frame there
    /// was before there were lamps.
    std::vector<SceneLamp> lights{};
    std::array<float, 3> eye{};
    /// G198: the runs of the world's vertices that glow, in list order. Empty draws exactly the
    /// frame there was before anything did.
    std::vector<GlowRun> glows{};
};

/// The radar's wireframe grid pitch in tiles, for RADAR3D-2: 2 gives a 41x41 grid of tile corners
/// for the 40-tile radius (3,280 segments before clipping) and reads as BZ2's density at 1280.
/// It lives in this lowest game header rather than beside the mesh in `radar.hpp` because BOTH
/// sides need it: `radar_mesh` defaults to it, and `SceneOptions` (scene.hpp) offers it as a dial,
/// priced in `protekt-meshcost`. `scene.hpp` may not include `radar.hpp` -- `nav_marks.hpp`
/// includes `scene.hpp` and `radar.hpp` includes `nav_marks.hpp`, so putting the constant here is
/// what keeps that triangle of headers from closing.
inline constexpr int kRadarMeshStepTiles = 2;

} // namespace protekt::game
