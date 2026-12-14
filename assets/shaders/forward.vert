#version 450
#extension GL_GOOGLE_include_directive : require

#include "frame_data.glsl"

layout(set = 0, binding = 6, std430) readonly buffer ObjectInstances
{
    ObjectInstance data[];
} instances;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec3 inNormal;
layout(location = 3) in vec4 inTangent;
layout(location = 0) out vec2 uv;
layout(location = 1) out vec3 worldNormal;
layout(location = 2) out vec3 worldPosition;
layout(location = 3) out vec4 worldTangent;

void main()
{
    ObjectInstance object = instances.data[gl_InstanceIndex];
    vec4 world = object.model * vec4(inPosition, 1.0);
    gl_Position = frame.projection * frame.view * world;
    worldPosition = world.xyz;
    uv = inUv;
    mat3 normalMatrix = mat3(object.normalColumns[0].xyz,
                             object.normalColumns[1].xyz,
                             object.normalColumns[2].xyz);
    vec3 normal = normalMatrix * inNormal;
    float scale = max(max(abs(normal.x), abs(normal.y)), abs(normal.z));
    worldNormal = scale > 0.0 ? normalize(normal / scale) : vec3(0.0);

    vec3 tangent = mat3(object.model) * inTangent.xyz;
    float tangentScale = max(max(abs(tangent.x), abs(tangent.y)), abs(tangent.z));
    float handedness = inTangent.w * object.tangentParams.x;
    worldTangent = (tangentScale > 0.0 && handedness != 0.0)
                       ? vec4(normalize(tangent / tangentScale), handedness < 0.0 ? -1.0 : 1.0)
                       : vec4(0.0);
}
