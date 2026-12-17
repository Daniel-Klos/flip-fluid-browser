#pragma once
// Per-frame CPU timing, shown as an on-screen overlay (toggle: T key / _setTimingOverlay).
// Optional GPU timing (toggle: G key / _setGpuTiming): forces the GPU to finish the fluid draw and times the wait.
// That stall costs frame rate itself, so leave it off except while measuring.
//
// Timers are registered, not hard-coded: adding one needs no change to this file.
//
//     inline const FrameTimer::Id T_MY_STAGE = g_frameTimer.Create("my stage", FrameTimer::FRAME, 35);
//     ...
//     { FrameTimer::Scope t(g_frameTimer, T_MY_STAGE); DoMyStage(); }
//
// The overlay draws the timers as a tree: each timer under its parent, siblings sorted by `order`
// (ties keep registration order). A timer given a `remainderLabel` also gets a last child row showing
// its own time minus its children's ("other", "idle", ...).
#include <raylib.h>
#include <rlgl.h>
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <GLES2/gl2.h>
#endif

struct FrameTimer {
    using Id = int;
    static constexpr Id NONE     = -1;
    static constexpr Id INTERVAL = 0;   // time between frames (fed by EndFrame)
    static constexpr Id FRAME    = 1;   // whole simulate() call on the CPU; parent of the per-stage timers

    bool overlay   = false;
    bool gpuTiming = false;

    // Registers a timer and returns its handle. Safe to call during static initialization:
    // g_frameTimer is constant-initialized, and the built-in timers are added on first use.
    Id Create(const char *label, Id parent = FRAME, int order = 0, const char *remainderLabel = nullptr) {
        EnsureBuiltins();
        return CreateRaw(label, parent, order, remainderLabel);
    }

    static double Now() {
#ifdef __EMSCRIPTEN__
        return emscripten_get_now();
#else
        return GetTime() * 1000.0;
#endif
    }

    void Add(Id id, double dt) {
        EnsureBuiltins();
        timers[id].raw += dt;
    }

    // Exponential average over ~30 frames, so the numbers are readable and timer quantization averages out.
    void EndFrame(double frameIntervalMs) {
        Add(INTERVAL, frameIntervalMs);
        const double a = 1.0 / 30.0;
        for (Timer &t : timers) {
            t.ms += a * (t.raw - t.ms);
            t.raw = 0.0;
        }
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

    void Draw(int x, int y, int fontSize) {
        EnsureBuiltins();
        std::vector<Row> rows;
        for (Id root : ChildrenOf(NONE)) CollectRows(root, 0, rows);

        const int lineH  = fontSize + 4;
        const int indent = MeasureText("  ", fontSize);
        int labelW = 0;
        for (const Row &r : rows) labelW = std::max(labelW, r.depth * indent + MeasureText(r.label, fontSize));
        const int valueX = x + labelW + fontSize;
        const int width  = valueX - x + MeasureText("000.00 ms", fontSize) + 12;
        DrawRectangle(x - 6, y - 4, width, (int)rows.size() * lineH + 6, Fade(BLACK, 0.6f));

        char buf[32];
        for (size_t i = 0; i < rows.size(); ++i) {
            const Row &r = rows[i];
            const int rowY = y + (int)i * lineH;
            const Color c = r.depth == 0 ? YELLOW : RAYWHITE;
            DrawText(r.label, x + r.depth * indent, rowY, fontSize, c);
            std::snprintf(buf, sizeof(buf), "%.2f ms", r.value);
            DrawText(buf, valueX, rowY, fontSize, c);
        }
    }

    struct Scope {
        FrameTimer &t; Id id; double start;
        Scope(FrameTimer &t_, Id id_) : t(t_), id(id_), start(Now()) {}
        ~Scope() { t.Add(id, Now() - start); }
    };

private:
    struct Timer {
        std::string label;
        Id parent;
        int order;
        std::string remainderLabel;   // empty: no remainder row
        double raw = 0.0;             // this frame
        double ms  = 0.0;             // smoothed
    };
    struct Row { const char *label; int depth; double value; };

    std::vector<Timer> timers;

    void EnsureBuiltins() {
        if (!timers.empty()) return;
        CreateRaw("frame interval", NONE, 0, "wait (idle / vsync)");
        CreateRaw("CPU total", INTERVAL, 0, "other");
    }

    Id CreateRaw(const char *label, Id parent, int order, const char *remainderLabel) {
        timers.push_back({label, parent, order, remainderLabel ? remainderLabel : ""});
        return (Id)timers.size() - 1;
    }

    std::vector<Id> ChildrenOf(Id parent) const {
        std::vector<Id> kids;
        for (Id i = 0; i < (Id)timers.size(); ++i)
            if (timers[i].parent == parent) kids.push_back(i);
        std::stable_sort(kids.begin(), kids.end(), [&](Id a, Id b) { return timers[a].order < timers[b].order; });
        return kids;
    }

    void CollectRows(Id id, int depth, std::vector<Row> &rows) const {
        const Timer &t = timers[id];
        rows.push_back({t.label.c_str(), depth, t.ms});
        double childSum = 0.0;
        for (Id k : ChildrenOf(id)) {
            childSum += timers[k].ms;
            CollectRows(k, depth + 1, rows);
        }
        if (!t.remainderLabel.empty())
            rows.push_back({t.remainderLabel.c_str(), depth + 1, t.ms - childSum});
    }
};

inline FrameTimer g_frameTimer;   // constant-initialized (C++20 constexpr std::vector), so Create() is safe from any TU's statics
