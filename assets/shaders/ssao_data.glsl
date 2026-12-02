// 与 VulkanSsaoPush 一致。投影后只需计算 x、y、w 即可获得取样 UV。
layout(push_constant) uniform SsaoParams
{
    mat4 invProjection;
    vec4 projectionX;
    vec4 projectionY;
    vec4 projectionW;
    vec4 ao;
} params;

vec3 reconstructPosition(ivec2 pixel, ivec2 size, float depth)
{
    vec2 ndc = (vec2(pixel) + 0.5) / vec2(size) * 2.0 - 1.0;
    vec4 view = params.invProjection * vec4(ndc, depth, 1.0);
    return view.xyz / view.w;
}
