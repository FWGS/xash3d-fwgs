// Xash3D Studio material shader - desktop GLSL 3.30
#version 330 core

layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 aTangent;
layout(location = 3) in vec2 aTexCoord;

uniform mat4 uModelViewProjection;
uniform mat4 uModelView;
uniform mat3 uNormalMatrix;

out vec2 vTexCoord;
out vec3 vNormal;
out vec3 vTangent;
out vec3 vBitangent;
out vec3 vViewDirection;

void main()
{
    vec3 viewPosition = (uModelView * vec4(aPosition, 1.0)).xyz;
    vec3 N = normalize(uNormalMatrix * aNormal);
    vec3 T = normalize(uNormalMatrix * aTangent.xyz);
    T = normalize(T - N * dot(N, T));
    vec3 B = normalize(cross(N, T) * aTangent.w);

    vTexCoord = aTexCoord;
    vNormal = N;
    vTangent = T;
    vBitangent = B;
    vViewDirection = -viewPosition;

    gl_Position = uModelViewProjection * vec4(aPosition, 1.0);
}
