#version 450
// G49a: THE SCENERY VERTEX STAGE. The same vertex as scene.vert (so scene.frag lights and fogs it
// the same way) plus one INSTANCE-rate stream: where this plant stands, how far it is turned about
// the up axis, how big it is and how fogged. One draw call draws every plant of one kind: the mesh
// is the per-vertex stream, the plants are the per-instance one.
layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_colour;
layout(location = 2) in float in_alpha;
layout(location = 3) in vec2 in_uv;
layout(location = 4) in float in_fog;
layout(location = 5) in vec3 in_normal;
layout(location = 6) in vec4 in_pose;       // x, y, z (metres), yaw (radians)
layout(location = 7) in vec2 in_scale_fog;  // size multiplier, fog 0..1
layout(location = 0) out vec3 v_colour;
layout(location = 1) out vec2 v_uv;
layout(location = 2) out float v_alpha;
layout(location = 3) out float v_fog;
layout(location = 4) out vec3 v_normal;
layout(location = 5) out vec3 v_world; // G52a: for the lamps, as in scene.vert

layout(push_constant) uniform Push {
    mat4 view_proj;
} push;

// A turn about +y by `yaw`.
vec3 turn(vec3 p, float c, float s) {
    return vec3((c * p.x) + (s * p.z), p.y, (c * p.z) - (s * p.x));
}

void main() {
    float c = cos(in_pose.w);
    float s = sin(in_pose.w);
    v_colour = in_colour;
    v_uv = in_uv;
    v_alpha = in_alpha;
    v_fog = max(in_fog, in_scale_fog.y);
    v_normal = turn(in_normal, c, s);
    vec3 world = turn(in_position * in_scale_fog.x, c, s) + in_pose.xyz;
    v_world = world;
    gl_Position = push.view_proj * vec4(world, 1.0);
}
