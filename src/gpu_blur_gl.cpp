#if defined(HELLOIMGUI_HAS_OPENGL)

#include "gpu_blur.h"
#include "timer.h"

#include <hello_imgui/hello_imgui_include_opengl.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten/html5_webgl.h>
#endif

#include <algorithm>

namespace
{
#if defined(__EMSCRIPTEN__)
#define GLSL_HEADER "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n"
#else
#define GLSL_HEADER "#version 410 core\n"
#endif

const char *k_vertex = GLSL_HEADER R"(
void main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0); }
)";

// along the rows, from the four channel textures into one RGBA texture
const char *k_horizontal = GLSL_HEADER R"(
uniform sampler2D c0, c1, c2, c3, weights;
uniform int radius;
out vec4 color;
void main()
{
    ivec2 p   = ivec2(gl_FragCoord.xy);
    int   end = textureSize(c0, 0).x - 1;
    vec4  sum = vec4(0.0);
    for (int i = -radius; i <= radius; ++i)
    {
        ivec2 q = ivec2(clamp(p.x + i, 0, end), p.y);
        sum += texelFetch(weights, ivec2(i + radius, 0), 0).r *
               vec4(texelFetch(c0, q, 0).r, texelFetch(c1, q, 0).r, texelFetch(c2, q, 0).r, texelFetch(c3, q, 0).r);
    }
    color = sum;
}
)";

const char *k_vertical = GLSL_HEADER R"(
uniform sampler2D c0, weights;
uniform int radius;
out vec4 color;
void main()
{
    ivec2 p   = ivec2(gl_FragCoord.xy);
    int   end = textureSize(c0, 0).y - 1;
    vec4  sum = vec4(0.0);
    for (int i = -radius; i <= radius; ++i)
        sum += texelFetch(weights, ivec2(i + radius, 0), 0).r * texelFetch(c0, ivec2(p.x, clamp(p.y + i, 0, end)), 0);
    color = sum;
}
)";

GLuint compile(const char *fragment, std::string &error)
{
    GLuint program = glCreateProgram();
    for (auto [type, source] : {std::pair{GL_VERTEX_SHADER, k_vertex}, std::pair{GL_FRAGMENT_SHADER, fragment}})
    {
        GLuint shader = glCreateShader(GLenum(type));
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);
        GLint ok = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok)
        {
            char log[1024] = {};
            glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
            error = log;
        }
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok && error.empty())
        error = "could not link the program";
    return program;
}

GLuint make_texture(GLint internal, GLenum format, int2 size, const float *data)
{
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, internal, size.x, size.y, 0, format, GL_FLOAT, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}
} // namespace

std::string gpu_name()
{ return std::string((const char *)glGetString(GL_RENDERER)) + ", " + (const char *)glGetString(GL_VERSION); }

std::string gpu_blur(const std::array<Array2Df, 4> &src, const std::vector<float> &taps, std::array<Array2Df, 4> &dst,
                     GpuBlurTimes &times)
{
#if defined(__EMSCRIPTEN__)
    if (!emscripten_webgl_enable_extension(emscripten_webgl_get_current_context(), "EXT_color_buffer_float"))
        return "this browser cannot render to 32-bit float textures";
#endif
    while (glGetError() != GL_NO_ERROR) {}

    // the state that Hello ImGui relies on between its own draws
    GLint     fbo, program, vao, viewport[4], unit;
    GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST), blend = glIsEnabled(GL_BLEND), cull = glIsEnabled(GL_CULL_FACE),
              depth = glIsEnabled(GL_DEPTH_TEST);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glActiveTexture(GL_TEXTURE0);

    std::string error;
    GLuint      programs[2] = {compile(k_horizontal, error), compile(k_vertical, error)};
    const int2  size        = src[0].size();
    const int   radius      = int(taps.size() / 2);

    GLuint target[2], frame = 0, empty_vao = 0;
    glGenFramebuffers(1, &frame);
    glGenVertexArrays(1, &empty_vao);
    for (auto &t : target) t = make_texture(GL_RGBA32F, GL_RGBA, size, nullptr);
    glBindFramebuffer(GL_FRAMEBUFFER, frame);

    // glFinish() does not wait in a browser, so we wait by reading one pixel
    auto wait = []
    {
        float pixel[4];
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, pixel);
    };

    Timer  timer;
    GLuint channel[4];
    for (int c = 0; c < 4; ++c) channel[c] = make_texture(GL_R32F, GL_RED, size, src[size_t(c)].data());
    GLuint weights = make_texture(GL_R32F, GL_RED, int2{int(taps.size()), 1}, taps.data());
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target[0], 0);
    if (error.empty() && glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        error = "cannot render to an RGBA32F texture";

    if (error.empty())
    {
        glClear(GL_COLOR_BUFFER_BIT);
        wait();
        times.upload = timer.elapsed();

        timer.reset();
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_SCISSOR_TEST);
        glViewport(0, 0, size.x, size.y);
        glBindVertexArray(empty_vao);
        for (int pass = 0; pass < 2; ++pass)
        {
            const int inputs = pass == 0 ? 4 : 1;
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target[pass], 0);
            glUseProgram(programs[pass]);
            const char *names[] = {"c0", "c1", "c2", "c3"};
            for (int i = 0; i < inputs; ++i)
            {
                glActiveTexture(GLenum(GL_TEXTURE0 + i));
                glBindTexture(GL_TEXTURE_2D, pass == 0 ? channel[i] : target[0]);
                glUniform1i(glGetUniformLocation(programs[pass], names[i]), i);
            }
            glActiveTexture(GLenum(GL_TEXTURE0 + inputs));
            glBindTexture(GL_TEXTURE_2D, weights);
            glUniform1i(glGetUniformLocation(programs[pass], "weights"), inputs);
            glUniform1i(glGetUniformLocation(programs[pass], "radius"), radius);

            const int rows = gpu_blur_strip_rows(size.x, int(taps.size()), inputs);
            for (int y = 0; y < size.y; y += rows)
            {
                glScissor(0, y, size.x, std::min(rows, size.y - y));
                glDrawArrays(GL_TRIANGLES, 0, 3);
                glFlush();
            }
        }
        wait();
        times.blur = timer.elapsed();

        timer.reset();
        std::vector<float> rgba(size_t(size.x) * size_t(size.y) * 4);
        glReadPixels(0, 0, size.x, size.y, GL_RGBA, GL_FLOAT, rgba.data());
        for (int c = 0; c < 4; ++c)
        {
            dst[size_t(c)] = Array2Df{size};
            float *out     = dst[size_t(c)].data();
            for (size_t i = 0, n = rgba.size() / 4; i < n; ++i) out[i] = rgba[4 * i + size_t(c)];
        }
        times.readback = timer.elapsed();
        if (const GLenum e = glGetError(); e != GL_NO_ERROR)
            error = "OpenGL error " + std::to_string(e);
    }

    for (int i = 0; i < 5; ++i)
    {
        glActiveTexture(GLenum(GL_TEXTURE0 + i));
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    glDeleteTextures(4, channel);
    glDeleteTextures(2, target);
    glDeleteTextures(1, &weights);
    glDeleteProgram(programs[0]);
    glDeleteProgram(programs[1]);
    glBindFramebuffer(GL_FRAMEBUFFER, GLuint(fbo));
    glDeleteFramebuffers(1, &frame);
    glBindVertexArray(GLuint(vao));
    glDeleteVertexArrays(1, &empty_vao);
    glUseProgram(GLuint(program));
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    glActiveTexture(GLenum(unit));
    auto restore = [](GLenum cap, GLboolean on) { on ? glEnable(cap) : glDisable(cap); };
    restore(GL_SCISSOR_TEST, scissor);
    restore(GL_BLEND, blend);
    restore(GL_CULL_FACE, cull);
    restore(GL_DEPTH_TEST, depth);
    return error;
}

#endif
