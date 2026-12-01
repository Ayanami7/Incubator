#version 450

// 选中实体屏幕空间轮廓合成片元着色器：对 R8_UNORM 掩码执行圆形核膨胀差分并叠加描边色。
layout(set = 0, binding = 0) uniform sampler2D outlineMask;

layout(push_constant) uniform OutlineParams
{
    vec4 color;
    vec2 texelSize;
    float thickness;
    float padding;
} params;

layout(location = 0) out vec4 fragmentColor;

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 size = textureSize(outlineMask, 0);
    ivec2 maxCoord = max(size - ivec2(1), ivec2(0));
    float center = texelFetch(outlineMask, clamp(pixel, ivec2(0), maxCoord), 0).r;
    if (center > 0.5)
        discard;

    int radius = clamp(int(round(params.thickness)), 1, 4);
    int radiusSq = radius * radius + 1;
    float maxMask = 0.0;
    for (int dy = -radius; dy <= radius; ++dy)
    {
        for (int dx = -radius; dx <= radius; ++dx)
        {
            if (dx == 0 && dy == 0)
                continue;
            if (dx * dx + dy * dy > radiusSq)
                continue;
            ivec2 sampleCoord = clamp(pixel + ivec2(dx, dy), ivec2(0), maxCoord);
            maxMask = max(maxMask, texelFetch(outlineMask, sampleCoord, 0).r);
        }
    }
    if (maxMask <= 0.5)
        discard;
    fragmentColor = params.color;
}
