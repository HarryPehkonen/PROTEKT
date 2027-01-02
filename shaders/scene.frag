#version 450
layout(location = 0) in vec3 v_colour;
layout(location = 1) in vec2 v_uv;
layout(location = 2) in float v_alpha;
layout(location = 3) in float v_fog;
layout(location = 4) in vec3 v_normal;
layout(location = 5) in vec3 v_world;
layout(location = 0) out vec4 out_colour;

layout(set = 0, binding = 0) uniform sampler2D u_texture;

// The fog's colour (the sky's horizon ring) and the light, pushed by the renderer after the vertex
// stage's matrix. The sun direction is a unit vector toward the sun; the floor is the light of a
// normal square away from it. They come from the map's time of day (`DayLook` in time_of_day.hpp),
// whose noon is the game's original constants (kSunDirection, kShadeFloor): the sun's colour is
// white, the moon throws nothing and the exposure is one, so noon is the old expression exactly.
// G50: the sun's colour (it sets to black at night), the moon's light and direction, and the
// exposure. All 128 bytes the Vulkan minimum guarantees are in use now (64 of them the matrix).
// G52a: THE LIGHT LIST. Up to MAX_LIGHTS lamps (points, or spots with a cone), picked per frame by
// the renderer and read here from a uniform block (the push constants below are full). The count
// comes first, so an empty list costs one compare per pixel. Each lamp is four vec4s (std140):
//   position_radius   xyz the lamp in world metres, w the radius -- the light is EXACTLY zero from there out
//   axis_cos_outer    xyz the unit axis a spot points along, w the cosine of its outer edge (<= -1: a point lamp)
//   colour_intensity  rgb the colour, w the intensity, added to the surface's light (1 = as bright as noon)
//   cone              x the cosine of the cone's inner edge (full strength inside it); y the length of a
//                     LINE of light (G198: it runs from the position along the axis; 0 is a point); zw spare
// MAX_LIGHTS is kMaxSceneLights (scene_data.hpp); the two move together.
const int MAX_LIGHTS = 8;
struct Lamp {
    vec4 position_radius;
    vec4 axis_cos_outer;
    vec4 colour_intensity;
    vec4 cone;
};
layout(set = 0, binding = 1, std140) uniform Lamps {
    uvec4 u_lamp_count; // x: how many of the lamps below are live
    Lamp u_lamps[MAX_LIGHTS];
    vec4 u_eye;         // G198: xyz where the eye is, for the glow
};

// G198: THE GLOW. The same stage, built a second time with GLOW true, draws a run that is light and
// not a surface (`Scene::glows`): the repair beam. The renderer fills these from the block of
// `kRepairBeam...` constants in scene.hpp, which says what each does; nothing is tuned here.
layout(constant_id = 0) const bool GLOW = false;
layout(constant_id = 1) const float GLOW_GAIN = 1.0;
layout(constant_id = 2) const float GLOW_CORE = 0.0;
layout(constant_id = 3) const float GLOW_SOFTNESS = 1.0;
layout(constant_id = 4) const float GLOW_BODY = 0.0;
layout(constant_id = 5) const float GLOW_FOG_SHARE = 1.0;
layout(constant_id = 6) const float GLOW_CORE_TIGHTNESS = 1.0;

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
// G52a: what the lamps add to a lit surface. Each lamp: the half-Lambert ramp of the surface to the
// lamp (the sun's own ramp, so a surface facing away is dark), a window that falls smoothly to
// exactly zero at the radius (so a lamp cannot reach across the map and never pops at the edge), and
// for a spot a smooth edge between its inner and outer cone. NO SHADOW: a lamp lights through a wall.
vec3 lamp_light(vec3 normal) {
    vec3 sum = vec3(0.0);
    for (uint i = 0u; i < u_lamp_count.x; ++i) {
        Lamp lamp = u_lamps[i];
        vec3 to_lamp = lamp.position_radius.xyz - v_world;
        if (lamp.cone.y > 0.0) { // a line: the nearest point of it is what lights this surface
            to_lamp += lamp.axis_cos_outer.xyz
                       * clamp(-dot(to_lamp, lamp.axis_cos_outer.xyz), 0.0, lamp.cone.y);
        }
        float radius = lamp.position_radius.w;
        float distance_squared = dot(to_lamp, to_lamp);
        if (distance_squared >= radius * radius) {
            continue;
        }
        vec3 toward = to_lamp * inversesqrt(max(distance_squared, 1.0e-8));
        float cone = 1.0;
        if (lamp.axis_cos_outer.w > -1.0) {
            float off_axis = dot(-toward, lamp.axis_cos_outer.xyz);
            if (off_axis <= lamp.axis_cos_outer.w) {
                continue; // outside the cone: nothing, and none of the rest of the sum is spent
            }
            cone = smoothstep(lamp.axis_cos_outer.w, lamp.cone.x, off_axis);
        }
        float window = 1.0 - (distance_squared / (radius * radius));
        float facing = 0.5 + (0.5 * dot(normal, toward));
        sum += lamp.colour_intensity.rgb * (lamp.colour_intensity.w * window * window * cone * facing);
    }
    return sum;
}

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
    vec3 lit = (vec3(u_shade_floor) + sun + vec3(moon)) * u_exposure;
    if (u_lamp_count.x > 0u) {
        lit += lamp_light(normal); // after the exposure: a lamp is not dimmed by the night it lights
    }
    return lit;
}

// G198: what a glowing surface gives, for the blend `out + behind * (1 - alpha)`. It is brightest
// where the surface faces the eye and nothing at the rim, so a ball is a soft spot of light from
// every side; its far side gives nothing. The ink, and a white-hot core in the middle of it. No sun,
// no moon, no exposure: it is not lit, it lights. The fog dims it by GLOW_FOG_SHARE of its amount (a
// light shows through haze that hides a hull) and never adds the horizon's colour to it. GLOW_BODY is
// how much of what is BEHIND it goes: 0 is light purely added, which cannot be seen against noon
// ground that is already white.
vec4 glow() {
    vec3 to_eye = normalize(u_eye.xyz - v_world);
    float facing = max(dot(normalize(v_normal), to_eye), 0.0);
    float soft = pow(facing, GLOW_SOFTNESS) * v_alpha * (1.0 - (GLOW_FOG_SHARE * v_fog));
    vec3 light = (v_colour * GLOW_GAIN) + vec3(GLOW_CORE * pow(facing, GLOW_CORE_TIGHTNESS));
    return vec4(light * soft, clamp(GLOW_BODY * soft, 0.0, 1.0));
}

void main() {
    if (GLOW) {
        out_colour = glow();
        return;
    }
    vec3 surface = texture(u_texture, v_uv).rgb * v_colour * surface_light();
    out_colour = vec4(mix(surface, u_fog_colour, v_fog), v_alpha);
}
