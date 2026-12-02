#version 450
#extension GL_GOOGLE_include_directive : require
#include "ibl_precompute.glsl"

layout(set = 0, binding = 0) uniform sampler2D environmentMap;
layout(location = 0) out vec4 outColor;

void main()
{
    vec3 dir = cubeDirection();
    float u = atan(dir.z, dir.x) / (2.0 * PI) + 0.5;
    float v = acos(clamp(dir.y, -1.0, 1.0)) / PI;
    // 经度在接缝处重复，纬度在两极固定到首末行。
    float halfTexel = 0.5 / float(textureSize(environmentMap, 0).y);
    outColor = vec4(textureLod(environmentMap, vec2(u, clamp(v, halfTexel, 1.0 - halfTexel)), 0.0).rgb, 1.0);
}
