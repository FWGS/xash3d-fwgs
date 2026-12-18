// Xash3D Studio material shader - desktop GLSL 3.30
#version 330 core

in vec2 vTexCoord;
in vec3 vNormal;
in vec3 vTangent;
in vec3 vBitangent;
in vec3 vViewDirection;

uniform sampler2D uDiffuseMap;
uniform sampler2D uNormalMap;
uniform sampler2D uGlossMap;
uniform vec3 uLightDirection;
uniform vec3 uLightColor;
uniform vec3 uAmbientColor;
uniform float uUseNormalMap;
uniform float uUseGlossMap;
uniform float uSpecularStrength;
uniform float uFresnelPower;

out vec4 fragColor;

void main()
{
    vec4 albedo = texture(uDiffuseMap, vTexCoord);
    vec3 N = normalize(vNormal);

    if (uUseNormalMap > 0.5) {
        vec3 tangentNormal = texture(uNormalMap, vTexCoord).xyz * 2.0 - 1.0;
        mat3 TBN = mat3(normalize(vTangent), normalize(vBitangent), N);
        N = normalize(TBN * tangentNormal);
    }

    vec3 L = normalize(uLightDirection);
    vec3 V = normalize(vViewDirection);
    vec3 H = normalize(L + V);
    float diffuse = max(dot(N, L), 0.0);
    float ndotv = max(dot(N, V), 0.0);
    float fresnel = 0.04 + 0.96 * pow(1.0 - ndotv, max(uFresnelPower, 0.001));

    float gloss = 0.0;
    if (uUseGlossMap > 0.5)
        gloss = texture(uGlossMap, vTexCoord).r;

    float specular = pow(max(dot(N, H), 0.0), 32.0) *
                     uSpecularStrength * gloss * fresnel;

    vec3 lighting = uAmbientColor + uLightColor * diffuse;
    fragColor = vec4(albedo.rgb * lighting + uLightColor * specular, albedo.a);
}
