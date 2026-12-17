#pragma once
#include <vector>
#include <numeric>
#include <iostream>
#include <raylib.h>
#include <raymath.h>

#include "multi_mesh_renderer.hpp"
#include "../simulation/simulation_state.hpp"

struct FluidRenderer{
public:

    // Live-tunable settings. Shader uniforms come first so that id < P_SHADER_COUNT means "uniform of the
    // same name in fluid_composite.fs". KEEP THIS ORDER IN SYNC with the P table in Controls.tsx.
    enum RenderParam {
        P_THRESHOLD = 0,    // field value where the surface sits (lower = fatter fluid, lone droplets stay visible)
        P_EDGE_WIDTH,       // anti-aliasing band at the edge, in field texels (smaller = sharper)
        P_NORMAL_SAMPLE,    // gradient step in texels (larger = smoother highlights)
        P_SPEC_GRAD_MIN,    // highlight noise floor: gradients below this get no highlight (was bevelWidth)
        P_SPEC_GRAD_MAX,    // gradient that gets the full highlight (was normalStrength)
        P_EDGE_SMOOTH,      // extra smoothing radius for the surface edge only, in texels; 0 = off (was outlineWidth)
        P_LUM_CONTRAST,     // darkens dark colors more than bright ones (color *= luminance^x); 0 = off (was outlineDarken)
        P_LIGHT_X, P_LIGHT_Y,
        P_TONE_MAP,         // 0 = colors as in particle mode, 1 = Shadertoy tanh tone mapping (was lightZ)
        P_SHADE_STRENGTH,   // unused by the current shader (slot kept so ids don't shift)
        P_SPEC_EXP,         // highlight tightness
        P_SPEC_STRENGTH,    // highlight brightness
        P_BRIGHTNESS,
        P_SHADER_COUNT,

        P_FIELD_SCALE = P_SHADER_COUNT,  // field render-target resolution (1 = pixel-exact)
        P_BLOB_POWER,       // blob kernel (1-r^2)^power: higher = tighter, smaller blobs
        P_RESET_RATE,       // diffusion mode: how fast foam fades back to base color
        P_DIFFUSION_RATIO,  // diffusion mode: relative density below which foam appears
        P_BASE_R, P_BASE_G, P_BASE_B,
        P_FOAM_R, P_FOAM_G, P_FOAM_B,
        P_REST_DENSITY,     // multiplier on the automatic rest density (1 = auto; lower = darker dense areas)
        P_BLUR_RADIUS,      // Gaussian blur of the field before shading, sigma as a multiple of particle spacing (0 = off)
        P_SMOOTH_LAMBDA,    // blob position = lerp(particle, weighted neighbor mean, lambda); 0 = off, 0.9 = Yu & Turk
        P_SMOOTH_RADIUS,    // neighbor radius for that mean, as a multiple of the grid cell size
        P_ANISO_STRENGTH,   // anisotropic blobs: 0 = circles (and skips the extra work), 1 = full Yu & Turk stretch
        P_ANISO_RADIUS,     // neighbor radius for the covariance, as a multiple of the grid cell size
        P_ANISO_MAX_RATIO,  // cap on long axis / short axis, so surface blobs don't become needles
        P_ANISO_MIN_NEIGHBORS, // fewer neighbors than this (splashes, lone drops) -> plain circle
        P_DROPLET_SIZE,     // a lone particle's field peak, as a multiple of threshold (~1.2 = small dot, 3 = big); 0 = off
        P_INTERIOR_MARGIN,  // particles more than this many cells from air skip smoothing/anisotropy (plain circles); 0 = off
        P_COUNT
    };

    void setParam(int id, float v);
    float getParam(int id) const;
    void RegenerateBlobTexture();
    Image MakeBlobImage();
    RenderTexture2D MakeFieldTarget(int w, int h);
    void ResizeField(float scale);
    void RecreateField();
    float CalculateRestDensity() const;
    void UpdateTexelUniform();
    void BlurField();
    float WorldToFieldTexels() const;
    float BlurSigmaTexels() const;
    float LoneParticlePeak() const;
    void UpdateBlobKernels();

    int GetNumMeshesFrom(int numParticles);

    float lerp(float a, float b, float alpha);

    float CalculateInterpolation();

    void InterpolatePositions(float alpha);

    FluidRenderer(FluidState &fas);
    ~FluidRenderer();

    void initializeColorMaps();

    void writePosition(int vertexIdx, float left, float top, float right, float bottom, std::vector<float>& verts);

    void writePositions(int start, int end);

    void UpdateParticlePositionsMulti(int start, int end);

    void GetParticleDiffusionColor(int particleIdx, int &r, int &g, int &b);

    void GetParticleVelocityColor(int particleIdx, int &r, int &g, int &b);

    void GetParticleVorticityColor(int particleIdx, int &r, int &g, int &b);

    void GetParticleTemperatureColor(int particleIdx, int &r, int &g, int &b);

    void GetParticleDensityColor(int particleIdx, int &r, int &g, int &b);

    void GetParticleDebugColor(int particleIdx, int &r, int &g, int &b);

    void writeColor(int vertexIdx, int r, int g, int b, unsigned char a = 255);

    void writeColors(int start, int end);

    void UpdateParticleColorsMulti(int start, int end);

    void ResizeAndUpdateMesh(int newCount);

    void replaceParticleWithEnd(int removeIdx, int endIdx);

    void DrawParticles();

    void DrawFluidSmooth();

    void render_fluid();

    void setRenderMode(int newMode);

    int getRenderMode();

    int getColorOverlap();
    void setColorOverlap(int set);

    float getRadiusMul();
    void setRadiusMult(float set);

    void setSmoothRendering(bool on);
    bool getSmoothRendering() const;


    FluidState &fluid_attributes;
    int n;
    float radius;
    float invSpacing;
    int32_t renderMode = 1;

    float resetRate = 2.f;
    float diffusionRatio = 0.71f; // 0.75

    std::array<int, 3> baseColor {0, 0, 255};
    std::array<int, 3> foamColor {204, 204, 255};
    
    Material particleMaterial = {0};
    Texture2D particleTexture = {0};
    Vector2 particle_texture_size;

    MultiMeshRenderer particleMesh;

    std::vector<float> particleVertices = {0};
    std::vector<float> particleTexCoords = {0};
    std::vector<unsigned char> particleColors = {0};
    std::vector<unsigned short> particleIndices = {0};

    std::vector<float> particleDiffusionColors;

    std::array<std::array<int, 3>, 100> velGradient;
    std::array<std::array<int, 3>, 4> velColorMap {{{50, 0, 255}, {225, 0, 225}, {255, 225, 100}, {255, 255, 125}}};

    std::array<std::array<int, 3>, 100> vortGradient;
    std::array<std::array<int, 3>, 4> vortColorMap {{{50, 0, 255}, {200, 0, 200}, {255, 200, 80}, {255, 255, 100}}};

    std::array<std::array<int, 3>, 100> tempGradient;
    std::array<std::array<int, 3>, 4> tempMap{{{0, 0, 0}, {204, 51, 0}, {255, 102, 0}, {255, 255, 102}}};

    std::array<std::array<int, 3>, 100> densityGradient;
    std::array<std::array<int, 3>, 4> densityMap{{{255, 255, 0}, {150, 255, 0}, {80, 255, 0}, {255, 0, 0}}};
        // some nice gradients to put into these colorMaps:
        // velocity:
            // sunset: {50, 0, 255}, {225, 0, 225}, {255, 225, 100}, {255, 255, 125}
            // scientific: {0, 150, 255}, {0, 255, 0}, {255, 255, 0}, {255, 0, 0}
            // night ocean: {0, 0, 100},{0, 180, 255}, {100, 255, 255}, {255, 255, 255}
            // ocean: {0, 60, 130}, {0, 180, 255}, {180, 255, 255}, {240, 240, 240}
            // bright ocean: {100, 150, 255}, {100, 255, 255}, {255, 255, 255}, {255, 255, 255}
            // plasma: {30, 0, 70}, {120, 0, 255}, {255, 150, 255}, {255, 255, 255}
            // plasma neon: {0, 0, 100}, {128, 0, 255}, {255, 0, 128}, {255, 255, 255}
            // bright plasma neon: {80, 0, 225}, {128, 0, 255}, {255, 0, 128}, {255, 255, 255}
            // deep ocean: {0, 10, 60}, {0, 80, 180}, {0, 180, 220}, {200, 255, 255}
        // vorticity:
            // sunset: {50, 0, 255}, {200, 0, 200}, {255, 200, 80}, {255, 255, 100}
        // temperature:
            // fire: {0, 0, 0}, {204, 51, 0}, {255, 102, 0}, {255, 255, 102}
            // sunset: {50, 0, 255}, {200, 0, 200}, {255, 200, 80}, {255, 255, 100}

    RenderTexture2D fieldRT = {0};
    Texture2D blobTex = {0};
    Material blobMaterial = {0};
    Shader compositeShader = {0};
    float fieldScale = 0.5f; // 0.5
    int texelLoc;
    float blobPower = 2.f;
    bool floatField = false;   // true if the field target is half-float (set by MakeFieldTarget)
    float params[P_COUNT] = {0};
    int paramLoc[P_SHADER_COUNT] = {0};

    unsigned char colorOverlap = 75;
    float radiusMul = 4.4f;

    bool smoothRendering = true;    // true = shader surface, false = particle sprites
    float particleRadius = 0.f;     // sprite radius, restored when smooth rendering is turned off
    float restDensityMul = 1.f;
    int restDensityLoc = -1;

    // separable blur of the field: fieldRT -> blurRT (horizontal) -> fieldRT (vertical)
    RenderTexture2D blurRT = {0};
    Shader blurShader = {0};
    int blurStepLoc = -1;
    float blurRadius = 1.f;         // sigma as a multiple of the on-screen particle spacing (0-4); 0 skips the blur

    // position smoothing (Yu & Turk step 7): blobs are drawn at a blend of each particle and its neighbors' mean,
    // which pulls surface particles that stick out back into line. Smooth rendering mode only.
    float smoothLambda = 0.9f;
    float smoothRadiusMul = 1.f;
    bool useSmoothedPositions = false;      // set per frame: writePositions reads smoothedPositions instead
    std::vector<float> smoothedPositions;   // 2 floats per particle
    std::vector<int> binStart;              // counting-sort neighbor grid, rebuilt every frame
    std::vector<int> binParticles;
    std::vector<int> binParticlesFill;      // scratch write cursor per bin
    std::vector<int> binOfParticle;         // scratch: bin of each particle

    // interior skip: deep inside the fluid the field is far above the threshold, so the blob shape there
    // doesn't show; only particles within interiorMargin cells of an air cell get the neighbor pass.
    int interiorMargin = 1;                 // cells; 0 = every particle gets the full treatment
    std::vector<uint8_t> nearAirMask;       // per grid cell: 1 = within interiorMargin cells of an AIR cell
    std::vector<int> nearAirScratch;
    void BuildNearAirMask(int margin);

    // anisotropic kernels (Yu & Turk steps 1-6): each blob is an ellipse shaped by its neighbors' spread.
    // Flat along the surface, round inside, long along thin streams. Area is kept equal to the circle's.
    float anisoStrength = 1.f;
    float anisoRadiusMul = 1.5f;
    float anisoMaxRatio = 4.f;
    int anisoMinNeighbors = 4;
    bool useAnisoKernels = true;            // set per frame: writePositions reads kernelAxes
    std::vector<float> kernelAxes;          // 4 floats per particle: half-axis 1 (x, y), half-axis 2 (x, y)
    std::vector<float> sortedX, sortedY;    // positions in bin order (contiguous neighbor runs)
    int fieldScaleLoc = -1;

    // droplet size: isolated particles (few neighbors) get a heavier blob, so a lone particle's field peak is
    // dropletSize * threshold. Particles with plenty of neighbors keep weight 1, so the main surface is unchanged.
    // The weight travels in the vertex alpha (8-bit), stored as weight / kMaxBlobWeight; fluid_splat.fs undoes that.
    static constexpr float kMaxBlobWeight = 8.f;
    float dropletSize = 1.2f;
    Shader splatShader = {0};
    std::vector<float> blobWeights;         // per particle, set by UpdateBlobKernels (1 = normal)

};