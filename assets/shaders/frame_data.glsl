// 各着色器共享的帧级 Uniform 布局（1808 字节 std140，与 C++ VulkanFrameUniform 严格一致）。
const uint MAX_SHADOW_CASCADES = 4u;
const uint MAX_SPOT_SHADOWS = 4u;

struct GpuLocalLight
{
    vec4 positionRange;
    vec4 colorIntensity;
    vec4 directionType;
    vec4 coneParams; // 内外锥角余弦、聚光灯阴影层（-1 表示无阴影）、保留。
};

layout(set = 0, binding = 0, std140) uniform FrameData
{
    mat4 view;
    mat4 projection;
    vec4 lightDirectionIntensity;
    vec4 lightColorAmbient;
    mat4 cascadeViewProjections[MAX_SHADOW_CASCADES];
    vec4 cascadeSplits;
    vec4 shadowParams;
    vec4 shadowMeta; // 最大阴影距离、分辨率、级联混合比例、保留。
    vec4 cameraPosition;
    vec4 iblParams;
    uvec4 localLightMeta;
    GpuLocalLight localLights[16];
    mat4 spotShadowViewProjections[MAX_SPOT_SHADOWS];
    vec4 spotShadowParams; // 深度偏移、有效阴影层数、法线偏移、分辨率。
} frame;

// 各着色器共享的逐物体实例布局（128 字节 std430，与 C++ VulkanObjectData 严格一致）。
struct ObjectInstance
{
    mat4 model;
    vec4 normalColumns[3];
    vec4 tangentParams;
};

// 阴影 Push Constant 前四个索引用于方向光，其余索引用于聚光灯的独立数组。
mat4 shadowViewProjection(uint index)
{
    if (index < MAX_SHADOW_CASCADES)
        return frame.cascadeViewProjections[index];
    return frame.spotShadowViewProjections[index - MAX_SHADOW_CASCADES];
}
