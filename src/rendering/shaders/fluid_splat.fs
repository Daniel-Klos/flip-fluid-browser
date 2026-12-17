#version 330
// Draws one blob into the density field. Same result as raylib's default shader (texture * tint * vertex color)
// except that the vertex ALPHA is a per-particle weight that scales color and density together, so isolated
// particles can be drawn heavier (see FluidRenderer::UpdateBlobKernels, "droplet size").
// KEEP IN SYNC with fluid_splat_web.fs.
in vec2 fragTexCoord;
in vec4 fragColor;
out vec4 finalColor;

uniform sampler2D texture0;     // blob kernel
uniform vec4 colDiffuse;        // blob strength (Color Overlap) in every channel
uniform float weightScale;      // vertex alpha 1.0 = this weight (alpha is 8-bit, so weights are stored scaled down)

void main() {
    float k = texture(texture0, fragTexCoord).a * colDiffuse.a * fragColor.a * weightScale;
    finalColor = k * vec4(fragColor.rgb, 1.0);
}
