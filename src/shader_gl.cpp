#if defined(HELLOIMGUI_HAS_OPENGL)

#include "common.h"
#include "opengl_check.h"
#include "shader.h"
#include "texture.h"
#include <cstring>
#include <hello_imgui/hello_imgui.h>
#include <hello_imgui/hello_imgui_include_opengl.h> // cross-platform way to include OpenGL headers

#if !defined(GL_HALF_FLOAT)
#define GL_HALF_FLOAT 0x140B
#endif

#include <spdlog/fmt/fmt.h>

#if defined(HELLOIMGUI_USE_GLFW3) && !defined(__EMSCRIPTEN__)
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#endif

// from GL_KHR_parallel_shader_compile, which glad's headers predate
#if !defined(GL_COMPLETION_STATUS_KHR)
#define GL_COMPLETION_STATUS_KHR 0x91B1
#endif

using std::string;
using std::string_view;

/// A shader stage of \p type compiled from \p shader_string; a background build lets the driver finish it.
static GLuint start_gl_shader(GLenum type, string_view shader_string)
{
    if (shader_string.empty())
        return (GLuint)0;

    GLuint id;
    CHK(id = glCreateShader(type));
    const GLchar *files[] = {shader_string.data()};
    CHK(glShaderSource(id, 1, files, nullptr));
    CHK(glCompileShader(id));
    return id;
}

/// Throws if the stage \p id, of \p type and compiled from \p shader_string, failed to compile.
static void check_gl_shader(GLuint id, GLenum type, string_view name, string_view shader_string)
{
    if (!id)
        return;

    GLint status;
    CHK(glGetShaderiv(id, GL_COMPILE_STATUS, &status));

    if (status != GL_TRUE)
    {
        const char *type_str = nullptr;
        if (type == GL_VERTEX_SHADER)
            type_str = "vertex shader";
        else if (type == GL_FRAGMENT_SHADER)
            type_str = "fragment shader";
#ifndef __EMSCRIPTEN__
        else if (type == GL_GEOMETRY_SHADER)
            type_str = "geometry shader";
#endif
        else
            type_str = "unknown shader type";

        char error_shader[4096];
        CHK(glGetShaderInfoLog(id, sizeof(error_shader), nullptr, error_shader));

        throw std::runtime_error(
            fmt::format("compile_gl_shader(): unable to compile {} \"{}\":\n\n{}\n\nshader source:\n\n{}", type_str,
                        name, error_shader, add_line_numbers(shader_string)));
    }
}

bool Shader::builds_in_background()
{
#if defined(HELLOIMGUI_USE_GLFW3) && !defined(__EMSCRIPTEN__)
    // Off until requested: NVIDIA's driver, for example, links on the calling thread until told how many threads it
    // may use, and 0xFFFFFFFF lets the driver choose.
    static const bool on = []
    {
        typedef void(APIENTRYP MaxThreads)(GLuint);
        for (auto [extension, function] :
             {std::pair{"GL_KHR_parallel_shader_compile", "glMaxShaderCompilerThreadsKHR"},
              std::pair{"GL_ARB_parallel_shader_compile", "glMaxShaderCompilerThreadsARB"}})
            if (glfwExtensionSupported(extension))
                if (auto max_threads = (MaxThreads)glfwGetProcAddress(function))
                {
                    max_threads(0xFFFFFFFFu);
                    return true;
                }
        return false;
    }();
    return on;
#else
    return false;
#endif
}

Shader::Shader(RenderPass *render_pass, const std::string &name, const std::string &vs_source,
               const std::string &fs_source, BlendMode blend_mode, bool background) :
    m_render_pass(render_pass), m_name(name), m_blend_mode(blend_mode), m_shader_handle(0)
{
    m_pending_shaders[0] = start_gl_shader(GL_VERTEX_SHADER, vs_source);
    m_pending_shaders[1] = start_gl_shader(GL_FRAGMENT_SHADER, fs_source);
    m_pending_sources[0] = vs_source;
    m_pending_sources[1] = fs_source;

    m_shader_handle = glCreateProgram();
    CHK(glAttachShader(m_shader_handle, m_pending_shaders[0]));
    CHK(glAttachShader(m_shader_handle, m_pending_shaders[1]));
    CHK(glLinkProgram(m_shader_handle));

    // querying any result waits for the build, so for a background build we defer the queries to ready()
    if (!(background && builds_in_background()))
        finish_build();
}

bool Shader::ready()
{
    if (!m_pending_shaders[0])
        return true;

    GLint done = GL_FALSE;
    CHK(glGetProgramiv(m_shader_handle, GL_COMPLETION_STATUS_KHR, &done));
    if (done != GL_TRUE)
        return false;

    finish_build();
    return true;
}

void Shader::finish_build()
{
    check_gl_shader(m_pending_shaders[0], GL_VERTEX_SHADER, m_name, m_pending_sources[0]);
    check_gl_shader(m_pending_shaders[1], GL_FRAGMENT_SHADER, m_name, m_pending_sources[1]);
    CHK(glDeleteShader(m_pending_shaders[0]));
    CHK(glDeleteShader(m_pending_shaders[1]));
    m_pending_shaders[0] = m_pending_shaders[1] = 0;
#if defined(HELLOIMGUI_USE_GLAD)
    m_uses_point_size = m_pending_sources[0].find("gl_PointSize") != std::string::npos;
#endif
    m_pending_sources[0].clear();
    m_pending_sources[1].clear();

    GLint status;
    CHK(glGetProgramiv(m_shader_handle, GL_LINK_STATUS, &status));
    if (status != GL_TRUE)
    {
        char error_shader[4096];
        CHK(glGetProgramInfoLog(m_shader_handle, sizeof(error_shader), nullptr, error_shader));
        throw std::runtime_error("Shader::Shader(name=\"" + m_name + "\"): unable to link shader!\n\n" + error_shader);
    }

    GLint attribute_count, uniform_count;
    CHK(glGetProgramiv(m_shader_handle, GL_ACTIVE_ATTRIBUTES, &attribute_count));
    CHK(glGetProgramiv(m_shader_handle, GL_ACTIVE_UNIFORMS, &uniform_count));

    auto register_buffer = [&](BufferType type, const std::string &name, int index, GLenum gl_type)
    {
        if (m_buffers.find(name) != m_buffers.end())
            throw std::invalid_argument("Shader::Shader(): duplicate attribute/uniform name in shader code!");
        else if (name == "indices")
            throw std::invalid_argument("Shader::Shader(): argument name 'indices' is reserved!");

        Buffer &buf = m_buffers[name];
        for (int i = 0; i < 3; ++i) buf.shape[i] = 1;
        buf.ndim  = 1;
        buf.index = index;
        buf.type  = type;

        switch (gl_type)
        {
        case GL_FLOAT:
            buf.dtype = VariableType::Float32;
            buf.ndim  = 0;
            break;

        case GL_FLOAT_VEC2:
            buf.dtype    = VariableType::Float32;
            buf.shape[0] = 2;
            break;

        case GL_FLOAT_VEC3:
            buf.dtype    = VariableType::Float32;
            buf.shape[0] = 3;
            break;

        case GL_FLOAT_VEC4:
            buf.dtype    = VariableType::Float32;
            buf.shape[0] = 4;
            break;

        case GL_INT:
            buf.dtype = VariableType::Int32;
            buf.ndim  = 0;
            break;

        case GL_INT_VEC2:
            buf.dtype    = VariableType::Int32;
            buf.shape[0] = 2;
            break;

        case GL_INT_VEC3:
            buf.dtype    = VariableType::Int32;
            buf.shape[0] = 3;
            break;

        case GL_INT_VEC4:
            buf.dtype    = VariableType::Int32;
            buf.shape[0] = 4;
            break;

#if defined(HELLOIMGUI_USE_GLAD)
        case GL_UNSIGNED_INT:
            buf.dtype = VariableType::UInt32;
            buf.ndim  = 0;
            break;

        case GL_UNSIGNED_INT_VEC2:
            buf.dtype    = VariableType::UInt32;
            buf.shape[0] = 2;
            break;

        case GL_UNSIGNED_INT_VEC3:
            buf.dtype    = VariableType::UInt32;
            buf.shape[0] = 3;
            break;

        case GL_UNSIGNED_INT_VEC4:
            buf.dtype    = VariableType::UInt32;
            buf.shape[0] = 4;
            break;
#endif

        case GL_BOOL:
            buf.dtype = VariableType::Bool;
            buf.ndim  = 0;
            break;

        case GL_BOOL_VEC2:
            buf.dtype    = VariableType::Bool;
            buf.shape[0] = 2;
            break;

        case GL_BOOL_VEC3:
            buf.dtype    = VariableType::Bool;
            buf.shape[0] = 3;
            break;

        case GL_BOOL_VEC4:
            buf.dtype    = VariableType::Bool;
            buf.shape[0] = 4;
            break;

        case GL_FLOAT_MAT2:
            buf.dtype    = VariableType::Float32;
            buf.shape[0] = buf.shape[1] = 2;
            buf.ndim                    = 2;
            break;

        case GL_FLOAT_MAT3:
            buf.dtype    = VariableType::Float32;
            buf.shape[0] = buf.shape[1] = 3;
            buf.ndim                    = 2;
            break;

        case GL_FLOAT_MAT4:
            buf.dtype    = VariableType::Float32;
            buf.shape[0] = buf.shape[1] = 4;
            buf.ndim                    = 2;
            break;

        case GL_SAMPLER_2D:
            buf.dtype = VariableType::Invalid;
            buf.ndim  = 0;
            buf.type  = FragmentTexture;
            break;

        default: throw std::invalid_argument("Shader::Shader(): unsupported uniform/attribute type!");
        };

        if (type == VertexBuffer)
        {
            for (int i = (int)buf.ndim - 1; i >= 0; --i) { buf.shape[i + 1] = buf.shape[i]; }
            buf.shape[0] = 0;
            buf.ndim++;
        }
    };

    for (int i = 0; i < attribute_count; ++i)
    {
        char   attr_name[128];
        GLenum type = 0;
        GLint  size = 0;
        CHK(glGetActiveAttrib(m_shader_handle, i, sizeof(attr_name), nullptr, &size, &type, attr_name));
        GLint index;
        CHK(index = glGetAttribLocation(m_shader_handle, attr_name));
        register_buffer(VertexBuffer, attr_name, index, type);
    }

    for (int i = 0; i < uniform_count; ++i)
    {
        char   uniform_name[128];
        GLenum type = 0;
        GLint  size = 0;
        CHK(glGetActiveUniform(m_shader_handle, i, sizeof(uniform_name), nullptr, &size, &type, uniform_name));
        GLint index;
        CHK(index = glGetUniformLocation(m_shader_handle, uniform_name));
        register_buffer(UniformBuffer, uniform_name, index, type);
    }

    Buffer &buf  = m_buffers["indices"];
    buf.index    = -1;
    buf.ndim     = 1;
    buf.shape[0] = 0;
    buf.shape[1] = buf.shape[2] = 1;
    buf.type                    = IndexBuffer;
    buf.dtype                   = VariableType::UInt32;

#if defined(HELLOIMGUI_USE_GLAD)
    CHK(glGenVertexArrays(1, &m_vertex_array_handle));
#endif
}

Shader::~Shader()
{
    for (GLuint stage : m_pending_shaders)
        if (stage)
            CHK(glDeleteShader(stage));
    CHK(glDeleteProgram(m_shader_handle));
#if defined(HELLOIMGUI_USE_GLAD)
    CHK(glDeleteVertexArrays(1, &m_vertex_array_handle));
#endif
}

void Shader::set_buffer(const std::string &name, VariableType dtype, size_t ndim, const size_t *shape, const void *data)
{
    auto it = m_buffers.find(name);
    if (it == m_buffers.end())
        throw std::invalid_argument("Shader::set_buffer(): could not find argument named \"" + name + "\"");

    Buffer &buf = m_buffers[name];

    bool mismatch = ndim != buf.ndim || dtype != buf.dtype;
    for (size_t i = (buf.type == UniformBuffer ? 0 : 1); i < ndim; ++i) mismatch |= shape[i] != buf.shape[i];

    if (mismatch)
    {
        Buffer arg;
        arg.type = buf.type;
        arg.ndim = ndim;
        for (size_t i = 0; i < 3; ++i) arg.shape[i] = i < arg.ndim ? shape[i] : 1;
        arg.dtype = dtype;
        throw std::invalid_argument("Buffer::set_buffer(\"" + name + "\"): shape/dtype mismatch: expected " +
                                    buf.to_string() + ", got " + arg.to_string());
    }

    size_t size = type_size(dtype);
    for (size_t i = 0; i < 3; ++i)
    {
        buf.shape[i] = i < ndim ? shape[i] : 1;
        size *= buf.shape[i];
    }

    if (buf.type == UniformBuffer)
    {
        if (buf.buffer && buf.size != size)
        {
            delete[] (uint8_t *)buf.buffer;
            buf.buffer = nullptr;
        }
        if (!buf.buffer)
            buf.buffer = new uint8_t[size];
        memcpy(buf.buffer, data, size);
    }
    else
    {
        GLuint buffer_id = 0;
        if (buf.buffer)
        {
            buffer_id = (GLuint)((uintptr_t)buf.buffer);
        }
        else
        {
            CHK(glGenBuffers(1, &buffer_id));
            buf.buffer = (void *)((uintptr_t)buffer_id);
        }
        GLenum buf_type = (name == "indices") ? GL_ELEMENT_ARRAY_BUFFER : GL_ARRAY_BUFFER;
        CHK(glBindBuffer(buf_type, buffer_id));
        CHK(glBufferData(buf_type, size, data, GL_DYNAMIC_DRAW));
    }

    buf.dtype = dtype;
    buf.ndim  = ndim;
    buf.size  = size;
    buf.dirty = true;
}

void Shader::set_texture(const std::string &name, Texture *texture)
{
    // Vulkan-style GLSL sources declare textures and samplers separately, but SPIRV-Cross fuses them into one
    // combined `sampler2D` uniform named "<texture>_<sampler>", so we retry with that name.
    std::string lookup_name = name;
    if (m_buffers.find(lookup_name) == m_buffers.end())
    {
        std::string sampler_name;
        if (name.length() > 8 && name.compare(name.length() - 8, 8, "_texture") == 0)
            sampler_name = name.substr(0, name.length() - 8) + "_sampler";
        else
            sampler_name = name + "_sampler";
        lookup_name = name + "_" + sampler_name;
    }

    auto it = m_buffers.find(lookup_name);
    if (it == m_buffers.end())
        throw std::invalid_argument("Shader::set_texture(): could not find argument named \"" + name + "\"");
    Buffer &buf = m_buffers[lookup_name];
    if (!(buf.type == VertexTexture || buf.type == FragmentTexture))
        throw std::invalid_argument("Shader::set_texture(): argument named \"" + name + "\" is not a texture!");

    buf.buffer = (void *)((uintptr_t)texture->texture_handle());
    buf.dirty  = true;
}

void Shader::begin()
{
    int texture_unit = 0;

    CHK(glUseProgram(m_shader_handle));

#if defined(HELLOIMGUI_USE_GLAD)
    CHK(glBindVertexArray(m_vertex_array_handle));
#endif

    for (auto &[key, buf] : m_buffers)
    {
        bool indices = key == "indices";
        if (!buf.buffer)
        {
            if (!indices)
                fprintf(stderr,
                        "Shader::begin(): shader \"%s\" has an unbound "
                        "argument \"%s\"!\n",
                        m_name.c_str(), key.c_str());
            continue;
        }

        GLuint buffer_id = (GLuint)((uintptr_t)buf.buffer);
        GLenum gl_type   = 0;

#if defined(HELLOIMGUI_USE_GLAD)
        if (!buf.dirty && buf.type != VertexTexture && buf.type != FragmentTexture)
            continue;
#endif

        bool uniform_error = false;
        switch (buf.type)
        {
        case IndexBuffer: CHK(glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer_id)); break;

        case VertexBuffer:
            CHK(glBindBuffer(GL_ARRAY_BUFFER, buffer_id));
            CHK(glEnableVertexAttribArray(buf.index));

            switch (buf.dtype)
            {
            case VariableType::Int8: gl_type = GL_BYTE; break;
            case VariableType::UInt8: gl_type = GL_UNSIGNED_BYTE; break;
            case VariableType::Int16: gl_type = GL_SHORT; break;
            case VariableType::UInt16: gl_type = GL_UNSIGNED_SHORT; break;
            case VariableType::Int32: gl_type = GL_INT; break;
            case VariableType::UInt32: gl_type = GL_UNSIGNED_INT; break;
            case VariableType::Float16: gl_type = GL_HALF_FLOAT; break;
            case VariableType::Float32: gl_type = GL_FLOAT; break;
            default: throw std::invalid_argument("Shader::begin(): unsupported vertex buffer type!");
            }

            if (buf.ndim != 2)
                throw std::invalid_argument("\"" + m_name + "\": vertex attribute \"" + key +
                                            "\" has invalid dimensions (expected ndim=2, got " +
                                            std::to_string(buf.ndim) + ")");

            CHK(glVertexAttribPointer(buf.index, (GLint)buf.shape[1], gl_type, GL_FALSE, 0,
                                      (const void *)buf.pointer_offset));
            CHK(glVertexAttribDivisor(buf.index, (GLuint)buf.instance_divisor));
            break;

        case VertexTexture:
        case FragmentTexture:
            CHK(glActiveTexture(GL_TEXTURE0 + texture_unit));
            CHK(glBindTexture(GL_TEXTURE_2D, (GLuint)((uintptr_t)buf.buffer)));
            if (buf.dirty)
                CHK(glUniform1i(buf.index, texture_unit));
            texture_unit++;
            break;

        case UniformBuffer:
            if (buf.ndim > 2)
                throw std::runtime_error("\"" + m_name + "\": uniform attribute \"" + key +
                                         "\" has an invalid shape (expected ndim=0/1/2, got " +
                                         std::to_string(buf.ndim) + ")");
            switch (buf.dtype)
            {
            case VariableType::Float32:
                if (buf.ndim < 2)
                {
                    const float *v = (const float *)buf.buffer;
                    switch (buf.shape[0])
                    {
                    case 1: CHK(glUniform1f(buf.index, v[0])); break;
                    case 2: CHK(glUniform2f(buf.index, v[0], v[1])); break;
                    case 3: CHK(glUniform3f(buf.index, v[0], v[1], v[2])); break;
                    case 4: CHK(glUniform4f(buf.index, v[0], v[1], v[2], v[3])); break;
                    default: uniform_error = true; break;
                    }
                }
                else if (buf.ndim == 2 && buf.shape[0] == buf.shape[1])
                {
                    const float *v = (const float *)buf.buffer;
                    switch (buf.shape[0])
                    {
                    case 2: CHK(glUniformMatrix2fv(buf.index, 1, GL_FALSE, v)); break;
                    case 3: CHK(glUniformMatrix3fv(buf.index, 1, GL_FALSE, v)); break;
                    case 4: CHK(glUniformMatrix4fv(buf.index, 1, GL_FALSE, v)); break;
                    default: uniform_error = true; break;
                    }
                }
                else
                {
                    uniform_error = true;
                }
                break;

#if defined(HELLOIMGUI_USE_GLES2) || defined(HELLOIMGUI_USE_GLES3)
            case VariableType::UInt32:
#endif
            case VariableType::Int32:
            {
                const int32_t *v = (const int32_t *)buf.buffer;
                if (buf.ndim < 2)
                {
                    switch (buf.shape[0])
                    {
                    case 1: CHK(glUniform1i(buf.index, v[0])); break;
                    case 2: CHK(glUniform2i(buf.index, v[0], v[1])); break;
                    case 3: CHK(glUniform3i(buf.index, v[0], v[1], v[2])); break;
                    case 4: CHK(glUniform4i(buf.index, v[0], v[1], v[2], v[3])); break;
                    default: uniform_error = true; break;
                    }
                }
                else
                {
                    uniform_error = true;
                }
            }
            break;

#if !defined(HELLOIMGUI_USE_GLES2) && !defined(HELLOIMGUI_USE_GLES3)
            case VariableType::UInt32:
            {
                const uint32_t *v = (const uint32_t *)buf.buffer;
                if (buf.ndim < 2)
                {
                    switch (buf.shape[0])
                    {
                    case 1: CHK(glUniform1ui(buf.index, v[0])); break;
                    case 2: CHK(glUniform2ui(buf.index, v[0], v[1])); break;
                    case 3: CHK(glUniform3ui(buf.index, v[0], v[1], v[2])); break;
                    case 4: CHK(glUniform4ui(buf.index, v[0], v[1], v[2], v[3])); break;
                    default: uniform_error = true; break;
                    }
                }
                else
                {
                    uniform_error = true;
                }
            }
            break;
#endif

            case VariableType::Bool:
            {
                const uint8_t *v = (const uint8_t *)buf.buffer;
                if (buf.ndim < 2)
                {
                    switch (buf.shape[0])
                    {
                    case 1: CHK(glUniform1i(buf.index, v[0])); break;
                    case 2: CHK(glUniform2i(buf.index, v[0], v[1])); break;
                    case 3: CHK(glUniform3i(buf.index, v[0], v[1], v[2])); break;
                    case 4: CHK(glUniform4i(buf.index, v[0], v[1], v[2], v[3])); break;
                    default: uniform_error = true; break;
                    }
                }
                else
                {
                    uniform_error = true;
                }
            }
            break;

            default: uniform_error = true; break;
            }

            if (uniform_error)
                throw std::invalid_argument("\"" + m_name + "\": uniform attribute \"" + key +
                                            "\" has an unsupported dtype/shape configuration: " + buf.to_string());
            break;

        default:
            throw std::invalid_argument("\"" + m_name + "\": uniform attribute \"" + key +
                                        "\" has an unsupported dtype/shape configuration:" + buf.to_string());
        }

        buf.dirty = false;
    }

    if (m_blend_mode == BlendMode::AlphaBlend)
    {
        CHK(glEnable(GL_BLEND));
        CHK(glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA));
    }

#ifndef __EMSCRIPTEN__
    if (m_uses_point_size)
        CHK(glEnable(GL_PROGRAM_POINT_SIZE));
#endif
}

void Shader::end()
{
    if (m_blend_mode == BlendMode::AlphaBlend)
        CHK(glDisable(GL_BLEND));
#ifndef __EMSCRIPTEN__
    if (m_uses_point_size)
        CHK(glDisable(GL_PROGRAM_POINT_SIZE));
    CHK(glBindVertexArray(0));
#else
    for (const auto &[key, buf] : m_buffers)
    {
        if (buf.type != VertexBuffer)
            continue;
        CHK(glDisableVertexAttribArray(buf.index));
    }
#endif
    CHK(glUseProgram(0));
}

void Shader::draw_array(PrimitiveType primitive_type, size_t offset, size_t count, bool indexed, size_t instances)
{
    GLenum primitive_type_gl;
    switch (primitive_type)
    {
    case PrimitiveType::Point: primitive_type_gl = GL_POINTS; break;
    case PrimitiveType::Line: primitive_type_gl = GL_LINES; break;
    case PrimitiveType::LineStrip: primitive_type_gl = GL_LINE_STRIP; break;
    case PrimitiveType::LineLoop: primitive_type_gl = GL_LINE_LOOP; break;
    case PrimitiveType::Triangle: primitive_type_gl = GL_TRIANGLES; break;
    case PrimitiveType::TriangleStrip: primitive_type_gl = GL_TRIANGLE_STRIP; break;
    case PrimitiveType::TriangleFan: primitive_type_gl = GL_TRIANGLE_FAN; break;
    default: throw std::invalid_argument("Shader::draw_array(): invalid primitive type!");
    }

    if (!indexed)
    {
        if (instances == 0)
            CHK(glDrawArrays(primitive_type_gl, (GLint)offset, (GLsizei)count));
        else
            CHK(glDrawArraysInstanced(primitive_type_gl, (GLint)offset, (GLsizei)count, (GLsizei)instances));
    }
    else
    {
        if (instances == 0)
            CHK(glDrawElements(primitive_type_gl, (GLsizei)count, GL_UNSIGNED_INT,
                               (const void *)(offset * sizeof(uint32_t))));
        else
            CHK(glDrawElementsInstanced(primitive_type_gl, (GLsizei)count, GL_UNSIGNED_INT,
                                        (const void *)(offset * sizeof(uint32_t)), (GLsizei)instances));
    }
}

#endif // defined(HELLOIMGUI_HAS_OPENGL)
