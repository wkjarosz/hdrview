#include "gpu_blur.h"

#include "edit/filters.h"
#include "imgui.h"
#include <smallthreadpool.h>

#include <hello_imgui/hello_imgui.h>
#include <spdlog/fmt/fmt.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#endif

namespace
{
using Image4 = std::array<Array2Df, 4>;

/// Smooth shading and noise, with bright outliers, as in an HDR render.
Image4 test_image(int2 size)
{
    Image4                                out;
    std::minstd_rand                      rng(1);
    std::uniform_real_distribution<float> u(0.f, 1.f);
    for (int c = 0; c < 4; ++c)
    {
        out[size_t(c)] = Array2Df{size};
        float *p       = out[size_t(c)].data();
        for (int y = 0; y < size.y; ++y)
            for (int x = 0; x < size.x; ++x)
            {
                const float noise = u(rng);
                *p++ = 0.5f + 0.4f * std::sin(0.01f * float(x + c * 50)) * std::cos(0.013f * float(y)) + 0.1f * noise +
                       (noise > 0.9999f ? 1000.f : 0.f);
            }
    }
    return out;
}

/// The taps that gaussian_blurred() uses, which we get by blurring a single bright sample.
std::vector<float> taps_of(float sigma)
{
    const int radius = int(std::ceil(3.f * sigma));
    Array2Df  impulse{int2{4 * radius + 1, 1}};
    for (int x = 0; x < impulse.width(); ++x) impulse(x, 0) = x == 2 * radius ? 1.f : 0.f;
    const Array2Df     blurred = gaussian_blurred(impulse, Box2i{int2{0}, impulse.size()}, sigma, 0.f);
    std::vector<float> taps;
    for (int x = radius; x <= 3 * radius; ++x) taps.push_back(blurred(x, 0));
    return taps;
}

/// The largest difference between the two images, relative to the larger of the value and one.
float max_error(const Image4 &a, const Image4 &b)
{
    float worst = 0.f;
    for (size_t c = 0; c < 4; ++c)
        for (int i = 0, n = a[c].num_elements(); i < n; ++i)
        {
            const float e = std::abs(a[c].data()[i] - b[c].data()[i]) / std::max(1.f, std::abs(a[c].data()[i]));
            worst         = e > worst || std::isnan(e) ? e : worst;
        }
    return worst;
}

/// The smallest, mean and largest sample, which shows that an image is not blank.
std::string range_of(const Image4 &a)
{
    float  lo = a[0](0, 0), hi = lo;
    double sum = 0., n = 0.;
    for (const auto &c : a)
        for (int i = 0; i < c.num_elements(); ++i, ++n)
        {
            lo = std::min(lo, c.data()[i]);
            hi = std::max(hi, c.data()[i]);
            sum += c.data()[i];
        }
    return fmt::format("{:.4f} / {:.4f} / {:.2f}", lo, sum / n, hi);
}

struct Benchmark
{
    std::vector<int>         sizes;
    std::vector<std::string> lines;
    size_t                   step = 0;

    static constexpr float k_sigmas[] = {2.f, 8.f, 32.f};

    bool done() const { return step >= sizes.size() * std::size(k_sigmas); }

    void print(std::string line)
    {
        std::printf("%s\n", line.c_str());
        std::fflush(stdout);
        lines.push_back(std::move(line));
    }

    /// Time one size and one sigma.
    void run()
    {
        if (step == 0)
        {
            print("GPU: " + gpu_name());
            print("RGBA, 32-bit float, times in ms. The GPU total leaves out the upload, since the channels are");
            print("already textures.");
            print(" size sigma | CPU exact  CPU fast | upload   blur   read unpack  GPU total | largest error, and "
                  "with one");
            print("           |                     |                                       | tap 0.1% too large");
        }
        const int2   size{sizes[step / std::size(k_sigmas)]};
        const float  sigma = k_sigmas[step % std::size(k_sigmas)];
        const Box2i  region{int2{0}, size};
        const Image4 src = test_image(size);
        ++step;

        Image4 cpu, gpu;
        PreciseTimer timer;
        for (size_t c = 0; c < 4; ++c) cpu[c] = gaussian_blurred(src[c], region, sigma, sigma);
        const double exact = timer.elapsed();
        timer.reset();
        for (size_t c = 0; c < 4; ++c) fast_gaussian_blurred(src[c], region, sigma, sigma, 6);
        const double fast = timer.elapsed();

        // the first run includes compiling the shaders, so we report the second one
        GpuBlurTimes      t;
        const auto        taps  = taps_of(sigma);
        const std::string first = gpu_blur(src, taps, gpu, t),
                          error = first.empty() ? gpu_blur(src, taps, gpu, t) : first;
        if (!error.empty())
        {
            print("GPU blur failed: " + error);
            step = sizes.size() * std::size(k_sigmas);
            return;
        }
        // the same comparison with a slightly wrong kernel, which must report a difference
        auto wrong = taps;
        wrong[wrong.size() / 2] *= 1.001f;
        Image4       off;
        GpuBlurTimes unused;
        gpu_blur(src, wrong, off, unused);
        print(fmt::format("{:5d} {:5.0f} | {:9.1f} {:9.1f} | {:6.1f} {:6.1f} {:6.1f} {:6.1f} {:10.1f} | {:.2e} {:.2e}",
                          size.x, sigma, exact, fast, t.upload, t.blur, t.read, t.unpack, t.blur + t.read + t.unpack,
                          max_error(cpu, gpu), max_error(cpu, off)));
        print("            min / mean / max: input " + range_of(src) + ", CPU " + range_of(cpu) + ", GPU " +
              range_of(gpu));
    }
};

Benchmark &benchmark()
{
    static Benchmark b;
    return b;
}
} // namespace

void unpack_channels(const float *rgba, int2 size, std::array<Array2Df, 4> &dst)
{
    for (auto &c : dst)
        if (c.width() != size.x || c.height() != size.y)
            c = Array2Df{size};
    stp::parallel_for(stp::blocked_range<int>(0, size.y, 64),
                      [&](int y0, int y1, int, int)
                      {
                          for (int c = 0; c < 4; ++c)
                              for (int y = y0; y < y1; ++y)
                              {
                                  const float *in  = rgba + 4 * size_t(y) * size_t(size.x) + c;
                                  float       *out = &dst[size_t(c)](0, y);
                                  for (int x = 0; x < size.x; ++x) out[x] = in[4 * x];
                              }
                      });
}

void gpu_blur_benchmark_frame()
{
    static const bool requested = []
    {
#if defined(__EMSCRIPTEN__)
        benchmark().sizes = {1024, 2048};
        return emscripten_run_script_int("window.location.href.indexOf('gpubench') >= 0 ? 1 : 0") != 0;
#else
        benchmark().sizes = {2048, 4096};
        return std::getenv("HDRVIEW_GPU_BENCH") != nullptr;
#endif
    }();
    static int frame = 0;
    if (!requested)
        return;

    // the frame rate must not drop while nobody moves the mouse
    HelloImGui::GetRunnerParams()->fpsIdling.enableIdling = false;

    // one test per few frames, so that the window shows the results so far
    Benchmark &b = benchmark();
    if (++frame > 30 && frame % 5 == 0 && !b.done())
        b.run();
    ImGui::SetNextWindowPos(ImVec2(10.f, 60.f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetIO().DisplaySize.x - 20.f, 0.f));
    if (ImGui::Begin("GPU blur benchmark", nullptr,
                     ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoSavedSettings))
    {
        for (const auto &line : b.lines) ImGui::TextUnformatted(line.c_str());
        ImGui::TextUnformatted(b.done() ? "Done." : "Running...");
    }
    ImGui::End();
#if !defined(__EMSCRIPTEN__)
    if (b.done())
        HelloImGui::GetRunnerParams()->appShallExit = true;
#endif
}
