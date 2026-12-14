#version 450
layout(location = 0) out vec4 outColor;
layout(std430, set = 0, binding = 0) readonly buffer GxmRing { uvec4 ring[]; };
layout(push_constant) uniform GxmPC { uint ub_base[16]; vec4 fb; vec4 zv; } pc;
layout(input_attachment_index = 0, set = 1, binding = 32) uniform subpassInput fb_in;
void main() {
    vec4 x = uintBitsToFloat(ring[pc.ub_base[8 + 7]]);
    vec4 y = vec4(x.r == 0.0 ? -0.5 : 0.5, 0.25, 0.5, 0.25);
    outColor = fma(y, subpassLoad(fb_in), x);
}
