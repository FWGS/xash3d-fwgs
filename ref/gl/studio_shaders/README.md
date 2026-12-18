# Studio GLSL shader foundation

This directory contains the first shader-source stage for the optional Studio
material pipeline.

- `studio_100.*`: OpenGL ES 2.0 / GLSL ES 1.00 source.
- `studio_330.*`: desktop OpenGL 3.3 core source.
- The legacy fixed-function / CPU Studio renderer remains the fallback and is
  still the only active renderer until the program lifecycle, vertex attribute
  binding, uniform upload, and texture-unit setup are connected in
  `gl_studio.c`.

The vertex contract is position, normal, tangent (xyz + handedness in w), and
diffuse UV. The fragment stage supports diffuse, optional tangent-space normal
mapping, optional gloss masks, Lambert diffuse lighting, and Fresnel-weighted
Blinn-Phong highlights.

The shader sources deliberately do not assume that GLES1/NanoGL exposes shader
objects. GLES1 must continue using the existing renderer. The shader path must
only be selected after checking shader-object and GLSL support, and must fall
back cleanly if compilation or linking fails.

Before enabling this path, the integration must:
1. Generate tangents from the existing Studio mesh data and upload them.
2. Supply a correct view-space position/direction (the current MVP-only
   placeholder direction must be replaced with camera-space data).
3. Compile and link the selected GLSL variant and validate all required
   attributes/uniforms.
4. Restore the previous program and texture state after each Studio pass.
5. Keep all legacy render modes, chrome, additive, fullbright, and translucent
   paths on the existing renderer until explicitly ported.
