// =============================================================================
// v22e_bench_tests.cpp  --  standalone unit tests for tools/v22e/benchlib.h
//
// Plain main(), no test framework.  Asserts cover the pure helpers shared by
// tools/v22e/bench.py (which mirrors them in python):
//   * percentile / mean / summarize        (math)
//   * overBudget                           (33.3 ms frame budget, strictly >)
//   * fpsToFrameMs                         (fps -> ms/frame)
//   * parseRenderLine                      (RENDER fps=... per-pass GPU ms)
//   * parseRaytestMaxErr                   (RAYTEST ... maxErr=...px)
//   * parseCpuTim                          (CPUTIM ui/submit/frame)
//   * isErrorLine                          (ERROR scan)
//
// Build + run (MSVC, from any scratch directory):
//   call vcvars64.bat
//   cl /nologo /std:c++20 /EHsc /W4 /I F:\AG3D\AG3dC++ ^
//      F:\AG3D\AG3dC++\v22e_bench_tests.cpp /Fe:v22e_bench_tests.exe
//   v22e_bench_tests.exe
// =============================================================================

#include "tools/v22e/benchlib.h"

#include <cmath>
#include <cstdio>
#include <numeric>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const char* expr, const char* file, int line,
           const std::string& note = "") {
    ++g_checks;
    if (condition)
        return;
    ++g_failures;
    std::printf("FAIL %s:%d  %s%s%s\n", file, line, expr,
                note.empty() ? "" : "   -- ", note.c_str());
}

#define CHECK(cond) check((cond), #cond, __FILE__, __LINE__)
#define CHECK_NOTE(cond, note) check((cond), #cond, __FILE__, __LINE__, (note))
#define CHECK_EQ(actual, expected) checkEq((actual), (expected), #actual, __FILE__, __LINE__)

bool approx(double a, double b, double eps = 1e-9) {
    return std::fabs(a - b) <= eps * (1.0 + std::fabs(a) + std::fabs(b));
}

template <typename T>
void checkEq(const T& actual, const T& expected, const char* expr, const char* file, int line) {
    ++g_checks;
    if (actual == expected)
        return;
    ++g_failures;
    std::printf("FAIL %s:%d  %s\n", file, line, expr);
}

void checkApprox(double actual, double expected, const char* expr, const char* file, int line,
                 double eps = 1e-9) {
    ++g_checks;
    if (approx(actual, expected, eps))
        return;
    ++g_failures;
    std::printf("FAIL %s:%d  %s   actual=%.12g expected=%.12g\n", file, line, expr, actual, expected);
}

#define CHECK_APPROX(actual, expected) checkApprox((actual), (expected), #actual, __FILE__, __LINE__)
#define CHECK_APPROX_EPS(actual, expected, eps) checkApprox((actual), (expected), #actual, __FILE__, __LINE__, (eps))

// ---------------------------------------------------------------------------
// Real lines captured from F:\AG3D\Release\editor_log.txt (AG3D_DEMO_CITY=1
// AG3D_QUIT_AFTER=240 AG3D_RAYTEST=1 against Release\v21).
// ---------------------------------------------------------------------------

const char* kRealRender =
    "RENDER fps=49 cpu=0.49ms gpu=15.36ms shadow=1.69 sky=0.41 terrain=2.50 "
    "grass=0.00 trees=0.93 models=4.91 copy=0.20 water=0.62 parts=0.00 "
    "cloud=1.16 over=2.93 draws=287 tris=1271832(t=344896 g=2400 r=449630 "
    "m=474906) cells=144/1880 clumps=50";

const char* kRealRender2 =
    "RENDER fps=60 cpu=0.51ms gpu=14.35ms shadow=1.64 sky=0.37 terrain=2.13 "
    "grass=0.00 trees=0.86 models=4.71 copy=0.20 water=0.49 parts=0.00 "
    "cloud=1.00 over=2.47 draws=287 tris=1271832(t=344896 g=2400 r=449630 "
    "m=474906) cells=144/1880 clumps=50";

const char* kRealRaytest =
    "RAYTEST frame=150 canvas=(250.0,21.0 1320.0x838.0) "
    "renderRect=(250.0,21.0 1320.0x838.0) backbuffer=1920x1109 "
    "displaySize=(1920.0,1109.0) scale=(1.0000,1.0000) rayRoundTrip "
    "maxErr=0.000px meanErr=0.000px samples=45";

const char* kRealCpuTim = "CPUTIM ui=1.09ms submit=20.55ms frame=21.65ms";

// ---------------------------------------------------------------------------

void test_percentile() {
    const std::vector<double> empty;
    CHECK_APPROX(v22e::percentile(empty, 0.95), 0.0);
    CHECK_APPROX(v22e::percentile(empty, 0.0), 0.0);
    CHECK_APPROX(v22e::percentile(empty, 1.0), 0.0);

    const std::vector<double> one{42.0};
    CHECK_APPROX(v22e::percentile(one, 0.95), 42.0);
    CHECK_APPROX(v22e::percentile(one, 0.0), 42.0);
    CHECK_APPROX(v22e::percentile(one, 1.0), 42.0);

    // 1..100 shuffled (reverse order); inclusive linear interpolation.
    std::vector<double> hundred(100);
    std::iota(hundred.begin(), hundred.end(), 1.0);
    std::vector<double> shuffled(hundred.rbegin(), hundred.rend());
    CHECK_APPROX(v22e::percentile(shuffled, 0.0), 1.0);
    CHECK_APPROX(v22e::percentile(shuffled, 0.5), 50.5);
    CHECK_APPROX(v22e::percentile(shuffled, 0.25), 25.75);
    CHECK_APPROX(v22e::percentile(shuffled, 0.95), 95.05);
    CHECK_APPROX(v22e::percentile(shuffled, 0.99), 99.01);
    CHECK_APPROX(v22e::percentile(shuffled, 1.0), 100.0);

    // Caller's vector is not modified (sorted on a copy).
    CHECK_APPROX(shuffled[0], 100.0);
    CHECK_APPROX(shuffled[99], 1.0);

    // Simple known sequence: {1,2,3,4}.
    const std::vector<double> four{3.0, 1.0, 4.0, 2.0};
    CHECK_APPROX(v22e::percentile(four, 0.5), 2.5);
    CHECK_APPROX(v22e::percentile(four, 0.95), 3.85);
    CHECK_APPROX(v22e::percentile(four, 0.05), 1.15);

    // p clamped to [0,1]; NaN p -> 0.
    CHECK_APPROX(v22e::percentile(four, -1.0), 1.0);
    CHECK_APPROX(v22e::percentile(four, 2.0), 4.0);
    CHECK_APPROX(v22e::percentile(four, std::nan("")), 0.0);

    // p95 constant.
    CHECK_APPROX(v22e::kP95, 0.95);
}

void test_mean_summarize() {
    const std::vector<double> empty;
    CHECK_APPROX(v22e::mean(empty), 0.0);
    CHECK_EQ(v22e::summarize(empty).samples, std::size_t{0});
    CHECK_APPROX(v22e::summarize(empty).mean, 0.0);
    CHECK_APPROX(v22e::summarize(empty).p95, 0.0);
    CHECK_APPROX(v22e::summarize(empty).min, 0.0);
    CHECK_APPROX(v22e::summarize(empty).max, 0.0);

    const std::vector<double> v{1.0, 2.0, 3.0, 4.0};
    CHECK_APPROX(v22e::mean(v), 2.5);
    const v22e::Stats s = v22e::summarize(v);
    CHECK_EQ(s.samples, std::size_t{4});
    CHECK_APPROX(s.mean, 2.5);
    CHECK_APPROX(s.p50, 2.5);
    CHECK_APPROX(s.p95, 3.85);
    CHECK_APPROX(s.min, 1.0);
    CHECK_APPROX(s.max, 4.0);

    // Repeated value.
    const std::vector<double> repeated{33.3, 33.3, 33.3};
    CHECK_APPROX(v22e::mean(repeated), 33.3);
    CHECK_APPROX(v22e::percentile(repeated, 0.95), 33.3);
}

void test_budget() {
    CHECK_APPROX(v22e::kDefaultBudgetMs, 33.3);

    CHECK(!v22e::overBudget(0.0));
    CHECK(!v22e::overBudget(16.7));
    CHECK(!v22e::overBudget(33.3));        // equality is NOT over budget
    CHECK(!v22e::overBudget(33.3, 33.3));
    CHECK(v22e::overBudget(33.3001));
    CHECK(v22e::overBudget(33.31));
    CHECK(v22e::overBudget(33.31, 33.3));
    CHECK(v22e::overBudget(100.0));
    CHECK(v22e::overBudget(100.0, 33.3));
    CHECK(!v22e::overBudget(34.0, 50.0));
    CHECK(v22e::overBudget(34.0, 33.3));
    CHECK(!v22e::overBudget(-1.0));

    // Budget checks on percentiles produced by summarize().
    std::vector<double> pool(100, 10.0);
    pool[99] = 40.0; // one slow frame
    const v22e::Stats stats = v22e::summarize(pool);
    CHECK(!v22e::overBudget(stats.mean));   // mean stays under
    CHECK(!v22e::overBudget(stats.p95));    // p95 tolerates one outlier in 100
    CHECK(v22e::overBudget(stats.max));
}

void test_fps_to_frame_ms() {
    CHECK_APPROX(v22e::fpsToFrameMs(60.0), 1000.0 / 60.0);
    CHECK_APPROX(v22e::fpsToFrameMs(30.0), 1000.0 / 30.0);
    CHECK_APPROX(v22e::fpsToFrameMs(120.0), 1000.0 / 120.0);
    CHECK_APPROX(v22e::fpsToFrameMs(1000.0), 1.0);
    CHECK_APPROX(v22e::fpsToFrameMs(0.0), 0.0);
    CHECK_APPROX(v22e::fpsToFrameMs(-5.0), 0.0);
    // 60 fps paced display == 16.7ms frames, under budget; 30 fps == 33.3ms.
    CHECK(!v22e::overBudget(v22e::fpsToFrameMs(60.0)));
}

void test_parse_render_line() {
    v22e::RenderSample sample;
    CHECK(v22e::parseRenderLine(kRealRender, sample));
    CHECK_APPROX(sample.fps, 49.0);
    CHECK(sample.hasCpuMs);
    CHECK(sample.hasGpuMs);
    CHECK_APPROX(sample.cpuMs, 0.49);
    CHECK_APPROX(sample.gpuMs, 15.36);

    // Per-pass GPU ms: every named pass parsed, nothing extra invented.
    const std::vector<std::string>& names = v22e::renderPassNames();
    CHECK_EQ(names.size(), std::size_t{11});
    for (const std::string& name : names) {
        CHECK_NOTE(sample.passes.count(name) == 1, name);
    }
    CHECK_APPROX(sample.passes.at("shadow"), 1.69);
    CHECK_APPROX(sample.passes.at("sky"), 0.41);
    CHECK_APPROX(sample.passes.at("terrain"), 2.50);
    CHECK_APPROX(sample.passes.at("grass"), 0.00);
    CHECK_APPROX(sample.passes.at("trees"), 0.93);
    CHECK_APPROX(sample.passes.at("models"), 4.91);
    CHECK_APPROX(sample.passes.at("copy"), 0.20);
    CHECK_APPROX(sample.passes.at("water"), 0.62);
    CHECK_APPROX(sample.passes.at("parts"), 0.00);
    CHECK_APPROX(sample.passes.at("cloud"), 1.16);
    CHECK_APPROX(sample.passes.at("over"), 2.93);
    CHECK(sample.passes.count("draws") == 0);
    CHECK(sample.passes.count("tris") == 0);
    CHECK(sample.passes.count("fps") == 0);
    CHECK(sample.passes.count("cpu") == 0);
    CHECK(sample.passes.count("gpu") == 0);

    // frameMsFromFps helper.
    CHECK_APPROX(sample.frameMsFromFps(), 1000.0 / 49.0);

    // Second real line.
    v22e::RenderSample second;
    CHECK(v22e::parseRenderLine(kRealRender2, second));
    CHECK_APPROX(second.fps, 60.0);
    CHECK_APPROX(second.passes.at("models"), 4.71);
    CHECK_APPROX(second.frameMsFromFps(), 1000.0 / 60.0);

    // Minimal line: only fps present.
    v22e::RenderSample minimal;
    CHECK(v22e::parseRenderLine("RENDER fps=60", minimal));
    CHECK_APPROX(minimal.fps, 60.0);
    CHECK(!minimal.hasCpuMs);
    CHECK(!minimal.hasGpuMs);
    CHECK(minimal.passes.empty());

    // Extra numeric keys after ours are ignored; truncated trailing fields fine.
    v22e::RenderSample truncated;
    CHECK(v22e::parseRenderLine("RENDER fps=30 cpu=1.00ms gpu=2.00ms shadow=0.50", truncated));
    CHECK_APPROX(truncated.passes.at("shadow"), 0.50);
    CHECK(truncated.passes.count("sky") == 0);

    // Non-matching lines leave out untouched.
    v22e::RenderSample untouched;
    untouched.fps = 123.0;
    CHECK(!v22e::parseRenderLine("CPUTIM ui=1.0ms submit=1.0ms frame=1.0ms", untouched));
    CHECK(!v22e::parseRenderLine("RENDER", untouched));
    CHECK(!v22e::parseRenderLine("RENDER fps=", untouched));
    CHECK(!v22e::parseRenderLine("RENDER fps=abc", untouched));
    CHECK(!v22e::parseRenderLine("RENDER gpu=1.0ms", untouched));
    CHECK(!v22e::parseRenderLine("HLSL ok: Terrain.hlsl [VSMain]", untouched));
    CHECK(!v22e::parseRenderLine("", untouched));
    CHECK_APPROX(untouched.fps, 123.0);

    // fps=0 parses fine (value checks happen downstream).
    v22e::RenderSample zero;
    CHECK(v22e::parseRenderLine("RENDER fps=0", zero));
    CHECK_APPROX(zero.fps, 0.0);
    CHECK_APPROX(zero.frameMsFromFps(), 0.0);
}

void test_parse_raytest() {
    double err = -1.0;
    CHECK(v22e::parseRaytestMaxErr(kRealRaytest, err));
    CHECK_APPROX_EPS(err, 0.000, 1e-12);

    double err2 = -1.0;
    CHECK(v22e::parseRaytestMaxErr("RAYTEST maxErr=1.500px meanErr=0.250px samples=45", err2));
    CHECK_APPROX_EPS(err2, 1.500, 1e-12);

    double err3 = -1.0;
    CHECK(v22e::parseRaytestMaxErr("RAYTEST maxErr=0.125", err3)); // px optional
    CHECK_APPROX_EPS(err3, 0.125, 1e-12);

    double sink = 99.0;
    CHECK(!v22e::parseRaytestMaxErr("RAYTEST frame=150 samples=45", sink));
    CHECK(!v22e::parseRaytestMaxErr("RAYTEST meanErr=1.0px", sink));
    CHECK(!v22e::parseRaytestMaxErr("RAYTEST maxErr=", sink));
    CHECK(!v22e::parseRaytestMaxErr("RAYTEST maxErr=oops", sink));
    CHECK(!v22e::parseRaytestMaxErr("RENDER fps=60 maxErr=1.0px", sink)); // RAYTEST required
    CHECK(!v22e::parseRaytestMaxErr("", sink));
    CHECK_APPROX(sink, 99.0);   // untouched on failure
}

void test_parse_cputim() {
    double ui = 0.0, submit = 0.0, frame = 0.0;
    CHECK(v22e::parseCpuTim(kRealCpuTim, ui, submit, frame));
    CHECK_APPROX(ui, 1.09);
    CHECK_APPROX(submit, 20.55);
    CHECK_APPROX(frame, 21.65);

    // Field order does not matter; trailing content after the value is fine.
    {
        double x = 0.0, y = 0.0, z = 0.0;
        CHECK(v22e::parseCpuTim("CPUTIM frame=1.0ms ui=2.0ms submit=3.0ms extra", x, y, z));
        CHECK_APPROX(x, 2.0);
        CHECK_APPROX(y, 3.0);
        CHECK_APPROX(z, 1.0);
    }

    // Incomplete / wrong lines: return false, outputs untouched.
    {
        double x = 7.0, y = 7.0, z = 7.0;
        CHECK(!v22e::parseCpuTim("CPUTIM ui=1.0ms submit=1.0ms", x, y, z));
        CHECK(!v22e::parseCpuTim("CPUTIM ui=1.0ms frame=1.0ms submit=x", x, y, z));
        CHECK(!v22e::parseCpuTim("RENDER fps=60", x, y, z));
        CHECK(!v22e::parseCpuTim("CPUTIM ui=1.0ms submit=1.0ms frame=x", x, y, z));
        CHECK(!v22e::parseCpuTim("", x, y, z));
        CHECK_APPROX(x, 7.0);
        CHECK_APPROX(y, 7.0);
        CHECK_APPROX(z, 7.0);
    }
}

void test_is_error_line() {
    CHECK(v22e::isErrorLine("ERROR: Present failed (hr=0x887A0005)"));
    CHECK(v22e::isErrorLine("ERROR: Graphics device lost; exiting main loop."));
    CHECK(v22e::isErrorLine("LogError? no - literal ERROR inside"));
    CHECK(v22e::isErrorLine("1. ERROR"));
    CHECK(!v22e::isErrorLine("RAYTEST ... maxErr=0.000px meanErr=0.000px")); // maxErr != ERROR
    CHECK(!v22e::isErrorLine("RENDER fps=60 cpu=0.50ms gpu=1.00ms"));
    CHECK(!v22e::isErrorLine("HLSL ok: Terrain.hlsl [VSMain]"));
    CHECK(!v22e::isErrorLine("error lowercase"));
    CHECK(!v22e::isErrorLine("Error title case"));
    CHECK(!v22e::isErrorLine(""));
}

} // namespace

int main() {
    test_percentile();
    test_mean_summarize();
    test_budget();
    test_fps_to_frame_ms();
    test_parse_render_line();
    test_parse_raytest();
    test_parse_cputim();
    test_is_error_line();

    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    if (g_failures == 0)
        std::printf("PASS: all v22e benchlib tests passed.\n");
    else
        std::printf("FAIL: %d check(s) failed.\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
