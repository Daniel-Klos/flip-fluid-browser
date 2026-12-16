#pragma once
// Per-frame CPU timing of the main stages, shown as an on-screen overlay (toggle: T key / _setTimingOverlay).
// Optional GPU timing (toggle: G key / _setGpuTiming): forces the GPU to finish the fluid draw and times the wait.
// That stall costs frame rate itself, so leave it off except while measuring.
#include <raylib.h>
#include <rlgl.h>
#include <cstdio>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <GLES2/gl2.h>
#endif

struct FrameTimer {
    enum Section {
        FRAME,          // whole simulate() call on the CPU
        SIM,            // fluid_handler.UpdateEnvironment()
        NEIGHBORS,      // FluidRenderer::UpdateBlobKernels() (smoothing, anisotropy, droplet weights)
        VERTS,          // writing quad positions + colors
        UPLOAD,         // vertex buffer uploads
        FLUID_DRAW,     // fluid draw calls (CPU submit; + GPU execution when gpuTiming is on)
        COUNT
    };

    bool overlay = false;
    bool gpuTiming = false;
    double ms[COUNT] = {0};      // smoothed
    double raw[COUNT] = {0};     // this frame
    double intervalMs = 0.0;     // smoothed time between frames
    double fullParticleFraction = 1.0;   // share of particles that got the full neighbor pass (interior skip)

    static double Now() {
#ifdef __EMSCRIPTEN__
        return emscripten_get_now();
#else
        return GetTime() * 1000.0;
#endif
    }

    void Add(Section s, double dt) { raw[s] += dt; }

    // Exponential average over ~30 frames, so the numbers are readable and timer quantization averages out.
    void EndFrame(double frameIntervalMs) {
        const double a = 1.0 / 30.0;
        for (int s = 0; s < COUNT; ++s) {
            ms[s] += a * (raw[s] - ms[s]);
            raw[s] = 0.0;
        }
        intervalMs += a * (frameIntervalMs - intervalMs);
    }

    // Blocks until the GPU has finished everything submitted so far (WebGL has no blocking glFinish,
    // but reading a pixel back has to wait for it).
    static void GpuSync() {
        rlDrawRenderBatchActive();
#ifdef __EMSCRIPTEN__
        unsigned char px[4];
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
#endif
    }

    void Draw(int x, int y, int fontSize) const {
        const double cpu = ms[FRAME];
        const double other = cpu - ms[SIM] - ms[NEIGHBORS] - ms[VERTS] - ms[UPLOAD] - ms[FLUID_DRAW];
        const double wait = intervalMs - cpu;
        const char *labels[9] = {
            "frame interval", "CPU total", "  simulation", "  neighbor pass", "  verts + colors",
            "  buffer upload", gpuTiming ? "  fluid draw (GPU)" : "  fluid draw (submit)", "  other",
            "idle / GPU wait"
        };
        const double values[9] = {intervalMs, cpu, ms[SIM], ms[NEIGHBORS], ms[VERTS], ms[UPLOAD], ms[FLUID_DRAW], other, wait};

        const int lineH = fontSize + 4;
        const int valueX = x + MeasureText("  fluid draw (submit)", fontSize) + fontSize;
        const int width = valueX - x + MeasureText("000.00 ms", fontSize) + 12;
        DrawRectangle(x - 6, y - 4, width, 11 * lineH + 6, Fade(BLACK, 0.6f));
        char buf[32];
        for (int i = 0; i < 9; ++i) {
            const Color c = i == 0 ? YELLOW : RAYWHITE;
            DrawText(labels[i], x, y + i * lineH, fontSize, c);
            std::snprintf(buf, sizeof(buf), "%.2f ms", values[i]);
            DrawText(buf, valueX, y + i * lineH, fontSize, c);
        }
        std::snprintf(buf, sizeof(buf), "%.0f %%", 100.0 * fullParticleFraction);
        DrawText("  full neighbor pass", x, y + 9 * lineH, fontSize, RAYWHITE);
        DrawText(buf, valueX, y + 9 * lineH, fontSize, RAYWHITE);
        DrawText(gpuTiming ? "T: hide   G: GPU timing on (stalls!)" : "T: hide   G: GPU timing",
                 x, y + 10 * lineH, fontSize, GRAY);
    }

    struct Scope {
        FrameTimer &t; Section s; double start;
        Scope(FrameTimer &t_, Section s_) : t(t_), s(s_), start(Now()) {}
        ~Scope() { t.Add(s, Now() - start); }
    };
};

inline FrameTimer g_frameTimer;
