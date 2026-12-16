#version 100
// GLSL ES 1.00 (WebGL1) port of fluid_composite.fs, used by the web build.
// build.bat preloads this file AS "fluid_composite.fs", so the C++ loads it under the same name.
// KEEP IN SYNC with fluid_composite.fs.

#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif

varying vec2 fragTexCoord;
varying vec4 fragColor;

uniform sampler2D texture0;     // accumulated field: rgb = sum(weight * color), a = sum(weight)
uniform vec2 texel;             // 1 / field texture size
uniform float restDensity;      // field alpha inside calm fluid (set every frame by the C++)
uniform float fieldScale;       // field texels per screen pixel; all distances below are in SCREEN pixels

// live-tunable (names must match kShaderParamNames in fluid_rendering.cpp)
uniform float threshold;        // relative density where the surface sits (calm fluid = 1)
uniform float edgeWidth;        // anti-aliasing band, in screen pixels
uniform float normalSample;     // gradient step for highlights, in screen pixels
uniform float specGradMin;      // gradients below this (per pixel, relative density) get no highlight: noise floor
uniform float specGradMax;      // gradients above this get the full highlight
uniform float edgeSmooth;       // extra smoothing radius for the surface edge only, in screen pixels (0 = off)
uniform float lightX;
uniform float lightY;
uniform float specExp;
uniform float specStrength;
uniform float brightness;
uniform float lumContrast;      // darkens dark colors more than bright ones: color *= luminance^lumContrast (0 = off)
uniform float toneMap;          // 0 = colors exactly as in particle mode, 1 = Shadertoy-style tanh (brighter, compressed)

// tanh is not built in before GLSL ES 3.00; this form never overflows
vec3 tanh3(vec3 x) {
    vec3 t = exp(-2.0 * abs(x));
    return sign(x) * (1.0 - t) / (1.0 + t);
}

float A(vec2 uv) { return texture2D(texture0, uv).a; }

void main() {
    // The field arrives already Gaussian-blurred (FluidRenderer::BlurField), which removes most per-particle ripple.
    vec4 f = texture2D(texture0, fragTexCoord);
    // everything below works on density relative to calm fluid (rho = 1), so the tuning
    // doesn't change when the blob size or strength changes
    float invRest = 1.0 / max(restDensity, 1e-3);
    float a = f.a * invRest;

    // cheap early out for empty (air) pixels, before any of the extra texture reads
    if (a < threshold * 0.05) discard;

    // ---- edge: smoothed more strongly than the interior ----
    // 8 samples on a ring of radius edgeSmooth give a wider average of the field AND its gradient,
    // so the surface contour stops following particle-scale lumps. Directions are constants (no trig).
    float rPx = max(edgeSmooth, 1.0);                  // ring radius in screen pixels
    vec2 o = rPx * fieldScale * texel;                 // ... in UV
    float D = 0.70710678;
    float r0 = A(fragTexCoord + vec2( o.x, 0.0));
    float r1 = A(fragTexCoord + vec2( D * o.x,  D * o.y));
    float r2 = A(fragTexCoord + vec2(0.0,  o.y));
    float r3 = A(fragTexCoord + vec2(-D * o.x,  D * o.y));
    float r4 = A(fragTexCoord + vec2(-o.x, 0.0));
    float r5 = A(fragTexCoord + vec2(-D * o.x, -D * o.y));
    float r6 = A(fragTexCoord + vec2(0.0, -o.y));
    float r7 = A(fragTexCoord + vec2( D * o.x, -D * o.y));

    float ringSum = (r0 + r1 + r2 + r3 + r4 + r5 + r6 + r7) * invRest;
    vec2 ringDir = (vec2(r0 - r4, r2 - r6) + D * vec2(r1 - r3 - r5 + r7, r1 + r3 - r5 - r7)) * invRest;

    float ringMean = ringSum / 8.0;
    vec2 gRing = ringDir * (2.0 / (8.0 * rPx));        // per screen pixel; for a linear field sum(a_i dir_i) = 4 r grad

    // ---- gradient by central differences (highlights, and the edge of small parcels) ----
    // When the step equals the ring radius, the ring's axis samples already are these 4 reads.
    float sPx = max(normalSample, 1.0);
    vec2 g;
    if (abs(sPx - rPx) < 1e-3) {
        g = vec2(r0 - r4, r2 - r6);
    } else {
        vec2 d = sPx * fieldScale * texel;
        g = vec2(A(fragTexCoord + vec2(d.x, 0.0)) - A(fragTexCoord - vec2(d.x, 0.0)),
                 A(fragTexCoord + vec2(0.0, d.y)) - A(fragTexCoord - vec2(0.0, d.y)));
    }
    g *= invRest / (2.0 * sPx);                        // per screen pixel
    float gl = length(g);

    // Edge smoothing only where the parcel is bigger than the ring. On a large body the ring average is
    // close to (or above) the center value; around a small drop the ring is mostly empty air, and smoothing
    // would average the drop away. So small parcels fall back to the raw field and keep their size.
    float big = edgeSmooth > 0.0 ? smoothstep(0.5, 0.9, ringMean / max(a, 1e-4)) : 0.0;
    float aEdge = mix(a, 0.25 * a + 0.75 * ringMean, big);
    float glEdge = length(mix(g, gRing, big));

    if (aEdge < threshold * 0.25) discard;             // far from the surface

    // signed distance (in screen pixels) to the threshold contour: positive inside the fluid
    float dist = (aEdge - threshold) / max(glEdge, 1e-3);
    float mask = clamp(dist / max(edgeWidth, 0.1) + 0.5, 0.0, 1.0);
    if (mask <= 0.0) discard;

    // weighted-average particle color
    vec3 base = f.rgb / max(f.a, 1e-4);

    // Glossy highlight from the density gradient. Only gradients above the noise floor count:
    // the old pow(gl, 0.2) boosted tiny particle-scale lumps into random per-pixel highlights.
    vec2 outward = -g / max(gl, 1e-4);
    vec2 lightDir = normalize(vec2(lightX, lightY) + 1e-5);
    float slope = smoothstep(specGradMin, max(specGradMax, specGradMin + 1e-4), gl);
    float spec = pow(max(dot(outward, lightDir) * slope, 0.0), specExp);

    // denser fluid gets darker
    float depth = exp(-1.7 * smoothstep(1.0, 7.5, a));

    // Darken dark colors (e.g. low-vorticity blue) relative to bright ones, by overall luminance. Per-channel
    // curves can't do this: pure blue is already 1.0 in its channel. Particle mode gets a similar effect from
    // the black gaps between sprites.
    float lum = dot(base, vec3(0.299, 0.587, 0.114));
    base *= pow(clamp(lum, 1e-3, 1.0), lumContrast);

    // toneMap 0: linear, brightness 1 = the particle colors; highlights add on top and clip.
    // toneMap 1: tanh soft tone mapping (Shadertoy look), highlights roll off softly, colors are compressed.
    vec3 linearCol = base * (brightness * depth + specStrength * spec);
    vec3 tanhCol = tanh3(base * (1.5 * brightness * depth + specStrength * spec));
    vec3 col = mix(linearCol, tanhCol, clamp(toneMap, 0.0, 1.0));

    gl_FragColor = vec4(clamp(col, 0.0, 1.0), mask);   // straight alpha, for raylib's normal blending
}
