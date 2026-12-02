#version 450
#extension GL_GOOGLE_include_directive : require
#include "ibl_precompute.glsl"

layout(set = 0, binding = 0) uniform samplerCube environmentMap;
layout(location = 0) out vec4 outColor;

void main()
{
    mat3 frame = tangentFrame(cubeDirection());
    const uint sampleCount = 128u;
    vec3 sum = vec3(0.0);
    for (uint i = 0; i < sampleCount; ++i)
    {
        vec2 xi = hammersley(i, sampleCount);
        float phi = 2.0 * PI * xi.x;
        float radius = sqrt(xi.y);
        vec3 dir = frame * vec3(radius * cos(phi), radius * sin(phi), sqrt(1.0 - xi.y));
        sum += textureLod(environmentMap, dir, 0.0).rgb;
    }
    // 棚拍辐照度使用除以 π 的余弦卷积，与 PBR 漫反射项的约定一致。
    outColor = vec4(sum / float(sampleCount), 1.0);
}
