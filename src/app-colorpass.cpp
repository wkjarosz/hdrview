#include "app.h"

#include "colormap.h"
#include "image.h"
#include "texture.h"

#include <random>

using namespace std;

void HDRViewApp::setup_rendering()
{
    try
    {
        // We query (and cache) the backend's max texture size while a graphics context is current on this main
        // thread. Image::finalize() reads the cached value on background loader threads.
        spdlog::info("Maximum supported texture size: {}", Texture::max_size());

        m_render_pass = make_unique<RenderPass>(false, true);
        m_render_pass->set_cull_mode(RenderPass::CullMode::Disabled);
        m_render_pass->set_depth_test(RenderPass::DepthTest::Always, false);
        m_render_pass->set_clear_color(float4(0.15f, 0.15f, 0.15f, 1.f));

        Image::make_default_textures();
        Colormap::initialize();

        // We build the viewer's shader immediately. The one with edit previews takes far longer to link, so we
        // build it on the driver's own threads where it has them, and otherwise at the first preview.
        m_shader = make_image_shader(m_render_pass.get(), false);
        finish_image_shader(*m_shader);
        if (Shader::builds_in_background())
            m_preview_build = make_image_shader(m_render_pass.get(), true);
        set_image_textures();
        spdlog::info("Successfully initialized graphics API!");
    }
    catch (const exception &e)
    {
        // m_shader would be null, and every later draw call dereferences it without a check, so continuing
        // would only replace this error with a segfault.
        spdlog::critical("Shader initialization failed!:\n\t{}.", e.what());
        exit(EXIT_FAILURE);
    }
}

std::unique_ptr<Shader> make_image_shader(RenderPass *render_pass, bool preview)
{
    const string asset = preview ? "shaders/image-preview" : "shaders/image-shader";
    return make_unique<Shader>(render_pass, preview ? "ImagePreview" : "ImageView", Shader::from_asset(asset + "_vert"),
                               Shader::from_asset(asset + "_frag"), Shader::BlendMode::AlphaBlend, preview);
}

void finish_image_shader(Shader &shader)
{
    const float positions[] = {-1.f, -1.f, 1.f, -1.f, -1.f, 1.f, 1.f, -1.f, 1.f, 1.f, -1.f, 1.f};
    shader.set_buffer("position", VariableType::Float32, {6, 2}, positions);
    shader.set_texture("dither_texture", Image::dither_texture());
}

bool HDRViewApp::supports_hdr() const
{
    // --sdr treats the display as SDR, so it overrides anything the hardware reports
    if (m_force_sdr)
        return false;

#if defined(__APPLE__)
    // Metal's EDR path: hasEdrSupport() inspects the attached screens' EDR headroom, and the colorpass
    // never runs here
    return HelloImGui::hasEdrSupport();
#else
    // As in tev, we can exceed SDR either through a float framebuffer or through an HDR transfer function,
    // provided the display has not reported an SDR peak. A max of 0 means "unknown", not "no headroom", and
    // some systems never report it, so we assume HDR there.
    const bool extended_range = m_float_buffer || m_display_cs.tf.type == TransferFunction::BT2100_PQ ||
                                m_display_cs.tf.type == TransferFunction::BT2100_HLG;
    return extended_range && (m_display_cs.max_nits > 80.f || m_display_cs.max_nits == 0.f);
#endif
}

float HDRViewApp::display_headroom() const
{
    // an SDR display's peak is its white; we report it, not unknown, so that the histogram still marks it
    if (m_force_sdr)
        return 1.f;

#if defined(__APPLE__)
    // Without the float buffer we draw into a plain 8-bit sRGB layer, so white is the peak regardless of the
    // panel. We choose that framebuffer once at startup from the screens attached then (hasEdrSupport()),
    // while the headroom below is the current screen's alone.
    if (!m_float_buffer)
        return 1.f;

    return cocoa_display_headroom(m_params.backendPointers.glfwWindow);
#else
    // on Wayland (and on Windows, once its peak is reported) these come from the compositor
    if (m_display_cs.max_nits <= 0.f || m_display_cs.sdr_white_nits <= 0.f)
        return 0.f;

    // a peak below SDR white is an inconsistent report, so we clamp it
    return std::max(1.f, m_display_cs.max_nits / m_display_cs.sdr_white_nits);
#endif
}

//
// The colorpass. When m_color_managed is true, we redirect everything HDRView draws (the image content, and Dear
// ImGui's UI, which ignores the display color space) into an offscreen texture, and a full-screen pass converts
// it for the real framebuffer just before the frame is presented. This follows nanogui-1's
// Screen::m_wants_color_management and ColorPass. Apart from update_colorpass(), which queries the display, every
// function below does nothing when m_color_managed is false, including on macOS EDR, which displays extended sRGB
// directly.
//
// The two halves run at different points in the frame (begin_colorpass_frame() from CustomBackground,
// end_colorpass_frame() from BeforeSwap), so update_colorpass() runs once per frame before both.
//

void HDRViewApp::update_colorpass()
{
    // queried on every backend, since the chromaticity diagram shows the display's gamut
    auto cs = query_display_colorspace(m_params.backendPointers.glfwWindow);
    if (cs != m_display_cs)
    {
        m_display_cs = cs;
        color_conversion_matrix(m_gamut_matrix, gamut_chromaticities(ColorGamut_sRGB_BT709), cs.chroma);
        spdlog::info("Display color space is now {} ({}).", cs.name(),
                     cs.needs_color_management() ? "colorpass active" : "no color management needed");
    }

#if defined(HELLOIMGUI_HAS_OPENGL)
    if (m_colorpass_failed)
        return;

    m_color_managed = cs.needs_color_management();
    if (!m_color_managed)
        return;

    float2 fbscale = ImGui::GetIO().DisplayFramebufferScale;
    int2   fb_size = int2(float2{ImGui::GetIO().DisplaySize} * fbscale);
    if (fb_size.x <= 0 || fb_size.y <= 0)
    {
        m_color_managed = false;
        return;
    }

    try
    {
        if (!m_colorpass_shader)
        {
            m_color_texture =
                make_unique<Texture>(Texture::PixelFormat::RGBA, Texture::ComponentFormat::Float16, fb_size,
                                     Texture::InterpolationMode::Nearest, Texture::InterpolationMode::Nearest,
                                     Texture::WrapMode::ClampToEdge, 1,
                                     Texture::TextureFlags::ShaderRead | Texture::TextureFlags::RenderTarget);

            // The frame draws everything into m_colorpass_pass; m_resolve_pass then converts it to the window's
            // framebuffer. The resolve pass overwrites every pixel, so it must not clear.
            m_colorpass_pass = make_unique<RenderPass>(false, true, m_color_texture.get());
            m_resolve_pass   = make_unique<RenderPass>(false, false);
            m_colorpass_pass->set_cull_mode(RenderPass::CullMode::Disabled);
            m_resolve_pass->set_cull_mode(RenderPass::CullMode::Disabled);
            // Opaque black, not RenderPass's transparent-black default: the offscreen target's alpha passes
            // through unchanged, and a zero alpha can make the window translucent on some compositors.
            m_colorpass_pass->set_clear_color(float4{0.f, 0.f, 0.f, 1.f});

            m_colorpass_shader =
                make_unique<Shader>(m_resolve_pass.get(), "ColorPass", Shader::from_asset("shaders/colorpass_vert"),
                                    Shader::from_asset("shaders/colorpass_frag"), Shader::BlendMode::None);

            const float positions[] = {-1.f, -1.f, 1.f, -1.f, -1.f, 1.f, 1.f, -1.f, 1.f, 1.f, -1.f, 1.f};
            m_colorpass_shader->set_buffer("position", VariableType::Float32, {6, 2}, positions);

            spdlog::info("Initialized the HDR colorpass (offscreen target + final display conversion).");
        }

        // resizes the attached texture and revalidates the FBO; does nothing when the size is unchanged
        m_colorpass_pass->resize(fb_size);
        m_resolve_pass->resize(fb_size);
    }
    catch (const exception &e)
    {
        spdlog::error("HDR colorpass initialization failed, falling back to direct (non-color-managed) "
                      "rendering:\n\t{}.",
                      e.what());
        cleanup_colorpass();
        m_color_managed    = false;
        m_colorpass_failed = true;
    }
#endif
}

void HDRViewApp::begin_colorpass_frame()
{
#if defined(HELLOIMGUI_HAS_OPENGL)
    if (!m_color_managed)
        return;

    // active for the rest of the frame, Dear ImGui's rendering included, until end_colorpass_frame() ends it
    // just before the swap
    m_colorpass_pass->begin();
#endif
}

void HDRViewApp::end_colorpass_frame()
{
#if defined(HELLOIMGUI_HAS_OPENGL)
    if (!m_color_managed)
        return;

    m_colorpass_pass->end();

    m_resolve_pass->begin();
    m_colorpass_shader->set_texture("color_texture", m_color_texture.get());
    m_colorpass_shader->set_uniform("cpp.tf_type", (int)m_display_cs.tf.type);
    m_colorpass_shader->set_uniform("cpp.tf_gamma", m_display_cs.tf.gamma);
    m_colorpass_shader->set_uniform("cpp.tf_white_nits", m_display_cs.transfer_white_nits());
    m_colorpass_shader->set_uniform("cpp.sdr_white_nits", m_display_cs.sdr_white_nits);
    m_colorpass_shader->set_uniform("cpp.min_nits", m_display_cs.min_nits);
    m_colorpass_shader->set_uniform("cpp.max_nits", m_display_cs.max_nits);
    m_colorpass_shader->set_uniform("cpp.gamut_matrix", m_gamut_matrix);
    // a different offset into the dither texture each frame, as for the image shader
    static mt19937 rng(97);
    m_colorpass_shader->set_uniform(
        "cpp.dither_step", m_dither ? display_dither(m_display_cs, m_color_managed, m_float_buffer).colorpass : 0.f);
    m_colorpass_shader->set_uniform(
        "cpp.randomness", float2{generate_canonical<float, 10>(rng) * 255, generate_canonical<float, 10>(rng) * 255});
    m_colorpass_shader->set_texture("dither_texture", Image::dither_texture());
    m_colorpass_shader->begin();
    m_colorpass_shader->draw_array(Shader::PrimitiveType::Triangle, 0, 6, false);
    m_colorpass_shader->end();
    m_resolve_pass->end();
#endif
}

void HDRViewApp::cleanup_colorpass()
{
    // The order matters: the shader and the passes reference the texture, and the target pass has an FBO
    // attachment to it. All of these must be released while the GL context exists, so we do this in BeforeExit.
    m_colorpass_shader.reset();
    m_resolve_pass.reset();
    m_colorpass_pass.reset();
    m_color_texture.reset();
    m_color_managed = false;
}
