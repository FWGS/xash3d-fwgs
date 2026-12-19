// Xash3D Studio material shader - GLSL ES 1.00
precision mediump float;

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

varying vec2 vTexCoord;
varying vec3 vNormal;
varying vec3 vTangent;
varying vec3 vBitangent;
varying vec3 vViewDirection;

void main()
{
    vec4 albedo = texture2D(uDiffuseMap, vTexCoord);
    vec3 N = normalize(vNormal);

    if (uUseNormalMap > 0.5) {
        vec3 tangentNormal = texture2D(uNormalMap, vTexCoord).xyz * 2.0 - 1.0;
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
        gloss = texture2D(uGlossMap, vTexCoord).r;

    float specular = pow(max(dot(N, H), 0.0), 32.0) *
                     uSpecularStrength * gloss * fresnel;

    vec3 lighting = uAmbientColor + uLightColor * diffuse;
    gl_FragColor = vec4(albedo.rgb * lighting + uLightColor * specular, albedo.a);
}
