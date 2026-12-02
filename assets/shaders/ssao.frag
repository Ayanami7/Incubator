#version 450
#extension GL_GOOGLE_include_directive : require
#include "ssao_data.glsl"

layout(set = 0, binding = 0) uniform sampler2D sceneDepth;
layout(location = 0) out float visibility;

vec3 depthGradient(ivec2 pixel, ivec2 axis, ivec2 size, float depth, vec3 center)
{
    ivec2 before = max(pixel - axis, ivec2(0));
    ivec2 after = min(pixel + axis, size - 1);
    float depthBefore = texelFetch(sceneDepth, before, 0).r;
    float depthAfter = texelFetch(sceneDepth, after, 0).r;
    // 优先使用与中心深度更接近的有效邻居，避免跨越遮挡边缘。
    bool useBefore = before != pixel && depthBefore < 1.0;
    bool useAfter = after != pixel && depthAfter < 1.0;
    if (useBefore && (!useAfter || abs(depthBefore - depth) < abs(depthAfter - depth)))
        return center - reconstructPosition(before, size, depthBefore);
    return useAfter ? reconstructPosition(after, size, depthAfter) - center : vec3(0.0);
}

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 size = textureSize(sceneDepth, 0);
    float depth = texelFetch(sceneDepth, pixel, 0).r;
    visibility = 1.0;
    if (depth >= 1.0)
        return;

    vec3 center = reconstructPosition(pixel, size, depth);
    vec3 dx = depthGradient(pixel, ivec2(1, 0), size, depth, center);
    vec3 dy = depthGradient(pixel, ivec2(0, 1), size, depth, center);
    vec3 normal = cross(dy, dx);
    float len2 = dot(normal, normal);
    normal = len2 > 1e-20 ? normal * inversesqrt(len2) : vec3(0.0, 0.0, 1.0);
    vec3 towardCamera = params.projectionW.z != 0.0 ? -center : vec3(0.0, 0.0, 1.0);
    if (dot(normal, towardCamera) < 0.0)
        normal = -normal;
    vec3 up = abs(normal.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 tangent = normalize(cross(up, normal));
    mat3 basis = mat3(tangent, cross(normal, tangent), normal);

    const int rotations[16] = int[16](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
    float rotation = float(rotations[(pixel.y & 3) * 4 + (pixel.x & 3)]) / 16.0;
    float blocked = 0.0;
    for (uint i = 0u; i < 16u; ++i)
    {
        // 固定低差异半球序列，按像素旋转，并让更多样本落在接触区域。
        float fraction = (float(i) + 0.5) / 16.0;
        float cosTheta = sqrt(1.0 - fraction);
        float sinTheta = sqrt(fraction);
        float angle = (fract(float(i) * 0.61803398875 + rotation)) * 6.28318530718;
        vec3 sampleDir = basis * vec3(cos(angle) * sinTheta, sin(angle) * sinTheta, cosTheta);
        float scale = mix(0.15, 1.0, fraction * fraction);
        vec3 samplePos = center + sampleDir * (scale * params.ao.x);

        vec4 point = vec4(samplePos, 1.0);
        float clipW = dot(params.projectionW, point);
        if (clipW <= 0.0)
            continue;
        vec2 uv = vec2(dot(params.projectionX, point), dot(params.projectionY, point)) / clipW * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0))))
            continue;

        ivec2 neighbor = min(ivec2(uv * vec2(size)), size - 1);
        float neighborDepth = texelFetch(sceneDepth, neighbor, 0).r;
        if (neighborDepth >= 1.0)
            continue;
        float surfaceZ = reconstructPosition(neighbor, size, neighborDepth).z;
        if (surfaceZ > samplePos.z + params.ao.y)
            blocked += 1.0 - smoothstep(0.0, params.ao.x, abs(surfaceZ - center.z));
    }
    visibility = clamp(1.0 - blocked * (params.ao.z / 16.0), 0.0, 1.0);
}
