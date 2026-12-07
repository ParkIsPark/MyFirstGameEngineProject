#pragma once
#include <GL/glew.h>

struct FState
{
    static constexpr int TextureUnits = 4;
    static constexpr int DrawBuffers = 8;
    GLint drawFbo=0,readFbo=0,viewport[4]={},program=0,vao=0,active=GL_TEXTURE0;
    GLint textures[TextureUnits]={},samplers[TextureUnits]={},drawBuffers[DrawBuffers]={};
    GLint unpackAlignment=4,unpackRowLength=0,unpackImageHeight=0;
    GLint unpackSkipPixels=0,unpackSkipRows=0,unpackSkipImages=0;
    GLboolean depthMask=GL_TRUE,depth=GL_FALSE,cull=GL_FALSE,scissor=GL_FALSE,srgb=GL_FALSE;
    GLint depthFunction=GL_LESS,frontFace=GL_CCW,scissorBox[4]={},polygonMode[2]={GL_FILL,GL_FILL};
    GLdouble depthRange[2]={0.0,1.0};
    GLboolean rasterizerDiscard=GL_FALSE,stencil=GL_FALSE,sampleAlpha=GL_FALSE;
    GLboolean sampleCoverage=GL_FALSE,dither=GL_FALSE,primitiveRestart=GL_FALSE;
    GLboolean depthClamp=GL_FALSE,polygonOffset=GL_FALSE;
    GLboolean blend[DrawBuffers]={},colorMask[DrawBuffers][4]={};
    FState()
    {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&drawFbo); glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&readFbo);
        glGetIntegerv(GL_VIEWPORT,viewport); glGetIntegerv(GL_CURRENT_PROGRAM,&program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao); glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        glGetIntegerv(GL_UNPACK_ALIGNMENT,&unpackAlignment);glGetIntegerv(GL_UNPACK_ROW_LENGTH,&unpackRowLength);glGetIntegerv(GL_UNPACK_IMAGE_HEIGHT,&unpackImageHeight);glGetIntegerv(GL_UNPACK_SKIP_PIXELS,&unpackSkipPixels);glGetIntegerv(GL_UNPACK_SKIP_ROWS,&unpackSkipRows);glGetIntegerv(GL_UNPACK_SKIP_IMAGES,&unpackSkipImages);
        for(int i=0;i<DrawBuffers;++i){glGetIntegerv(GL_DRAW_BUFFER0+i,&drawBuffers[i]);blend[i]=glIsEnabledi(GL_BLEND,i);glGetBooleani_v(GL_COLOR_WRITEMASK,i,colorMask[i]);}
        for(int i=0;i<TextureUnits;++i){glActiveTexture(GL_TEXTURE0+i);glGetIntegerv(GL_TEXTURE_BINDING_2D,&textures[i]);glGetIntegeri_v(GL_SAMPLER_BINDING,i,&samplers[i]);}
        glActiveTexture(active);glGetBooleanv(GL_DEPTH_WRITEMASK,&depthMask);depth=glIsEnabled(GL_DEPTH_TEST);cull=glIsEnabled(GL_CULL_FACE);scissor=glIsEnabled(GL_SCISSOR_TEST);srgb=glIsEnabled(GL_FRAMEBUFFER_SRGB);
        glGetIntegerv(GL_DEPTH_FUNC,&depthFunction);glGetIntegerv(GL_FRONT_FACE,&frontFace);glGetIntegerv(GL_SCISSOR_BOX,scissorBox);glGetIntegerv(GL_POLYGON_MODE,polygonMode);glGetDoublev(GL_DEPTH_RANGE,depthRange);
        rasterizerDiscard=glIsEnabled(GL_RASTERIZER_DISCARD);stencil=glIsEnabled(GL_STENCIL_TEST);sampleAlpha=glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE);sampleCoverage=glIsEnabled(GL_SAMPLE_COVERAGE);dither=glIsEnabled(GL_DITHER);primitiveRestart=glIsEnabled(GL_PRIMITIVE_RESTART);depthClamp=glIsEnabled(GL_DEPTH_CLAMP);polygonOffset=glIsEnabled(GL_POLYGON_OFFSET_FILL);
    }
    ~FState()
    {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,drawFbo);glBindFramebuffer(GL_READ_FRAMEBUFFER,readFbo);
        if(drawFbo==0)glDrawBuffer(drawBuffers[0]);else{GLenum b[DrawBuffers];for(int i=0;i<DrawBuffers;++i)b[i]=drawBuffers[i];glDrawBuffers(DrawBuffers,b);}
        glViewport(viewport[0],viewport[1],viewport[2],viewport[3]);glUseProgram(program);glBindVertexArray(vao);
        for(int i=0;i<TextureUnits;++i){glActiveTexture(GL_TEXTURE0+i);glBindTexture(GL_TEXTURE_2D,textures[i]);glBindSampler(i,samplers[i]);}
        glActiveTexture(active);if(depth)glEnable(GL_DEPTH_TEST);else glDisable(GL_DEPTH_TEST);glDepthMask(depthMask);
        glPixelStorei(GL_UNPACK_ALIGNMENT,unpackAlignment);glPixelStorei(GL_UNPACK_ROW_LENGTH,unpackRowLength);glPixelStorei(GL_UNPACK_IMAGE_HEIGHT,unpackImageHeight);glPixelStorei(GL_UNPACK_SKIP_PIXELS,unpackSkipPixels);glPixelStorei(GL_UNPACK_SKIP_ROWS,unpackSkipRows);glPixelStorei(GL_UNPACK_SKIP_IMAGES,unpackSkipImages);
        if(cull)glEnable(GL_CULL_FACE);else glDisable(GL_CULL_FACE);if(scissor)glEnable(GL_SCISSOR_TEST);else glDisable(GL_SCISSOR_TEST);if(srgb)glEnable(GL_FRAMEBUFFER_SRGB);else glDisable(GL_FRAMEBUFFER_SRGB);
        if(rasterizerDiscard)glEnable(GL_RASTERIZER_DISCARD);else glDisable(GL_RASTERIZER_DISCARD);if(stencil)glEnable(GL_STENCIL_TEST);else glDisable(GL_STENCIL_TEST);if(sampleAlpha)glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);else glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);if(sampleCoverage)glEnable(GL_SAMPLE_COVERAGE);else glDisable(GL_SAMPLE_COVERAGE);if(dither)glEnable(GL_DITHER);else glDisable(GL_DITHER);if(primitiveRestart)glEnable(GL_PRIMITIVE_RESTART);else glDisable(GL_PRIMITIVE_RESTART);if(depthClamp)glEnable(GL_DEPTH_CLAMP);else glDisable(GL_DEPTH_CLAMP);if(polygonOffset)glEnable(GL_POLYGON_OFFSET_FILL);else glDisable(GL_POLYGON_OFFSET_FILL);
        glDepthFunc(depthFunction);glDepthRange(depthRange[0],depthRange[1]);glScissor(scissorBox[0],scissorBox[1],scissorBox[2],scissorBox[3]);glPolygonMode(GL_FRONT,polygonMode[0]);glPolygonMode(GL_BACK,polygonMode[1]);glFrontFace(frontFace);
        for(int i=0;i<DrawBuffers;++i){if(blend[i])glEnablei(GL_BLEND,i);else glDisablei(GL_BLEND,i);glColorMaski(i,colorMask[i][0],colorMask[i][1],colorMask[i][2],colorMask[i][3]);}
    }
};

