#version 450
#extension GL_GOOGLE_include_directive : require
#include "ibl_precompute.glsl"

layout(set = 0, binding = 0) uniform samplerCube environmentMap;
layout(location = 0) out vec4 outColor;

void main()
{
    vec3 n = cubeDirection();
    if (params.roughness == 0.0)
    {
        outColor = vec4(textureLod(environmentMap, n, 0.0).rgb, 1.0);
        return;
    }
    mat3 frame = tangentFrame(n);
    float alpha = params.roughness * params.roughness;
    float alpha2 = alpha * alpha;
    float sourceSize = float(textureSize(environmentMap, 0).x);
    float texelSolidAngle = 4.0 * PI / (6.0 * sourceSize * sourceSize);
    const uint sampleCount = 128u;
    vec3 sum = vec3(0.0);
    float weight = 0.0;
    for (uint i = 0; i < sampleCount; ++i)
    {
        vec2 xi = hammersley(i, sampleCount);
        float phi = 2.0 * PI * xi.x;
        float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (alpha2 - 1.0) * xi.y));
        float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
        vec3 h = frame * vec3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta);
        vec3 l = reflect(-n, h);
        float nDotL = dot(n, l);
        if (nDotL > 0.0)
        {
            // 预过滤取 V = N，半向量分布换算到光照方向的概率密度为 D / 4。
            float denom = 1.0 + (alpha2 - 1.0) * cosTheta * cosTheta;
            float pdf = alpha2 / (4.0 * PI * denom * denom);
            float sampleSolidAngle = 1.0 / (float(sampleCount) * pdf);
            float lod = max(0.0, 0.5 * log2(sampleSolidAngle / texelSolidAngle));
            sum += textureLod(environmentMap, l, lod).rgb * nDotL;
            weight += nDotL;
        }
    }
    outColor = vec4(sum / weight, 1.0);
}
