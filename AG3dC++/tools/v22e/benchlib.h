// =============================================================================
// tools/v22e/benchlib.h  --  AG3D v22 benchmark + CI harness, shared helpers.
//
// Small, dependency-free, header-only helpers used by
//   * tools/v22e/bench.py        (python mirror of everything here)
//   * v22e_bench_tests.cpp       (standalone unit tests, plain main + asserts)
//
// Nothing in this header touches the filesystem, the OS or the renderer; it is
// pure parsing + math so it can be tested standalone with cl /std:c++20.
//
// Frame budget: kDefaultBudgetMs = 33.3 ms (30 FPS); the v22 target budget in
// the task is a hard line at 33.3 ms per frame.  "over budget" means strictly
// greater than the budget.
//
// Percentile convention (mirrored in bench.py):
//   percentile(values, p)   p in [0,1], linear interpolation between order
//   statistics ("inclusive" / type-7 method, same as numpy.percentile default).
//   percentile returns 0.0 for an empty input.
//   p is clamped to [0,1]; unsorted input is accepted; the caller's vector is
//   not required to be sorted (a copy is sorted inside).
// =============================================================================
#ifndef AG3D_V22E_BENCHLIB_H
#define AG3D_V22E_BENCHLIB_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <regex>
#include <string>
#include <vector>

namespace v22e {

// ---------------------------------------------------------------------------
// Constants
// ---------------------------------------------------------------------------

// Frame-time budget in milliseconds.  33.3 ms == one 30 FPS frame; the v22
// perf gate warns when mean/p95 frame ms exceed this.
inline constexpr double kDefaultBudgetMs = 33.3;

// Fraction for the p95 percentile check (0.95).
inline constexpr double kP95 = 0.95;

// Per-pass GPU timings printed on every RENDER line by EditorApp::Draw
// (ag3d_editor, statsLogCounter every 60 frames).  All values are milliseconds.
inline const std::vector<std::string>& renderPassNames() {
    static const std::vector<std::string> kPasses = {
        "shadow", "sky",    "terrain", "grass", "trees", "models",
        "copy",   "water",  "parts",   "cloud", "over",
    };
    return kPasses;
}

// ---------------------------------------------------------------------------
// Math
// ---------------------------------------------------------------------------

// Percentile with linear interpolation.  p in [0,1].  Empty input -> 0.0.
inline double percentile(std::vector<double> values, double p) {
    if (values.empty())
        return 0.0;
    if (std::isnan(p))
        return 0.0;
    if (p < 0.0)
        p = 0.0;
    if (p > 1.0)
        p = 1.0;
    std::sort(values.begin(), values.end());
    const double k = static_cast<double>(values.size() - 1) * p;
    const std::size_t lo = static_cast<std::size_t>(std::floor(k));
    const std::size_t hi = static_cast<std::size_t>(std::ceil(k));
    const double frac = k - static_cast<double>(lo);
    return values[lo] + (values[hi] - values[lo]) * frac;
}

// Arithmetic mean.  Empty input -> 0.0.
inline double mean(const std::vector<double>& values) {
    if (values.empty())
        return 0.0;
    double sum = 0.0;
    for (double v : values)
        sum += v;
    return sum / static_cast<double>(values.size());
}

struct Stats {
    std::size_t samples = 0;
    double mean = 0.0;
    double p95 = 0.0;
    double p50 = 0.0;
    double min = 0.0;
    double max = 0.0;
};

// Full summary of one sample pool.  Empty input -> all zeros.
inline Stats summarize(const std::vector<double>& values) {
    Stats s;
    if (values.empty())
        return s;
    s.samples = values.size();
    s.mean = mean(values);
    s.p95 = percentile(values, kP95);
    s.p50 = percentile(values, 0.50);
    s.min = *std::min_element(values.begin(), values.end());
    s.max = *std::max_element(values.begin(), values.end());
    return s;
}

// Budget check: strictly greater than budgetMs counts as over budget.
inline bool overBudget(double valueMs, double budgetMs = kDefaultBudgetMs) {
    return valueMs > budgetMs;
}

// Frame-time helper: fps > 0 -> 1000/fps ms per frame, else 0.
inline double fpsToFrameMs(double fps) { return fps > 0.0 ? 1000.0 / fps : 0.0; }

// ---------------------------------------------------------------------------
// Parsing (editor_log.txt lines)
// ---------------------------------------------------------------------------

namespace detail {

// A plain (unsigned-direction) decimal number, optionally with exponent.
inline const char* kNumberRegex =
    R"((-?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?))";

// Extract numeric value for "key=" inside line.  Trailing units such as "ms"
// or "px" after the number are simply left unconsumed.  Returns false when
// key= is absent or the value is not numeric.  Word-boundary before key so
// e.g. "xgpu=" does not match "gpu="; keys are plain identifiers.
inline bool extractNumber(const std::string& line, const std::string& key,
                          double& out) {
    const std::regex re(std::string(R"(\b)") + key + R"(\s*=\s*)" + kNumberRegex);
    std::smatch match;
    if (!std::regex_search(line, match, re))
        return false;
    try {
        out = std::stod(match[1].str());
    } catch (...) {
        return false;
    }
    return true;
}

} // namespace detail

// One RENDER stats line, emitted by ag3d_editor every 60 frames:
//   RENDER fps=%.0f cpu=%.2fms gpu=%.2fms shadow=%.2f sky=%.2f terrain=%.2f
//   grass=%.2f trees=%.2f models=%.2f copy=%.2f water=%.2f parts=%.2f
//   cloud=%.2f over=%.2f draws=%u tris=%u(...) cells=%u/%u clumps=%u
// cpu/gpu carry an "ms" suffix; per-pass values are bare millisecond numbers.
struct RenderSample {
    double fps = 0.0;
    double cpuMs = 0.0;
    double gpuMs = 0.0;
    bool hasCpuMs = false;
    bool hasGpuMs = false;
    std::map<std::string, double> passes; // per-pass GPU ms, milliseconds
    double frameMsFromFps() const { return fpsToFrameMs(fps); }
};

// Parse one line.  Returns false (leaving out untouched) when the line is not
// a RENDER stats line or fps= is missing/unparseable.  Missing optional fields
// are simply absent.  Requires both "RENDER" and "fps=" in the line.
inline bool parseRenderLine(const std::string& line, RenderSample& out) {
    if (line.find("RENDER") == std::string::npos)
        return false;
    if (line.find("fps=") == std::string::npos)
        return false;
    double fps = 0.0;
    if (!detail::extractNumber(line, "fps", fps))
        return false;
    RenderSample sample;
    sample.fps = fps;
    double v = 0.0;
    if (detail::extractNumber(line, "cpu", v)) {
        sample.cpuMs = v;
        sample.hasCpuMs = true;
    }
    if (detail::extractNumber(line, "gpu", v)) {
        sample.gpuMs = v;
        sample.hasGpuMs = true;
    }
    for (const std::string& pass : renderPassNames()) {
        if (detail::extractNumber(line, pass, v))
            sample.passes[pass] = v;
    }
    out = sample;
    return true;
}

// RAYTEST line emitted once per run at frame 150:
//   RAYTEST frame=%llu ... rayRoundTrip maxErr=%.3fpx meanErr=%.3fpx samples=%d
// Extract maxErr (pixels); the "px" suffix is optional.  Returns false when
// the line is not a RAYTEST line or maxErr= is missing/unparseable.
inline bool parseRaytestMaxErr(const std::string& line, double& out) {
    if (line.find("RAYTEST") == std::string::npos)
        return false;
    return detail::extractNumber(line, "maxErr", out);
}

// CPUTIM per-frame CPU breakdown emitted every 60 frames:
//   CPUTIM ui=%.2fms submit=%.2fms frame=%.2fms
// All outputs in milliseconds.  Returns false when any field is missing.
inline bool parseCpuTim(const std::string& line, double& uiMs, double& submitMs,
                        double& frameMs) {
    if (line.find("CPUTIM") == std::string::npos)
        return false;
    double ui = 0.0, submit = 0.0, frame = 0.0;
    if (!detail::extractNumber(line, "ui", ui))
        return false;
    if (!detail::extractNumber(line, "submit", submit))
        return false;
    if (!detail::extractNumber(line, "frame", frame))
        return false;
    uiMs = ui;
    submitMs = submit;
    frameMs = frame;
    return true;
}

// ERROR scan: any line containing "ERROR" (case-sensitive, matching the
// project verification scripts' findstr scan of editor_log.txt).
inline bool isErrorLine(const std::string& line) {
    return line.find("ERROR") != std::string::npos;
}

} // namespace v22e

#endif // AG3D_V22E_BENCHLIB_H
