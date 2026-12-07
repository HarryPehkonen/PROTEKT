#version 450
layout(location = 0) in vec3 v_colour;
layout(location = 1) in vec2 v_uv;
layout(location = 2) in float v_alpha;
layout(location = 3) in float v_fog;
layout(location = 4) in vec3 v_normal;
layout(location = 0) out vec4 out_colour;

layout(set = 0, binding = 0) uniform sampler2D u_texture;

// The fog's colour (the sky's horizon ring) and the light, pushed by the renderer after the vertex
// stage's matrix. The sun direction is a unit vector toward the sun; the floor is the light of a
// normal square away from it. They come from the map's time of day (`DayLook` in time_of_day.hpp),
// whose noon is the game's original constants (kSunDirection, kShadeFloor): the sun's colour is
// white, the moon throws nothing and the exposure is one, so noon is the old expression exactly.
// G50: the sun's colour (it sets to black at night), the moon's light and direction, and the
// exposure. All 128 bytes the Vulkan minimum guarantees are in use now (64 of them the matrix).
layout(push_constant) uniform Light {
    layout(offset = 64) vec3 u_fog_colour;
    layout(offset = 76) float u_shade_floor;
    layout(offset = 80) vec3 u_sun_direction;
    layout(offset = 92) float u_exposure;
    layout(offset = 96) vec3 u_sun_colour;
    layout(offset = 108) float u_moon_light;
    layout(offset = 112) vec3 u_moon_direction;
};

// Texture times vertex light: the per-face shading, selection tints and reticle all live in the
// vertex colour and keep working on top of any texture. Against the all-white texture this is an
// identity (x * 1.0 is exact), which is what keeps the frame unchanged. The alpha comes straight
// from the vertex, and 1 makes the blend below a no-op -- so world geometry and every HUD plate
// drawn at alpha 1 stay exactly as they were, and only the panel faces that ask for it blend.
// The distance fog is mixed in AFTER the texture, so the texel's darkening cannot crush it. With
// v_fog at 0 mix() returns the surface exactly, so unfogged geometry is the old expression.
// THE LIGHT, from the normal: the half-Lambert ramp of `face_light` in scene.cpp, which is the
// same expression -- a normal square to the sun is 1, one square away is the floor. The normal is
// the smoothed vertex normal, interpolated across the triangle and renormalised, which is what
// makes a faceted hull read as a curved surface. A vertex with no normal (all zero: the sky, the
// HUD, the particles) is not lit and keeps its colour exactly, so nothing but the lit world changes.
// G50: the sun's term is tinted by the sun's colour, the moon adds its own half-Lambert term, and
// the lot is scaled by the exposure. At noon the colour is (1,1,1), the moon is 0 and the exposure
// is 1, and each of those is exact in floating point, so the lit colour is the old one bit for bit.
// An unlit vertex (no normal) is not exposed either: the sky and the HUD do not dim at night.
vec3 surface_light() {
    float length_squared = dot(v_normal, v_normal);
    if (length_squared <= 0.0) {
        return vec3(1.0);
    }
    vec3 normal = v_normal * inversesqrt(length_squared);
    float facing = clamp(dot(normal, u_sun_direction), -1.0, 1.0);
    float moon_facing = clamp(dot(normal, u_moon_direction), -1.0, 1.0);
    vec3 sun = ((1.0 - u_shade_floor) * (0.5 + (0.5 * facing))) * u_sun_colour;
    float moon = u_moon_light * (0.5 + (0.5 * moon_facing));
    return (vec3(u_shade_floor) + sun + vec3(moon)) * u_exposure;
}

void main() {
    vec3 surface = texture(u_texture, v_uv).rgb * v_colour * surface_light();
    out_colour = vec4(mix(surface, u_fog_colour, v_fog), v_alpha);
}
