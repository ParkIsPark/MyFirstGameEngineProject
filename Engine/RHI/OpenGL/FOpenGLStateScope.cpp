#include "../RHIResources.h"
#if !defined(ENGINE_WITH_GL) || ENGINE_WITH_GL
#include "FOpenGLStateScope.h"
#include <GL/glew.h>
#include <vector>

namespace
{
constexpr int TextureUnitCount = 16;
constexpr int DrawBufferCount = 8;
struct FOpenGLBlendState
{
    GLint srcRGB, dstRGB, srcAlpha, dstAlpha, equationRGB, equationAlpha;
};

FOpenGLBlendState CaptureBlendState(bool indexed, unsigned buffer)
{
    const auto get = [indexed, buffer](GLenum name, GLint* value) {
        if (indexed) glGetIntegeri_v(name, buffer, value);
        else glGetIntegerv(name, value);
    };
    FOpenGLBlendState state{};
    get(GL_BLEND_SRC_RGB, &state.srcRGB);
    get(GL_BLEND_DST_RGB, &state.dstRGB);
    get(GL_BLEND_SRC_ALPHA, &state.srcAlpha);
    get(GL_BLEND_DST_ALPHA, &state.dstAlpha);
    get(GL_BLEND_EQUATION_RGB, &state.equationRGB);
    get(GL_BLEND_EQUATION_ALPHA, &state.equationAlpha);
    return state;
}

void ApplyBlendState(bool indexed, unsigned buffer, const FOpenGLBlendState& state)
{
    if (!indexed) {
        glBlendFuncSeparate(state.srcRGB, state.dstRGB, state.srcAlpha, state.dstAlpha);
        glBlendEquationSeparate(state.equationRGB, state.equationAlpha);
        return;
    }
    const auto blendFunc = GLEW_VERSION_4_0 ? glBlendFuncSeparatei : glBlendFuncSeparateiARB;
    const auto blendEquation = GLEW_VERSION_4_0 ? glBlendEquationSeparatei : glBlendEquationSeparateiARB;
    blendFunc(buffer, state.srcRGB, state.dstRGB, state.srcAlpha, state.dstAlpha);
    blendEquation(buffer, state.equationRGB, state.equationAlpha);
}

struct FOpenGLSavedState
{
    GLint drawFramebuffer = 0;
    GLint readFramebuffer = 0;
    GLint readBuffer = GL_BACK;
    GLint viewport[4] = {};
    GLint program = 0;
    GLint vao = 0;
    GLint arrayBuffer = 0;
    std::vector<GLint> attributeEnabled;
    std::vector<GLint> attributeDivisor;
    GLint activeTexture = GL_TEXTURE0;
    GLint textures[TextureUnitCount] = {};
    GLint cubeTextures[TextureUnitCount] = {};
    GLint samplers[TextureUnitCount] = {};
    GLint drawBuffers[DrawBufferCount] = {};
    GLint depthFunction = GL_LESS;
    GLint frontFace = GL_CCW;
    GLint cullFace = GL_BACK;
    GLint scissorBox[4] = {};
    GLint patchVertices = 0;
    GLint polygonMode[2] = {GL_FILL, GL_FILL};
    GLdouble depthRange[2] = {0.0, 1.0};
    GLboolean colorMasks[DrawBufferCount][4] = {};
    GLboolean blends[DrawBufferCount] = {};
    GLboolean depthMask = GL_TRUE;
    GLboolean depthTest = GL_FALSE;
    GLboolean cull = GL_FALSE;
    GLboolean scissor = GL_FALSE;
    GLboolean framebufferSRGB = GL_FALSE;
    GLboolean rasterizerDiscard = GL_FALSE;
    GLboolean stencil = GL_FALSE;
    GLboolean sampleAlphaToCoverage = GL_FALSE;
    GLboolean sampleCoverage = GL_FALSE;
    GLboolean dither = GL_FALSE;
    GLboolean primitiveRestart = GL_FALSE;
    GLboolean depthClamp = GL_FALSE;
    GLboolean polygonOffsetFill = GL_FALSE;
};

FOpenGLSavedState CaptureState()
{
    FOpenGLSavedState state;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &state.drawFramebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &state.readFramebuffer);
    glGetIntegerv(GL_READ_BUFFER, &state.readBuffer);
    glGetIntegerv(GL_VIEWPORT, state.viewport);
    glGetIntegerv(GL_CURRENT_PROGRAM, &state.program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &state.vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &state.arrayBuffer);
    GLint profile=0; glGetIntegerv(GL_CONTEXT_PROFILE_MASK,&profile);
    if (state.vao != 0 || !(profile & GL_CONTEXT_CORE_PROFILE_BIT)) {
        GLint maxAttributes=0; glGetIntegerv(GL_MAX_VERTEX_ATTRIBS,&maxAttributes);
        state.attributeEnabled.resize(maxAttributes); state.attributeDivisor.resize(maxAttributes);
        for (GLint i=0;i<maxAttributes;++i) {
            glGetVertexAttribiv(i,GL_VERTEX_ATTRIB_ARRAY_ENABLED,&state.attributeEnabled[i]);
            glGetVertexAttribiv(i,GL_VERTEX_ATTRIB_ARRAY_DIVISOR,&state.attributeDivisor[i]);
        }
    }
    glGetIntegerv(GL_ACTIVE_TEXTURE, &state.activeTexture);
    for (int drawBuffer = 0; drawBuffer < DrawBufferCount; ++drawBuffer)
        glGetIntegerv(GL_DRAW_BUFFER0 + drawBuffer,
                      &state.drawBuffers[drawBuffer]);
    for (int unit = 0; unit < TextureUnitCount; ++unit)
    {
        glActiveTexture(GL_TEXTURE0 + unit);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &state.textures[unit]);
        glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP, &state.cubeTextures[unit]);
        glGetIntegerv(GL_SAMPLER_BINDING, &state.samplers[unit]);
    }
    glActiveTexture(static_cast<GLenum>(state.activeTexture));
    glGetIntegerv(GL_DEPTH_FUNC, &state.depthFunction);
    glGetIntegerv(GL_FRONT_FACE, &state.frontFace);
    glGetIntegerv(GL_CULL_FACE_MODE, &state.cullFace);
    glGetIntegerv(GL_SCISSOR_BOX, state.scissorBox);
    if (GLEW_VERSION_4_0) glGetIntegerv(GL_PATCH_VERTICES, &state.patchVertices);
    glGetIntegerv(GL_POLYGON_MODE, state.polygonMode);
    glGetDoublev(GL_DEPTH_RANGE, state.depthRange);
    for (int drawBuffer = 0; drawBuffer < DrawBufferCount; ++drawBuffer)
    {
        glGetBooleani_v(GL_COLOR_WRITEMASK, drawBuffer,
                        state.colorMasks[drawBuffer]);
        state.blends[drawBuffer] = glIsEnabledi(GL_BLEND, drawBuffer);
    }
    glGetBooleanv(GL_DEPTH_WRITEMASK, &state.depthMask);
    state.depthTest = glIsEnabled(GL_DEPTH_TEST);
    state.cull = glIsEnabled(GL_CULL_FACE);
    state.scissor = glIsEnabled(GL_SCISSOR_TEST);
    state.framebufferSRGB = glIsEnabled(GL_FRAMEBUFFER_SRGB);
    state.rasterizerDiscard = glIsEnabled(GL_RASTERIZER_DISCARD);
    state.stencil = glIsEnabled(GL_STENCIL_TEST);
    state.sampleAlphaToCoverage = glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE);
    state.sampleCoverage = glIsEnabled(GL_SAMPLE_COVERAGE);
    state.dither = glIsEnabled(GL_DITHER);
    state.primitiveRestart = glIsEnabled(GL_PRIMITIVE_RESTART);
    state.depthClamp = glIsEnabled(GL_DEPTH_CLAMP);
    state.polygonOffsetFill = glIsEnabled(GL_POLYGON_OFFSET_FILL);
    return state;
}

void RestoreState(const FOpenGLSavedState& state)
{
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(state.drawFramebuffer));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(state.readFramebuffer));
    glReadBuffer(static_cast<GLenum>(state.readBuffer));
    if (state.drawFramebuffer == 0)
        glDrawBuffer(static_cast<GLenum>(state.drawBuffers[0]));
    else
    {
        GLenum drawBuffers[DrawBufferCount] = {};
        for (int drawBuffer = 0; drawBuffer < DrawBufferCount; ++drawBuffer)
            drawBuffers[drawBuffer] = static_cast<GLenum>(state.drawBuffers[drawBuffer]);
        glDrawBuffers(DrawBufferCount, drawBuffers);
    }
    glViewport(state.viewport[0], state.viewport[1], state.viewport[2], state.viewport[3]);
    glUseProgram(static_cast<GLuint>(state.program));
    glBindVertexArray(static_cast<GLuint>(state.vao));
    for (std::size_t i=0;i<state.attributeEnabled.size();++i) {
        if (state.attributeEnabled[i]) glEnableVertexAttribArray(static_cast<GLuint>(i));
        else glDisableVertexAttribArray(static_cast<GLuint>(i));
        glVertexAttribDivisor(static_cast<GLuint>(i),static_cast<GLuint>(state.attributeDivisor[i]));
    }
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(state.arrayBuffer));
    for (int unit = 0; unit < TextureUnitCount; ++unit)
    {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(state.textures[unit]));
        glBindTexture(GL_TEXTURE_CUBE_MAP, static_cast<GLuint>(state.cubeTextures[unit]));
        glBindSampler(unit, static_cast<GLuint>(state.samplers[unit]));
    }
    glActiveTexture(static_cast<GLenum>(state.activeTexture));
    if (state.depthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    for (int drawBuffer = 0; drawBuffer < DrawBufferCount; ++drawBuffer)
    {
        if (state.blends[drawBuffer]) glEnablei(GL_BLEND, drawBuffer);
        else glDisablei(GL_BLEND, drawBuffer);
        glColorMaski(drawBuffer,
                     state.colorMasks[drawBuffer][0],
                     state.colorMasks[drawBuffer][1],
                     state.colorMasks[drawBuffer][2],
                     state.colorMasks[drawBuffer][3]);
    }
    if (state.cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
    if (state.scissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
    if (state.framebufferSRGB) glEnable(GL_FRAMEBUFFER_SRGB); else glDisable(GL_FRAMEBUFFER_SRGB);
    if (state.rasterizerDiscard) glEnable(GL_RASTERIZER_DISCARD); else glDisable(GL_RASTERIZER_DISCARD);
    if (state.stencil) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST);
    if (state.sampleAlphaToCoverage) glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE); else glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    if (state.sampleCoverage) glEnable(GL_SAMPLE_COVERAGE); else glDisable(GL_SAMPLE_COVERAGE);
    if (state.dither) glEnable(GL_DITHER); else glDisable(GL_DITHER);
    if (state.primitiveRestart) glEnable(GL_PRIMITIVE_RESTART); else glDisable(GL_PRIMITIVE_RESTART);
    if (state.depthClamp) glEnable(GL_DEPTH_CLAMP); else glDisable(GL_DEPTH_CLAMP);
    if (state.polygonOffsetFill) glEnable(GL_POLYGON_OFFSET_FILL); else glDisable(GL_POLYGON_OFFSET_FILL);
    glDepthFunc(static_cast<GLenum>(state.depthFunction));
    glDepthMask(state.depthMask);
    glDepthRange(state.depthRange[0], state.depthRange[1]);
    glScissor(state.scissorBox[0], state.scissorBox[1],
              state.scissorBox[2], state.scissorBox[3]);
    if (state.patchVertices) glPatchParameteri(GL_PATCH_VERTICES, state.patchVertices);
    glPolygonMode(GL_FRONT, static_cast<GLenum>(state.polygonMode[0]));
    glPolygonMode(GL_BACK, static_cast<GLenum>(state.polygonMode[1]));
    glFrontFace(static_cast<GLenum>(state.frontFace));
    glCullFace(static_cast<GLenum>(state.cullFace));
}

}

struct FOpenGLStateScope::FImpl
{
    FOpenGLSavedState state = CaptureState();
    FOpenGLBlendState blendStates[DrawBufferCount] = {};
    unsigned savedBlendCount = 0;
    bool indexedBlend = false;
};

FOpenGLStateScope::FOpenGLStateScope() : impl_(new FImpl) {}
FOpenGLStateScope::~FOpenGLStateScope()
{
    for (unsigned i = 0; i < impl_->savedBlendCount; ++i)
        ApplyBlendState(impl_->indexedBlend, i, impl_->blendStates[i]);
    RestoreState(impl_->state);
}

void FOpenGLStateScope::SetBlendMode(ERHIBlendMode mode, unsigned drawBufferCount)
{
    if (!drawBufferCount) return;
    auto& state = *impl_;
    state.indexedBlend = GLEW_VERSION_4_0 || GLEW_ARB_draw_buffers_blend;
    const unsigned count = state.indexedBlend ? drawBufferCount : 1;
    for (unsigned i = state.savedBlendCount; i < count; ++i)
        state.blendStates[i] = CaptureBlendState(state.indexedBlend, i);
    if (count > state.savedBlendCount) state.savedBlendCount = count;

    FOpenGLBlendState blend{GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_FUNC_ADD, GL_FUNC_ADD};
    if (mode == ERHIBlendMode::PremultipliedAlpha)
        blend = {GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_FUNC_ADD, GL_FUNC_ADD};
    if (mode == ERHIBlendMode::Additive)
        blend = {GL_ONE, GL_ONE, GL_ONE, GL_ONE, GL_FUNC_ADD, GL_FUNC_ADD};
    if (mode == ERHIBlendMode::Optical)
        blend = {GL_ONE, GL_SRC_ALPHA, GL_ZERO, GL_ONE, GL_FUNC_ADD, GL_FUNC_ADD};
    for (unsigned i = 0; i < count; ++i)
        ApplyBlendState(state.indexedBlend, i, blend);
}

#endif // ENGINE_WITH_GL
