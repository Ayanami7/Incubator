#version 450
#extension GL_GOOGLE_include_directive : require
#include "ssao_data.glsl"

layout(set = 0, binding = 0) uniform sampler2D rawSsao;
layout(set = 0, binding = 1) uniform sampler2D sceneDepth;
layout(location = 0) out float visibility;

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 size = textureSize(sceneDepth, 0);
    float depth = texelFetch(sceneDepth, pixel, 0).r;
    visibility = 1.0;
    if (depth >= 1.0)
        return;

    float centerZ = reconstructPosition(pixel, size, depth).z;
    float sum = 0.0;
    float weightSum = 0.0;
    for (int y = -2; y <= 2; ++y)
    {
        for (int x = -2; x <= 2; ++x)
        {
            ivec2 neighbor = clamp(pixel + ivec2(x, y), ivec2(0), size - 1);
            float neighborDepth = texelFetch(sceneDepth, neighbor, 0).r;
            if (neighborDepth >= 1.0)
                continue;
            float depthDelta = (reconstructPosition(neighbor, size, neighborDepth).z - centerZ) /
                               (0.15 * params.ao.x);
            float weight = exp(-0.25 * float(x * x + y * y) - 0.5 * depthDelta * depthDelta);
            sum += texelFetch(rawSsao, neighbor, 0).r * weight;
            weightSum += weight;
        }
    }
    visibility = sum / weightSum;
}
