// Xash3D Studio material shader - GLSL ES 1.00
attribute vec3 aPosition;
attribute vec3 aNormal;
attribute vec4 aTangent;
attribute vec2 aTexCoord;

uniform mat4 uModelViewProjection;
uniform mat4 uModelView;
uniform mat3 uNormalMatrix;

varying vec2 vTexCoord;
varying vec3 vNormal;
varying vec3 vTangent;
varying vec3 vBitangent;
varying vec3 vViewDirection;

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
