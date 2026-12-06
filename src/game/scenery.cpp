#include "protekt/game/scenery.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "protekt/math/math.hpp"

namespace protekt::game {

namespace {

using math::Vec3;

constexpr std::array<std::string_view, kSceneryKindCount> kKindNames{"tree",  "rock", "shrub",
                                                                     "grass", "bush", "thicket"};

// ---- a tiny deterministic hash: the same plant is the same plant everywhere ------------------

[[nodiscard]] std::uint64_t mix(std::uint64_t value) noexcept {
    value += 0x9E3779B97F4A7C15ULL;
    value = (value ^ (value >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    value = (value ^ (value >> 27U)) * 0x94D049BB133111EBULL;
    return value ^ (value >> 31U);
}

/// A number in [0, 1) from three integers and a salt.
[[nodiscard]] float unit_hash(std::int64_t a, std::int64_t b, std::uint64_t salt) noexcept {
    const std::uint64_t h
        = mix(mix(static_cast<std::uint64_t>(a) * 0x100000001B3ULL ^ static_cast<std::uint64_t>(b))
              ^ salt);
    return static_cast<float>(h >> 40U) / static_cast<float>(1U << 24U);
}

// ---- vector helpers ---------------------------------------------------------------------------

[[nodiscard]] Vec3 sub(const Vec3& a, const Vec3& b) noexcept {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
[[nodiscard]] Vec3 scaled(const Vec3& a, float s) noexcept {
    return {a[0] * s, a[1] * s, a[2] * s};
}
[[nodiscard]] Vec3 lerp(const Vec3& a, const Vec3& b, float t) noexcept {
    return {a[0] + ((b[0] - a[0]) * t), a[1] + ((b[1] - a[1]) * t), a[2] + ((b[2] - a[2]) * t)};
}

struct Triangle {
    Vec3 a;
    Vec3 b;
    Vec3 c;
};

/// One flat-shaded triangle: its normal is the face's, turned to point AWAY from `inside` (a point
/// the surface wraps around, or the side a thin blade should face), so a winding the builder got
/// backwards still lights the right way round.
void emit(std::vector<SceneVertex>& out, const Triangle& t, const Vec3& colour_a,
          const Vec3& colour_b, const Vec3& colour_c, const Vec3& facing_from) {
    Vec3 normal = math::normalise(math::cross(sub(t.b, t.a), sub(t.c, t.a)));
    const Vec3 middle = scaled(math::add(math::add(t.a, t.b), t.c), 1.0F / 3.0F);
    if (math::dot(normal, sub(middle, facing_from)) < 0.0F) {
        normal = scaled(normal, -1.0F);
    }
    const auto push = [&](const Vec3& position, const Vec3& colour) {
        SceneVertex v;
        v.position = position;
        v.colour = colour;
        v.normal = normal;
        out.push_back(v);
    };
    push(t.a, colour_a);
    push(t.b, colour_b);
    push(t.c, colour_c);
}

// ---- the lumpy solid: an icosphere with its vertices pushed in and out ------------------------

/// The 20 faces of an icosahedron on the unit sphere, each split in four `subdivisions` times.
[[nodiscard]] std::vector<Triangle> icosphere(int subdivisions) {
    const float phi = (1.0F + std::sqrt(5.0F)) / 2.0F;
    std::vector<Vec3> v{{-1, phi, 0}, {1, phi, 0}, {-1, -phi, 0}, {1, -phi, 0},
                        {0, -1, phi}, {0, 1, phi}, {0, -1, -phi}, {0, 1, -phi},
                        {phi, 0, -1}, {phi, 0, 1}, {-phi, 0, -1}, {-phi, 0, 1}};
    for (Vec3& p : v) {
        p = math::normalise(p);
    }
    constexpr std::array<std::array<int, 3>, 20> kFaces{
        {{0, 11, 5},  {0, 5, 1},  {0, 1, 7},  {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4},
         {11, 10, 2}, {10, 7, 6}, {7, 1, 8},  {3, 9, 4},  {3, 4, 2},   {3, 2, 6}, {3, 6, 8},
         {3, 8, 9},   {4, 9, 5},  {2, 4, 11}, {6, 2, 10}, {8, 6, 7},   {9, 8, 1}}};
    std::vector<Triangle> faces;
    faces.reserve(kFaces.size() * 4U); // room for the first split
    for (const auto& f : kFaces) {
        faces.push_back({v.at(static_cast<std::size_t>(f[0])), v.at(static_cast<std::size_t>(f[1])),
                         v.at(static_cast<std::size_t>(f[2]))});
    }
    for (int level = 0; level < subdivisions; ++level) {
        std::vector<Triangle> next;
        next.reserve(faces.size() * 4U);
        for (const Triangle& t : faces) {
            const Vec3 ab = math::normalise(math::add(t.a, t.b));
            const Vec3 bc = math::normalise(math::add(t.b, t.c));
            const Vec3 ca = math::normalise(math::add(t.c, t.a));
            next.push_back({t.a, ab, ca});
            next.push_back({t.b, bc, ab});
            next.push_back({t.c, ca, bc});
            next.push_back({ab, bc, ca});
        }
        faces = std::move(next);
    }
    return faces;
}

struct Blob {
    Vec3 centre;
    Vec3 radii;       ///< half-extents along x, y, z: a squashed or stretched sphere
    int subdivisions; ///< 0 is 20 triangles, 1 is 80
    float lumpiness;  ///< how far a vertex moves along its radius, as a fraction of it
    std::uint64_t salt;
    Vec3 low;  ///< the colour at the blob's bottom...
    Vec3 high; ///< ...and at its top
};

/// A lumpy solid. The displacement of a vertex is a hash of its place on the unit sphere, so the
/// faces that share a corner agree on where it is and the surface has no cracks.
void emit_blob(std::vector<SceneVertex>& out, const Blob& blob) {
    const auto place = [&](const Vec3& on_sphere) {
        const auto key
            = [](float c) { return static_cast<std::int64_t>(std::lround(c * 4096.0F)); };
        const float lump = 1.0F
                           + (blob.lumpiness
                              * ((2.0F
                                  * unit_hash(key(on_sphere[0]) * 7919 + key(on_sphere[2]),
                                              key(on_sphere[1]), blob.salt))
                                 - 1.0F));
        return Vec3{blob.centre[0] + (on_sphere[0] * blob.radii[0] * lump),
                    blob.centre[1] + (on_sphere[1] * blob.radii[1] * lump),
                    blob.centre[2] + (on_sphere[2] * blob.radii[2] * lump)};
    };
    int face = 0;
    for (const Triangle& t : icosphere(blob.subdivisions)) {
        const Triangle p{place(t.a), place(t.b), place(t.c)};
        // Colour from height up the blob, with a small per-face change so no two faces match.
        const float middle = (t.a[1] + t.b[1] + t.c[1]) / 3.0F;
        const float shade = 0.9F + (0.2F * unit_hash(face, 31, blob.salt));
        const Vec3 colour = scaled(lerp(blob.low, blob.high, 0.5F + (0.5F * middle)), shade);
        emit(out, p, colour, colour, colour, blob.centre);
        ++face;
    }
}

/// A thin blade: a triangle from two base points to a tip, the base darker than the tip.
void emit_blade(std::vector<SceneVertex>& out, const Vec3& foot, float width, float height,
                float bearing, float lean, const Vec3& base_colour, const Vec3& tip_colour) {
    const float dx = std::cos(bearing);
    const float dz = std::sin(bearing);
    const Vec3 left{foot[0] - (dz * width), foot[1], foot[2] + (dx * width)};
    const Vec3 right{foot[0] + (dz * width), foot[1], foot[2] - (dx * width)};
    const Vec3 tip{foot[0] + (dx * lean), foot[1] + height, foot[2] + (dz * lean)};
    // Faces away from the middle of the tuft and a little up, so the lit side is the outer one.
    emit(out, {left, right, tip}, base_colour, base_colour, tip_colour,
         {foot[0] - dx, foot[1] - 0.6F, foot[2] - dz});
}

/// A tapered prism: `sides` quads from a base ring to a top ring (the top may be offset, so a
/// trunk can lean). Faces point away from the axis through the base ring's middle.
void emit_trunk(std::vector<SceneVertex>& out, int sides, float base_radius, float top_radius,
                float base_y, float top_y, float lean_x, float lean_z, const Vec3& base_colour,
                const Vec3& top_colour, std::uint64_t salt) {
    for (int i = 0; i < sides; ++i) {
        const float a0 = 2.0F * math::kPi * static_cast<float>(i) / static_cast<float>(sides);
        const float a1 = 2.0F * math::kPi * static_cast<float>(i + 1) / static_cast<float>(sides);
        const Vec3 b0{base_radius * std::cos(a0), base_y, base_radius * std::sin(a0)};
        const Vec3 b1{base_radius * std::cos(a1), base_y, base_radius * std::sin(a1)};
        const Vec3 t0{lean_x + (top_radius * std::cos(a0)), top_y,
                      lean_z + (top_radius * std::sin(a0))};
        const Vec3 t1{lean_x + (top_radius * std::cos(a1)), top_y,
                      lean_z + (top_radius * std::sin(a1))};
        const float shade = 0.85F + (0.3F * unit_hash(i, 5, salt));
        const Vec3 bc = scaled(base_colour, shade);
        const Vec3 tc = scaled(top_colour, shade);
        const Vec3 axis{0.0F, 0.5F * (base_y + top_y), 0.0F};
        emit(out, {b0, b1, t1}, bc, bc, tc, axis);
        emit(out, {b0, t1, t0}, bc, tc, tc, axis);
    }
}

// ---- the kinds --------------------------------------------------------------------------------

/// TREE: a tapering seven-sided trunk with a slight lean (14 triangles) under a crown of four
/// lumpy blobs -- a broad main mass, two lower side masses and a small top -- each coloured dark
/// green at the bottom to light at the top. 3 x 80 + 20 + 14 = 274 triangles. About 5 m tall and
/// 3 m across.
[[nodiscard]] std::vector<SceneVertex> build_tree() {
    std::vector<SceneVertex> out;
    emit_trunk(out, 7, 0.28F, 0.13F, -0.15F, 3.0F, 0.10F, 0.06F, {0.30F, 0.20F, 0.12F},
               {0.42F, 0.30F, 0.19F}, 11);
    const Vec3 low{0.10F, 0.27F, 0.09F};
    const Vec3 high{0.36F, 0.56F, 0.15F};
    emit_blob(out, {{0.0F, 3.7F, 0.0F}, {1.40F, 1.15F, 1.40F}, 1, 0.17F, 101, low, high});
    emit_blob(out, {{0.75F, 2.95F, 0.30F}, {1.00F, 0.80F, 1.00F}, 1, 0.20F, 102, low, high});
    emit_blob(out, {{-0.60F, 3.05F, -0.50F}, {0.95F, 0.80F, 0.95F}, 1, 0.20F, 103, low, high});
    emit_blob(out, {{0.10F, 4.65F, -0.10F},
                    {0.75F, 0.70F, 0.75F},
                    0,
                    0.15F,
                    104,
                    {0.14F, 0.33F, 0.10F},
                    {0.42F, 0.62F, 0.18F}});
    return out;
}

/// ROCK: a boulder and two smaller stones, each a lumpy solid squashed flat and sunk into the
/// ground so it sits rather than floats. Grey-brown, lighter on top. 80 + 80 + 20 = 180 triangles.
/// About 1.6 m across and 0.7 m high.
[[nodiscard]] std::vector<SceneVertex> build_rock() {
    std::vector<SceneVertex> out;
    const Vec3 low{0.33F, 0.31F, 0.28F};
    const Vec3 high{0.58F, 0.55F, 0.50F};
    emit_blob(out, {{0.0F, 0.20F, 0.0F}, {0.80F, 0.52F, 0.65F}, 1, 0.28F, 201, low, high});
    emit_blob(out, {{0.85F, 0.10F, 0.30F}, {0.42F, 0.30F, 0.36F}, 1, 0.30F, 202, low, high});
    emit_blob(out, {{-0.60F, 0.06F, -0.55F}, {0.30F, 0.22F, 0.28F}, 0, 0.30F, 203, low, high});
    return out;
}

/// SHRUB: three overlapping lumpy olive-green mounds (3 x 20 triangles) with nine blades of grass
/// leaning out from the foot of it. 60 + 9 = 69 triangles. About 1.1 m across and 0.9 m high.
[[nodiscard]] std::vector<SceneVertex> build_shrub() {
    std::vector<SceneVertex> out;
    const Vec3 low{0.13F, 0.26F, 0.08F};
    const Vec3 high{0.40F, 0.50F, 0.17F};
    emit_blob(out, {{0.0F, 0.42F, 0.0F}, {0.55F, 0.42F, 0.55F}, 0, 0.18F, 301, low, high});
    emit_blob(out, {{0.45F, 0.30F, 0.20F}, {0.38F, 0.30F, 0.38F}, 0, 0.18F, 302, low, high});
    emit_blob(out, {{-0.35F, 0.28F, -0.30F}, {0.36F, 0.30F, 0.36F}, 0, 0.18F, 303, low, high});
    for (int i = 0; i < 9; ++i) {
        const float bearing = 2.0F * math::kPi * (static_cast<float>(i) + 0.4F) / 9.0F;
        const float ring = 0.55F + (0.25F * unit_hash(i, 1, 311));
        emit_blade(out, {ring * std::cos(bearing), 0.0F, ring * std::sin(bearing)}, 0.06F,
                   0.45F + (0.30F * unit_hash(i, 2, 311)), bearing, 0.22F, {0.20F, 0.34F, 0.10F},
                   {0.52F, 0.62F, 0.22F});
    }
    return out;
}

/// GRASS: a tuft of fourteen blades, each one triangle leaning outward from a small ring, dark at
/// the root and yellow-green at the tip. 14 triangles. About 0.6 m across and 0.7 m high -- meant
/// to be placed in numbers.
[[nodiscard]] std::vector<SceneVertex> build_grass() {
    std::vector<SceneVertex> out;
    for (int i = 0; i < 14; ++i) {
        const float bearing = 2.0F * math::kPi * (static_cast<float>(i) + 0.5F) / 14.0F
                              + (0.3F * unit_hash(i, 3, 401));
        const float ring = 0.06F + (0.20F * unit_hash(i, 4, 401));
        emit_blade(out, {ring * std::cos(bearing), 0.0F, ring * std::sin(bearing)}, 0.045F,
                   0.40F + (0.35F * unit_hash(i, 5, 401)), bearing,
                   0.05F + (0.22F * unit_hash(i, 6, 401)), {0.16F, 0.30F, 0.08F},
                   {0.60F, 0.68F, 0.26F});
    }
    return out;
}

/// BUSH (G49b): dense, lumpy and WIDER THAN TALL, a mass that fills in to the ground: a broad
/// main mound (80 triangles), five smaller mounds round its foot and one on its shoulder (6 x 20),
/// in a blue-leaning green so it does not read as the olive shrub. 80 + 120 = 200 triangles.
/// About 2.2 m across and 1.5 m high: its smallest drawn size (x0.92) stands over a mortar bike's
/// drawn top (1.21 m over the ground) -- see docs/SCENERY.md.
[[nodiscard]] std::vector<SceneVertex> build_bush() {
    std::vector<SceneVertex> out;
    const Vec3 low{0.06F, 0.20F, 0.10F};
    const Vec3 high{0.27F, 0.52F, 0.21F};
    emit_blob(out, {{0.0F, 0.68F, 0.0F}, {1.05F, 0.76F, 0.95F}, 1, 0.13F, 501, low, high});
    constexpr std::array<std::array<float, 5>, 5> kSkirt{{{0.85F, 0.30F, 0.35F, 0.50F, 0.40F},
                                                          {0.30F, 0.35F, 0.85F, 0.52F, 0.42F},
                                                          {-0.55F, 0.28F, 0.75F, 0.48F, 0.38F},
                                                          {-0.85F, 0.32F, -0.20F, 0.50F, 0.40F},
                                                          {0.15F, 0.30F, -0.85F, 0.55F, 0.42F}}};
    std::uint64_t salt = 502;
    for (const auto& m : kSkirt) {
        emit_blob(out, {{m[0], m[1], m[2]}, {m[3], m[4], m[3]}, 0, 0.20F, salt++, low, high});
    }
    emit_blob(out, {{-0.20F, 1.12F, 0.10F}, {0.55F, 0.42F, 0.50F}, 0, 0.18F, 510, low, high});
    return out;
}

/// THICKET (G49b): the tall, wide, tangled one -- a very dark green mass of three big mounds
/// (80 each), four lumps on its crown (4 x 20) and eight dead brown twigs poking out of the top
/// (8 x 1): 240 + 80 + 8 = 328 triangles. About 3.4 m across and 2.1 m high: its smallest drawn
/// size (x0.92) stands over a tank's drawn top (1.55 m over the ground) -- see docs/SCENERY.md.
[[nodiscard]] std::vector<SceneVertex> build_thicket() {
    std::vector<SceneVertex> out;
    const Vec3 low{0.04F, 0.15F, 0.08F};
    const Vec3 high{0.19F, 0.41F, 0.17F};
    emit_blob(out, {{0.0F, 0.98F, 0.0F}, {1.45F, 0.98F, 1.30F}, 1, 0.13F, 601, low, high});
    emit_blob(out, {{1.05F, 0.75F, 0.35F}, {0.95F, 0.78F, 0.95F}, 1, 0.16F, 602, low, high});
    emit_blob(out, {{-0.95F, 0.72F, -0.40F}, {0.95F, 0.76F, 0.90F}, 1, 0.16F, 603, low, high});
    constexpr std::array<std::array<float, 4>, 4> kCrown{{{0.55F, 1.55F, 0.15F, 0.55F},
                                                          {-0.60F, 1.50F, -0.25F, 0.55F},
                                                          {0.10F, 1.58F, -0.65F, 0.50F},
                                                          {-0.10F, 1.52F, 0.70F, 0.50F}}};
    std::uint64_t salt = 604;
    for (const auto& c : kCrown) {
        emit_blob(out, {{c[0], c[1], c[2]}, {c[3], 0.40F, c[3]}, 0, 0.20F, salt++, low, high});
    }
    for (int i = 0; i < 8; ++i) {
        const float bearing = 2.0F * math::kPi * (static_cast<float>(i) + 0.3F) / 8.0F;
        const float ring = 0.35F + (0.9F * unit_hash(i, 1, 611));
        emit_blade(out, {ring * std::cos(bearing), 1.55F, ring * std::sin(bearing)}, 0.04F,
                   0.30F + (0.25F * unit_hash(i, 2, 611)), bearing, 0.30F, {0.25F, 0.17F, 0.10F},
                   {0.40F, 0.30F, 0.18F});
    }
    return out;
}

[[nodiscard]] const std::array<std::vector<SceneVertex>, kSceneryKindCount>& meshes() {
    static const std::array<std::vector<SceneVertex>, kSceneryKindCount> built{
        build_tree(), build_rock(), build_shrub(), build_grass(), build_bush(), build_thicket()};
    return built;
}

} // namespace

std::string_view scenery_kind_name(SceneryKind kind) noexcept {
    return kKindNames.at(static_cast<std::size_t>(kind));
}

std::optional<SceneryKind> scenery_kind_from_name(std::string_view name) noexcept {
    for (std::size_t i = 0; i < kKindNames.size(); ++i) {
        if (kKindNames.at(i) == name) {
            return static_cast<SceneryKind>(i);
        }
    }
    return std::nullopt;
}

std::string scenery_blocking_text(std::uint8_t blocking) {
    std::string text;
    const auto add = [&](std::uint8_t bit, const char* name) {
        if ((blocking & bit) != 0U) {
            text += (text.empty() ? "" : ",");
            text += name;
        }
    };
    add(kBlockVehicles, "vehicles");
    add(kBlockBolts, "bolts");
    add(kBlockRadar, "radar");
    return text.empty() ? "none" : text;
}

bool parse_scenery_blocking(std::string_view text, std::uint8_t& blocking) {
    if (text == "none") {
        blocking = 0U;
        return true;
    }
    std::uint8_t found = 0U;
    while (!text.empty()) {
        const std::size_t comma = text.find(',');
        const std::string_view word = text.substr(0, comma);
        const std::uint8_t bit = word == "vehicles" ? kBlockVehicles
                                 : word == "bolts"  ? kBlockBolts
                                 : word == "radar"  ? kBlockRadar
                                                    : std::uint8_t{0};
        if (bit == 0U || (found & bit) != 0U) {
            return false;
        }
        found = static_cast<std::uint8_t>(found | bit);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        if (comma != std::string_view::npos && text.empty()) {
            return false; // a trailing comma
        }
    }
    if (found == 0U) {
        return false; // the empty string
    }
    blocking = found;
    return true;
}

SceneryPose scenery_pose(const SceneryPlant& plant) noexcept {
    const auto kind = static_cast<std::uint64_t>(plant.kind);
    const std::uint64_t salt = 0xA5A5U + kind;
    const float jitter_x = unit_hash(plant.x, plant.y, salt + 1);
    const float jitter_y = unit_hash(plant.x, plant.y, salt + 2);
    const float turn = unit_hash(plant.x, plant.y, salt + 3);
    const float size = unit_hash(plant.x, plant.y, salt + 4);
    constexpr std::array<std::pair<float, float>, kSceneryKindCount> kSizes{
        {{0.85F, 1.25F},
         {0.70F, 1.40F},
         {0.80F, 1.25F},
         {0.80F, 1.30F},
         // The two bushes vary little: the SMALLEST one must still stand over the vehicle it hides.
         {0.92F, 1.12F},
         {0.92F, 1.12F}}};
    const auto [smallest, largest] = kSizes.at(static_cast<std::size_t>(plant.kind));
    return SceneryPose{static_cast<float>(plant.x) + 0.5F + (0.7F * (jitter_x - 0.5F)),
                       static_cast<float>(plant.y) + 0.5F + (0.7F * (jitter_y - 0.5F)),
                       (2.0F * math::kPi * turn)
                           + (static_cast<float>(plant.turned & 3) * 0.5F * math::kPi),
                       smallest + ((largest - smallest) * size)};
}

std::span<const SceneVertex> scenery_mesh(SceneryKind kind) {
    return meshes().at(static_cast<std::size_t>(kind));
}

std::size_t scenery_triangles(SceneryKind kind) { return scenery_mesh(kind).size() / 3U; }

} // namespace protekt::game
