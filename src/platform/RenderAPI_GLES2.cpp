#include "platform/RenderAPI.h"

#if PLATFORM_PI

#include "platform/GLES2MatrixStack.h"
#include "platform/GLES2Shader.h"
#include "SDL.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace
{
struct GLES2State
{
    bool textureEnabled[2] = {true, false};
    bool alphaTest = false;
    bool fog = false;
    bool lighting = false;
    bool light0Enabled = false;
    bool fogRadial = false;
    RenderCompare alphaFunction = RenderCompare::Greater;
    float alphaReference = 0.1f;
    RenderFogMode fogMode = RenderFogMode::Linear;
    float fogDensity = 1.0f;
    float fogStart = 0.0f;
    float fogEnd = 1.0f;
    float fogColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float currentColor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float currentNormal[3] = {0.0f, 0.0f, 1.0f};
    float modelAmbient[4] = {0.2f, 0.2f, 0.2f, 1.0f};
    float lightAmbient[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float lightDiffuse[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float lightPosition[4] = {0.0f, 0.0f, 1.0f, 0.0f};
    int activeTexture = GL_TEXTURE0;
    int clientTexture = GL_TEXTURE0;
};

struct PersistentMesh
{
    GLuint buffer = 0;
    int stride = 0;
    int count = 0;
    RenderPrimitive primitive = RenderPrimitive::Triangles;
    bool positionShort = false;
    bool hasTexture = false;
    int texCoordOffset = 0;
    bool hasColor = false;
    int colorOffset = 0;
    bool hasNormals = false;
    int normalOffset = 0;
    bool hasBrightness = false;
    int brightnessOffset = 0;
};

GLES2State g_state;
GLES2MatrixStack::Stack g_matrices;
GLES2ShaderProgram g_shader;
bool g_shaderAttempted = false;
std::vector<PersistentMesh> g_meshes(1);

GLenum compareValue(RenderCompare value)
{
    switch (value)
    {
        case RenderCompare::Never: return GL_NEVER;
        case RenderCompare::Less: return GL_LESS;
        case RenderCompare::Equal: return GL_EQUAL;
        case RenderCompare::LessEqual: return GL_LEQUAL;
        case RenderCompare::Greater: return GL_GREATER;
        case RenderCompare::NotEqual: return GL_NOTEQUAL;
        case RenderCompare::GreaterEqual: return GL_GEQUAL;
        case RenderCompare::Always: return GL_ALWAYS;
    }
    return GL_ALWAYS;
}

int compareIndex(RenderCompare value)
{
    return static_cast<int>(value);
}

bool ensureShader()
{
    if (g_shader.valid()) return true;
    if (g_shaderAttempted) return false;
    g_shaderAttempted = true;
    char error[1024] = {};
    if (!g_shader.create(GLES2DefaultShaders::Vertex, GLES2DefaultShaders::Fragment,
            error, static_cast<int>(sizeof(error))))
    {
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "OptiCraft GLES2 shader: %s", error);
        return false;
    }
    return true;
}

void setUniform1i(const char* name, int value)
{
    const GLint location = g_shader.uniform(name);
    if (location >= 0) glUniform1i(location, value);
}
void setUniform1f(const char* name, float value)
{
    const GLint location = g_shader.uniform(name);
    if (location >= 0) glUniform1f(location, value);
}
void setUniform4f(const char* name, const float* value)
{
    const GLint location = g_shader.uniform(name);
    if (location >= 0) glUniform4fv(location, 1, value);
}
void setUniformMatrix(const char* name, const float* value)
{
    const GLint location = g_shader.uniform(name);
    if (location >= 0) glUniformMatrix4fv(location, 1, GL_FALSE, value);
}

void applyShaderState()
{
    g_shader.use();
    setUniformMatrix("uModelView", g_matrices.modelView());
    setUniformMatrix("uProjection", g_matrices.projection());
    setUniformMatrix("uTextureMatrix0", g_matrices.texture(0));
    setUniformMatrix("uTextureMatrix1", g_matrices.texture(1));
    setUniform1i("uUseTextureMatrix", 1);
    setUniform1i("uUseColor", 1);
    setUniform1i("uTexture", 0);
    setUniform1i("uLightmap", 1);
    setUniform1i("uTextureEnabled", g_state.textureEnabled[0] ? 1 : 0);
    setUniform1i("uLightmapEnabled", g_state.textureEnabled[1] ? 1 : 0);
    setUniform1i("uAlphaTest", g_state.alphaTest ? 1 : 0);
    setUniform1i("uAlphaFunction", compareIndex(g_state.alphaFunction));
    setUniform1f("uAlphaReference", g_state.alphaReference);
    setUniform1i("uFogEnabled", g_state.fog ? 1 : 0);
    setUniform1i("uFogMode", static_cast<int>(g_state.fogMode));
    setUniform1i("uFogRadial", g_state.fogRadial ? 1 : 0);
    setUniform1f("uFogDensity", g_state.fogDensity);
    setUniform1f("uFogStart", g_state.fogStart);
    setUniform1f("uFogEnd", g_state.fogEnd);
    setUniform4f("uFogColor", g_state.fogColor);
    setUniform1i("uLighting", (g_state.lighting && g_state.light0Enabled) ? 1 : 0);
    float ambient[4];
    for (int i = 0; i < 4; ++i) ambient[i] = std::min(1.0f, g_state.modelAmbient[i] + g_state.lightAmbient[i]);
    setUniform4f("uLightAmbient", ambient);
    setUniform4f("uLightDiffuse", g_state.lightDiffuse);
    setUniform4f("uLightPosition", g_state.lightPosition);
}

bool drawMesh(const RenderInterleavedMesh& mesh, GLuint buffer, const void* cpuData)
{
    if (mesh.stride <= 0 || mesh.count <= 0 || (buffer == 0 && cpuData == nullptr))
        return false;
    if (!ensureShader()) return false;

    const bool quads = mesh.primitive == RenderPrimitive::Quads;
    const unsigned char* source = static_cast<const unsigned char*>(cpuData);
    std::vector<unsigned char> triangleData;
    GLenum primitive = static_cast<GLenum>(renderPrimitiveValue(mesh.primitive));
    int drawCount = mesh.count;
    int firstVertex = mesh.first;
    if (quads)
    {
        if (mesh.count % 4 != 0 || buffer != 0) return false;
        firstVertex = 0;
        triangleData.resize(static_cast<std::size_t>(mesh.count / 4) * 6u * mesh.stride);
        for (int quad = 0; quad < mesh.count / 4; ++quad)
        {
            const unsigned char* q = source + static_cast<std::size_t>(mesh.first + quad * 4) * mesh.stride;
            unsigned char* d = triangleData.data() + static_cast<std::size_t>(quad * 6) * mesh.stride;
            const int order[6] = {0, 1, 2, 0, 2, 3};
            for (int v = 0; v < 6; ++v)
                std::memcpy(d + static_cast<std::size_t>(v) * mesh.stride,
                    q + static_cast<std::size_t>(order[v]) * mesh.stride, mesh.stride);
        }
        source = triangleData.data();
        drawCount = (mesh.count / 4) * 6;
        primitive = GL_TRIANGLES;
    }

    applyShaderState();
    setUniform1i("uTextureEnabled", (g_state.textureEnabled[0] && mesh.hasTexture) ? 1 : 0);
    setUniform1i("uLightmapEnabled", (g_state.textureEnabled[1] && mesh.hasBrightness) ? 1 : 0);
    glActiveTexture(GL_TEXTURE0);
    glActiveTexture(GL_TEXTURE1);
    glActiveTexture(static_cast<GLenum>(g_state.activeTexture));

    glBindBuffer(GL_ARRAY_BUFFER, buffer);
    const auto pointerAt = [&](int offset) -> const void*
    {
        if (buffer != 0) return reinterpret_cast<const void*>(static_cast<std::uintptr_t>(offset));
        return source + static_cast<std::size_t>(firstVertex) * mesh.stride + offset;
    };

    const GLint position = g_shader.attribute("aPosition");
    const GLint texCoord = g_shader.attribute("aTexCoord");
    const GLint color = g_shader.attribute("aColor");
    const GLint normal = g_shader.attribute("aNormal");
    const GLint brightness = g_shader.attribute("aBrightness");

    if (position < 0) return false;
    glEnableVertexAttribArray(static_cast<GLuint>(position));
    glVertexAttribPointer(static_cast<GLuint>(position), 3,
        mesh.positionShort ? GL_SHORT : GL_FLOAT, GL_FALSE, mesh.stride, pointerAt(0));

    if (mesh.hasTexture && texCoord >= 0)
    {
        glEnableVertexAttribArray(static_cast<GLuint>(texCoord));
        glVertexAttribPointer(static_cast<GLuint>(texCoord), 2, GL_FLOAT, GL_FALSE,
            mesh.stride, pointerAt(mesh.texCoordOffset));
    }
    else if (texCoord >= 0)
    {
        glDisableVertexAttribArray(static_cast<GLuint>(texCoord));
        glVertexAttrib2f(static_cast<GLuint>(texCoord), 0.0f, 0.0f);
    }

    if (mesh.hasColor && color >= 0)
    {
        glEnableVertexAttribArray(static_cast<GLuint>(color));
        glVertexAttribPointer(static_cast<GLuint>(color), 4, GL_UNSIGNED_BYTE, GL_TRUE,
            mesh.stride, pointerAt(mesh.colorOffset));
    }
    else if (color >= 0)
    {
        glDisableVertexAttribArray(static_cast<GLuint>(color));
        glVertexAttrib4fv(static_cast<GLuint>(color), g_state.currentColor);
    }

    if (mesh.hasNormals && normal >= 0)
    {
        glEnableVertexAttribArray(static_cast<GLuint>(normal));
        glVertexAttribPointer(static_cast<GLuint>(normal), 3, GL_BYTE, GL_TRUE,
            mesh.stride, pointerAt(mesh.normalOffset));
    }
    else if (normal >= 0)
    {
        glDisableVertexAttribArray(static_cast<GLuint>(normal));
        glVertexAttrib3fv(static_cast<GLuint>(normal), g_state.currentNormal);
    }

    if (mesh.hasBrightness && brightness >= 0)
    {
        glEnableVertexAttribArray(static_cast<GLuint>(brightness));
        glVertexAttribPointer(static_cast<GLuint>(brightness), 2, GL_SHORT, GL_FALSE,
            mesh.stride, pointerAt(mesh.brightnessOffset));
        setUniform1i("uUseBrightness", 1);
    }
    else if (brightness >= 0)
    {
        glDisableVertexAttribArray(static_cast<GLuint>(brightness));
        glVertexAttrib2f(static_cast<GLuint>(brightness), 1.0f, 1.0f);
        setUniform1i("uUseBrightness", 0);
    }

    glDrawArrays(primitive, buffer != 0 ? firstVertex : 0, drawCount);

    glDisableVertexAttribArray(static_cast<GLuint>(position));
    if (texCoord >= 0) glDisableVertexAttribArray(static_cast<GLuint>(texCoord));
    if (color >= 0) glDisableVertexAttribArray(static_cast<GLuint>(color));
    if (normal >= 0) glDisableVertexAttribArray(static_cast<GLuint>(normal));
    if (brightness >= 0) glDisableVertexAttribArray(static_cast<GLuint>(brightness));
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    return glGetError() == GL_NO_ERROR;
}

bool captureMesh(const RenderInterleavedMesh& mesh, RenderCapturedMesh& out, bool append)
{
    if (mesh.data == nullptr || mesh.stride <= 0 || mesh.count <= 0) return false;
    if (!append) out.clear();
    if (!out.empty() && (out.stride != mesh.stride || out.primitive != mesh.primitive ||
        out.positionShort != mesh.positionShort ||
        out.hasTexture != mesh.hasTexture || (mesh.hasTexture && out.texCoordOffset != mesh.texCoordOffset) ||
        out.hasColor != mesh.hasColor || (mesh.hasColor && out.colorOffset != mesh.colorOffset) ||
        out.hasNormals != mesh.hasNormals || (mesh.hasNormals && out.normalOffset != mesh.normalOffset) ||
        out.hasBrightness != mesh.hasBrightness || (mesh.hasBrightness && out.brightnessOffset != mesh.brightnessOffset)))
        return false;
    if (out.empty())
    {
        out.stride = mesh.stride; out.primitive = mesh.primitive; out.positionShort = mesh.positionShort;
        out.hasTexture = mesh.hasTexture; out.texCoordOffset = mesh.texCoordOffset;
        out.hasColor = mesh.hasColor; out.colorOffset = mesh.colorOffset;
        out.hasNormals = mesh.hasNormals; out.normalOffset = mesh.normalOffset;
        out.hasBrightness = mesh.hasBrightness; out.brightnessOffset = mesh.brightnessOffset;
    }
    const unsigned char* src = static_cast<const unsigned char*>(mesh.data) +
        static_cast<std::size_t>(mesh.first) * mesh.stride;
    const std::size_t bytes = static_cast<std::size_t>(mesh.count) * mesh.stride;
    const std::size_t old = out.raw.size();
    out.raw.resize(old + (bytes + 3u) / 4u);
    std::memcpy(reinterpret_cast<unsigned char*>(out.raw.data()) + old * 4u, src, bytes);
    out.vertexCount += mesh.count;
    return true;
}
}

void renderEnable(RenderCapability capability)
{
    switch (capability)
    {
        case RenderCapability::Texture2D:
            g_state.textureEnabled[g_state.activeTexture == GL_TEXTURE1 ? 1 : 0] = true; break;
        case RenderCapability::AlphaTest: g_state.alphaTest = true; break;
        case RenderCapability::Fog: g_state.fog = true; break;
        case RenderCapability::Lighting: g_state.lighting = true; break;
        case RenderCapability::Light0: g_state.light0Enabled = true; break;
        case RenderCapability::ColorMaterial:
        case RenderCapability::Normalize:
        case RenderCapability::RescaleNormal:
        case RenderCapability::Light1: break;
        case RenderCapability::CullFace: glEnable(GL_CULL_FACE); break;
        case RenderCapability::Blend: glEnable(GL_BLEND); break;
        case RenderCapability::DepthTest: glEnable(GL_DEPTH_TEST); break;
        case RenderCapability::PolygonOffsetFill: glEnable(GL_POLYGON_OFFSET_FILL); break;
    }
}
void renderDisable(RenderCapability capability)
{
    switch (capability)
    {
        case RenderCapability::Texture2D:
            g_state.textureEnabled[g_state.activeTexture == GL_TEXTURE1 ? 1 : 0] = false; break;
        case RenderCapability::AlphaTest: g_state.alphaTest = false; break;
        case RenderCapability::Fog: g_state.fog = false; break;
        case RenderCapability::Lighting: g_state.lighting = false; break;
        case RenderCapability::Light0: g_state.light0Enabled = false; break;
        case RenderCapability::ColorMaterial:
        case RenderCapability::Normalize:
        case RenderCapability::RescaleNormal:
        case RenderCapability::Light1: break;
        case RenderCapability::CullFace: glDisable(GL_CULL_FACE); break;
        case RenderCapability::Blend: glDisable(GL_BLEND); break;
        case RenderCapability::DepthTest: glDisable(GL_DEPTH_TEST); break;
        case RenderCapability::PolygonOffsetFill: glDisable(GL_POLYGON_OFFSET_FILL); break;
    }
}
void renderBlendFunc(RenderBlendFactor source, RenderBlendFactor destination)
{
    const auto factor = [](RenderBlendFactor f) -> GLenum {
        switch (f) {
            case RenderBlendFactor::Zero: return GL_ZERO;
            case RenderBlendFactor::One: return GL_ONE;
            case RenderBlendFactor::SrcColor: return GL_SRC_COLOR;
            case RenderBlendFactor::OneMinusSrcColor: return GL_ONE_MINUS_SRC_COLOR;
            case RenderBlendFactor::SrcAlpha: return GL_SRC_ALPHA;
            case RenderBlendFactor::OneMinusSrcAlpha: return GL_ONE_MINUS_SRC_ALPHA;
            case RenderBlendFactor::DstAlpha: return GL_DST_ALPHA;
            case RenderBlendFactor::OneMinusDstAlpha: return GL_ONE_MINUS_DST_ALPHA;
            case RenderBlendFactor::DstColor: return GL_DST_COLOR;
            case RenderBlendFactor::OneMinusDstColor: return GL_ONE_MINUS_DST_COLOR;
        }
        return GL_ONE;
    };
    glBlendFunc(factor(source), factor(destination));
}
void renderDepthMask(bool enabled) { glDepthMask(enabled ? GL_TRUE : GL_FALSE); }
void renderDepthFunc(RenderCompare function) { glDepthFunc(compareValue(function)); }
void renderAlphaFunc(RenderCompare function, float reference)
{
    g_state.alphaFunction = function;
    g_state.alphaReference = reference;
}
void renderCullFace(RenderFace face)
{
    glCullFace(face == RenderFace::Front ? GL_FRONT :
        face == RenderFace::Back ? GL_BACK : GL_FRONT_AND_BACK);
}
void renderColorMask(bool r, bool g, bool b, bool a)
{
    glColorMask(r ? GL_TRUE : GL_FALSE, g ? GL_TRUE : GL_FALSE,
        b ? GL_TRUE : GL_FALSE, a ? GL_TRUE : GL_FALSE);
}
void renderBindTexture(int texture) { glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture)); }
void renderSetActiveTextureUnit(int unit)
{
    g_state.activeTexture = unit == GL_TEXTURE1 ? GL_TEXTURE1 : GL_TEXTURE0;
    g_matrices.setTextureUnit(g_state.activeTexture == GL_TEXTURE1 ? 1 : 0);
    glActiveTexture(static_cast<GLenum>(g_state.activeTexture));
}
void renderSetClientActiveTextureUnit(int unit)
{
    g_state.clientTexture = unit == GL_TEXTURE1 ? GL_TEXTURE1 : GL_TEXTURE0;
}
void renderSetMultiTextureCoord(int unit, float u, float v)
{
    const GLuint location = unit == GL_TEXTURE1 ? 4u : 1u;
    glVertexAttrib2f(location, u, v);
}
void renderSetLightmapColors(const std::uint32_t*, int) {}
void renderColor4f(float r, float g, float b, float a)
{
    g_state.currentColor[0] = r; g_state.currentColor[1] = g;
    g_state.currentColor[2] = b; g_state.currentColor[3] = a;
}
void renderColor3f(float r, float g, float b) { renderColor4f(r, g, b, g_state.currentColor[3]); }
void renderNormal3f(float x, float y, float z)
{
    g_state.currentNormal[0] = x; g_state.currentNormal[1] = y; g_state.currentNormal[2] = z;
}
void renderGenerateTextures(int count, int* textures)
{
    if (count > 0 && textures != nullptr) glGenTextures(count, reinterpret_cast<GLuint*>(textures));
}
void renderDeleteTextures(int count, const int* textures)
{
    if (count > 0 && textures != nullptr) glDeleteTextures(count, reinterpret_cast<const GLuint*>(textures));
}
void renderTextureSubImageRgba(int level, int x, int y, int width, int height, const void* pixels)
{
    glTexSubImage2D(GL_TEXTURE_2D, level, x, y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}
void renderTextureImageRgba(int level, int width, int height, const void* pixels)
{
    glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}
void renderTextureParameters(bool blur, bool mipmaps, bool clamp)
{
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
        blur ? GL_LINEAR : (mipmaps ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, blur ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, clamp ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, clamp ? GL_CLAMP_TO_EDGE : GL_REPEAT);
}
int renderGetMaxAnisotropy() { return 1; }
int renderGetMaxSamples() { return 0; }
bool renderTextureBeginUpload(int, int, int, int, bool, bool, bool, bool) { return true; }
bool renderTextureIsValid(int texture) { return texture > 0; }
void renderResetResources()
{
    for (std::size_t i = 1; i < g_meshes.size(); ++i)
    {
        if (g_meshes[i].buffer != 0) glDeleteBuffers(1, &g_meshes[i].buffer);
        g_meshes[i] = PersistentMesh{};
    }
    g_shader.destroy();
    g_shaderAttempted = false;
}
void renderFogf(RenderFogParameter parameter, float value)
{
    switch (parameter)
    {
        case RenderFogParameter::Density: g_state.fogDensity = value; break;
        case RenderFogParameter::Start: g_state.fogStart = value; break;
        case RenderFogParameter::End: g_state.fogEnd = value; break;
        case RenderFogParameter::Mode: g_state.fogMode = static_cast<RenderFogMode>(static_cast<int>(value)); break;
        case RenderFogParameter::DistanceMode: g_state.fogRadial = value != 0.0f; break;
        case RenderFogParameter::Color: break;
    }
}
void renderFogi(RenderFogParameter parameter, RenderFogMode value)
{
    if (parameter == RenderFogParameter::DistanceMode)
        g_state.fogRadial = value == RenderFogMode::EyeRadial;
    else
        g_state.fogMode = value;
}
void renderFogColor(const float* values)
{
    if (values != nullptr) std::memcpy(g_state.fogColor, values, sizeof(g_state.fogColor));
}
void renderLightfv(int lightIndex, RenderLightParameter parameter, const float* values)
{
    if (values == nullptr || lightIndex != 0) return;
    if (parameter == RenderLightParameter::Position)
    {
        const float* m = g_matrices.modelView();
        g_state.lightPosition[0] = m[0]*values[0] + m[4]*values[1] + m[8]*values[2] + m[12]*values[3];
        g_state.lightPosition[1] = m[1]*values[0] + m[5]*values[1] + m[9]*values[2] + m[13]*values[3];
        g_state.lightPosition[2] = m[2]*values[0] + m[6]*values[1] + m[10]*values[2] + m[14]*values[3];
        g_state.lightPosition[3] = m[3]*values[0] + m[7]*values[1] + m[11]*values[2] + m[15]*values[3];
    }
    else if (parameter == RenderLightParameter::Ambient)
        std::memcpy(g_state.lightAmbient, values, sizeof(g_state.lightAmbient));
    else if (parameter == RenderLightParameter::Diffuse)
        std::memcpy(g_state.lightDiffuse, values, sizeof(g_state.lightDiffuse));
}
void renderLightModelAmbient(const float* values)
{
    if (values != nullptr) std::memcpy(g_state.modelAmbient, values, sizeof(g_state.modelAmbient));
}
void renderColorMaterial(RenderFace, RenderColorMaterialMode) {}
void renderShadeModel(RenderShadeModel) {}
void renderClear(unsigned int mask) { glClear(static_cast<GLbitfield>(mask)); }
void renderFinishGpu() { glFinish(); }
void renderSubmitFrame() {}
void renderSetLegacyPresentationGamma(bool) {}
void renderClearColor(float r, float g, float b, float a) { glClearColor(r, g, b, a); }
void renderClearDepth(double depth) { glClearDepthf(static_cast<GLfloat>(depth)); }
void renderPolygonOffset(float factor, float units) { glPolygonOffset(factor, units); }
void renderLineWidth(float width) { glLineWidth(width); }
void renderViewport(int x, int y, int width, int height) { glViewport(x, y, width, height); }
void renderGetViewport(int* values) { if (values != nullptr) glGetIntegerv(GL_VIEWPORT, values); }
void renderGetMatrix(RenderMatrixQuery query, float* values)
{
    if (values == nullptr) return;
    const float* matrix = query == RenderMatrixQuery::Projection ? g_matrices.projection() :
        query == RenderMatrixQuery::Texture ? g_matrices.texture() : g_matrices.modelView();
    std::memcpy(values, matrix, 16 * sizeof(float));
}
const unsigned char* renderGetString(RenderStringQuery query)
{
    GLenum name = GL_EXTENSIONS;
    if (query == RenderStringQuery::Vendor) name = GL_VENDOR;
    else if (query == RenderStringQuery::Renderer) name = GL_RENDERER;
    else if (query == RenderStringQuery::Version) name = GL_VERSION;
    return glGetString(name);
}
bool renderSupportsFeature(RenderFeature feature)
{
    switch (feature)
    {
        case RenderFeature::FancyFogDistance: return false;
        case RenderFeature::OcclusionQuery: return false;
        case RenderFeature::Mipmaps: return true;
        case RenderFeature::AnisotropicFiltering: return false;
        case RenderFeature::MultisampleAntialiasing: return false;
    }
    return false;
}
unsigned int renderGetError() { return glGetError(); }
void renderFogHint(RenderHintMode) {}
void renderMatrixMode(RenderMatrixMode mode)
{
    g_matrices.setMode(mode == RenderMatrixMode::Projection ? GLES2MatrixStack::Mode::Projection :
        mode == RenderMatrixMode::Texture ? GLES2MatrixStack::Mode::Texture : GLES2MatrixStack::Mode::ModelView);
}
void renderLoadIdentity() { g_matrices.loadIdentity(); }
void renderPushMatrix() { (void)g_matrices.push(); }
void renderPopMatrix() { (void)g_matrices.pop(); }
void renderTranslate(float x, float y, float z) { g_matrices.translate(x, y, z); }
void renderRotate(float angle, float x, float y, float z) { g_matrices.rotate(angle, x, y, z); }
void renderScale(float x, float y, float z) { g_matrices.scale(x, y, z); }
void renderScaleDouble(double x, double y, double z) { g_matrices.scale(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)); }
void renderFrustum(double l, double r, double b, double t, double n, double f)
{
    g_matrices.frustum(static_cast<float>(l), static_cast<float>(r), static_cast<float>(b),
        static_cast<float>(t), static_cast<float>(n), static_cast<float>(f));
}
void renderOrtho(double l, double r, double b, double t, double n, double f)
{
    g_matrices.ortho(static_cast<float>(l), static_cast<float>(r), static_cast<float>(b),
        static_cast<float>(t), static_cast<float>(n), static_cast<float>(f));
}
bool renderCopyFramebufferToBoundTexture(int x, int y, int width, int height)
{
    if (width <= 0 || height <= 0) return false;
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, x, y, width, height);
    return glGetError() == GL_NO_ERROR;
}

bool renderDrawInterleaved(const RenderInterleavedMesh& mesh)
{
    return mesh.data != nullptr && drawMesh(mesh, 0, mesh.data);
}
bool renderCaptureInterleaved(const RenderInterleavedMesh& mesh, RenderCapturedMesh& out, bool append)
{
    return captureMesh(mesh, out, append);
}
bool renderDrawCaptured(const RenderCapturedMesh& mesh)
{
    if (mesh.empty() || mesh.rawReleased) return false;
    RenderInterleavedMesh view;
    view.data = mesh.raw.data(); view.stride = mesh.stride; view.count = mesh.vertexCount;
    view.primitive = mesh.primitive; view.positionShort = mesh.positionShort;
    view.hasTexture = mesh.hasTexture; view.texCoordOffset = mesh.texCoordOffset;
    view.hasColor = mesh.hasColor; view.colorOffset = mesh.colorOffset;
    view.hasNormals = mesh.hasNormals; view.normalOffset = mesh.normalOffset;
    view.hasBrightness = mesh.hasBrightness; view.brightnessOffset = mesh.brightnessOffset;
    return renderDrawInterleaved(view);
}

#if PLATFORM_PERSISTENT_RENDER_MESH || PLATFORM_MODEL_PERSISTENT_MESH
int renderCreatePersistentMesh()
{
    g_meshes.emplace_back();
    return static_cast<int>(g_meshes.size() - 1);
}
void renderDestroyPersistentMesh(int handle)
{
    if (handle <= 0 || static_cast<std::size_t>(handle) >= g_meshes.size()) return;
    PersistentMesh& mesh = g_meshes[static_cast<std::size_t>(handle)];
    if (mesh.buffer != 0) glDeleteBuffers(1, &mesh.buffer);
    mesh = PersistentMesh{};
}
bool renderCompilePersistentMesh(int handle, const RenderInterleavedMesh& source)
{
    if (handle <= 0 || static_cast<std::size_t>(handle) >= g_meshes.size() ||
        source.data == nullptr || source.stride <= 0 || source.count <= 0) return false;
    PersistentMesh& mesh = g_meshes[static_cast<std::size_t>(handle)];
    std::vector<unsigned char> triangles;
    const void* uploadData = source.data;
    int uploadCount = source.count;
    RenderPrimitive primitive = source.primitive;
    if (source.primitive == RenderPrimitive::Quads)
    {
        if (source.count % 4 != 0) return false;
        const unsigned char* src = static_cast<const unsigned char*>(source.data) +
            static_cast<std::size_t>(source.first) * source.stride;
        triangles.resize(static_cast<std::size_t>(source.count / 4) * 6u * source.stride);
        for (int q = 0; q < source.count / 4; ++q)
        {
            const unsigned char* quad = src + static_cast<std::size_t>(q * 4) * source.stride;
            unsigned char* dst = triangles.data() + static_cast<std::size_t>(q * 6) * source.stride;
            const int order[6] = {0, 1, 2, 0, 2, 3};
            for (int v = 0; v < 6; ++v)
                std::memcpy(dst + static_cast<std::size_t>(v) * source.stride,
                    quad + static_cast<std::size_t>(order[v]) * source.stride, source.stride);
        }
        uploadData = triangles.data();
        uploadCount = (source.count / 4) * 6;
        primitive = RenderPrimitive::Triangles;
    }
    else
    {
        uploadData = static_cast<const unsigned char*>(source.data) +
            static_cast<std::size_t>(source.first) * source.stride;
    }
    if (mesh.buffer == 0) glGenBuffers(1, &mesh.buffer);
    if (mesh.buffer == 0) return false;
    glBindBuffer(GL_ARRAY_BUFFER, mesh.buffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(
        static_cast<std::size_t>(uploadCount) * source.stride), uploadData, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    if (glGetError() != GL_NO_ERROR) return false;
    mesh.stride = source.stride; mesh.count = uploadCount; mesh.primitive = primitive;
    mesh.positionShort = source.positionShort;
    mesh.hasTexture = source.hasTexture; mesh.texCoordOffset = source.texCoordOffset;
    mesh.hasColor = source.hasColor; mesh.colorOffset = source.colorOffset;
    mesh.hasNormals = source.hasNormals; mesh.normalOffset = source.normalOffset;
    mesh.hasBrightness = source.hasBrightness; mesh.brightnessOffset = source.brightnessOffset;
    return true;
}
bool renderDrawPersistentMesh(int handle)
{
    if (handle <= 0 || static_cast<std::size_t>(handle) >= g_meshes.size()) return false;
    const PersistentMesh& stored = g_meshes[static_cast<std::size_t>(handle)];
    if (stored.buffer == 0 || stored.count <= 0) return false;
    RenderInterleavedMesh mesh;
    mesh.stride = stored.stride; mesh.count = stored.count; mesh.primitive = stored.primitive;
    mesh.positionShort = stored.positionShort;
    mesh.hasTexture = stored.hasTexture; mesh.texCoordOffset = stored.texCoordOffset;
    mesh.hasColor = stored.hasColor; mesh.colorOffset = stored.colorOffset;
    mesh.hasNormals = stored.hasNormals; mesh.normalOffset = stored.normalOffset;
    mesh.hasBrightness = stored.hasBrightness; mesh.brightnessOffset = stored.brightnessOffset;
    return drawMesh(mesh, stored.buffer, nullptr);
}
#endif

#endif // PLATFORM_PI
