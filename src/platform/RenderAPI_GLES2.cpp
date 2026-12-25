#include "platform/RenderAPI.h"

#if PLATFORM_PI

#include "platform/GLES2MatrixStack.h"
#include "platform/GLES2Shader.h"
#include "platform/GLES2Mesh.h"
#include "SDL.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>
#include <utility>

namespace
{
struct GLES2State
{
    bool textureEnabled[2] = {true, false};
    bool alphaTest = false;
    bool fog = false;
    bool lighting = false;
    bool colorMaterial = false;
    RenderColorMaterialMode colorMaterialMode = RenderColorMaterialMode::AmbientAndDiffuse;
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
    GLES2Mesh mesh;
    bool inUse = false;
    bool hasTexture = false;
    bool hasBrightness = false;
};

GLES2State g_state;
GLES2MatrixStack::Stack g_matrices;
GLES2ShaderProgram g_shader;
bool g_shaderAttempted = false;
std::vector<PersistentMesh> g_meshes(1);
constexpr std::size_t kPiPersistentTerrainGpuBudget = 16u * 1024u * 1024u;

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

void setUniformMatrix3(const char* name, const float* value)
{
    const GLint location = g_shader.uniform(name);
    if (location >= 0) glUniformMatrix3fv(location, 1, GL_FALSE, value);
}

// Fixed-function OpenGL transforms normals with the inverse-transpose of the
// model-view 3x3. Using model-view directly gives incorrect lighting whenever
// a model is scaled non-uniformly.
void makeNormalMatrix(float out[9])
{
    const float* m = g_matrices.modelView();
    const float a00 = m[0], a01 = m[4], a02 = m[8];
    const float a10 = m[1], a11 = m[5], a12 = m[9];
    const float a20 = m[2], a21 = m[6], a22 = m[10];

    const float c00 = a11*a22 - a12*a21;
    const float c01 = a12*a20 - a10*a22;
    const float c02 = a10*a21 - a11*a20;
    const float c10 = a02*a21 - a01*a22;
    const float c11 = a00*a22 - a02*a20;
    const float c12 = a01*a20 - a00*a21;
    const float c20 = a01*a12 - a02*a11;
    const float c21 = a02*a10 - a00*a12;
    const float c22 = a00*a11 - a01*a10;
    const float determinant = a00*c00 + a01*c01 + a02*c02;

    if (determinant > -1.0e-8f && determinant < 1.0e-8f)
    {
        out[0] = out[4] = out[8] = 1.0f;
        out[1] = out[2] = out[3] = out[5] = out[6] = out[7] = 0.0f;
        return;
    }

    const float inverseDeterminant = 1.0f / determinant;
    // Cofactor matrix, stored column-major for glUniformMatrix3fv.
    out[0] = c00 * inverseDeterminant;
    out[1] = c10 * inverseDeterminant;
    out[2] = c20 * inverseDeterminant;
    out[3] = c01 * inverseDeterminant;
    out[4] = c11 * inverseDeterminant;
    out[5] = c21 * inverseDeterminant;
    out[6] = c02 * inverseDeterminant;
    out[7] = c12 * inverseDeterminant;
    out[8] = c22 * inverseDeterminant;
}

void applyShaderState()
{
    g_shader.use();
    setUniformMatrix("uModelView", g_matrices.modelView());
    float normalTransform[9];
    makeNormalMatrix(normalTransform);
    setUniformMatrix3("uNormalMatrix", normalTransform);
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
    setUniform1i("uColorMaterial", g_state.colorMaterial ? 1 : 0);
    setUniform1i("uColorMaterialMode", static_cast<int>(g_state.colorMaterialMode));
    float ambient[4];
    // Fixed-function lighting accumulates global and per-light ambient terms
    // before the material multiply; clamping here would darken colored
    // materials whenever the combined ambient contribution exceeds one.
    for (int i = 0; i < 4; ++i)
        ambient[i] = g_state.modelAmbient[i] + g_state.lightAmbient[i];
    setUniform4f("uLightAmbient", ambient);
    setUniform4f("uLightDiffuse", g_state.lightDiffuse);
    setUniform4f("uLightPosition", g_state.lightPosition);
}

bool drawMesh(const RenderInterleavedMesh& mesh, GLuint buffer, const void* cpuData)
{
    if (mesh.stride <= 0 || mesh.first < 0 || mesh.count <= 0 ||
        (buffer == 0 && cpuData == nullptr))
        return false;

    const std::size_t stride = static_cast<std::size_t>(mesh.stride);
    const std::size_t first = static_cast<std::size_t>(mesh.first);
    const std::size_t count = static_cast<std::size_t>(mesh.count);
    const std::size_t maxSize = std::numeric_limits<std::size_t>::max();
    const std::size_t positionBytes = mesh.positionShort
        ? sizeof(std::int16_t) * 3u : sizeof(float) * 3u;
    const auto fieldFits = [&](int offset, std::size_t bytes) {
        return offset >= 0 && static_cast<std::size_t>(offset) <= stride &&
            bytes <= stride - static_cast<std::size_t>(offset);
    };
    if (first > maxSize / stride || count > maxSize / stride - first ||
        !fieldFits(0, positionBytes) ||
        (mesh.hasTexture && !fieldFits(mesh.texCoordOffset, sizeof(float) * 2u)) ||
        (mesh.hasColor && !fieldFits(mesh.colorOffset, 4u)) ||
        (mesh.hasNormals && !fieldFits(mesh.normalOffset, 3u)) ||
        (mesh.hasBrightness && !fieldFits(mesh.brightnessOffset, sizeof(std::int16_t) * 2u)))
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
        if (mesh.count % 4 != 0 || buffer != 0 ||
            mesh.count > std::numeric_limits<int>::max() / 6)
            return false;
        const std::size_t quadCount = count / 4u;
        if (quadCount > maxSize / 6u / stride)
            return false;
        const std::size_t expandedBytes = quadCount * 6u * stride;
        // Transient quad expansion must not consume an unbounded amount of
        // the Pi 1's shared system memory.
        if (expandedBytes > 8u * 1024u * 1024u)
            return false;
        firstVertex = 0;
        triangleData.resize(expandedBytes);
        for (std::size_t quad = 0; quad < quadCount; ++quad)
        {
            const unsigned char* q = source + (first + quad * 4u) * stride;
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
    if (mesh.data == nullptr || mesh.stride <= 0 || mesh.first < 0 || mesh.count <= 0)
        return false;

    // Validate all source and destination arithmetic before pointer math or
    // vector growth. This backend also runs on 32-bit ARM where size_t wraps
    // much sooner than on desktop.
    const std::size_t stride = static_cast<std::size_t>(mesh.stride);
    const std::size_t first = static_cast<std::size_t>(mesh.first);
    const std::size_t count = static_cast<std::size_t>(mesh.count);
    const std::size_t maxSize = std::numeric_limits<std::size_t>::max();
    if ((append && out.vertexCount < 0) ||
        first > maxSize / stride || count > maxSize / stride - first)
        return false;
    const std::size_t bytes = count * stride;
    if (bytes > maxSize - 3u)
        return false;
    const std::size_t words = (bytes + 3u) / 4u;
    const std::size_t oldWords = append ? out.raw.size() : 0u;
    if (words > out.raw.max_size() - oldWords ||
        mesh.count > std::numeric_limits<int>::max() - (append ? out.vertexCount : 0))
        return false;

    if (!append || out.empty())
        out.clear();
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
    const unsigned char* src = static_cast<const unsigned char*>(mesh.data) + first * stride;
    const std::size_t old = out.raw.size();
    out.raw.resize(old + words);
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
        case RenderCapability::ColorMaterial: g_state.colorMaterial = true; break;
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
        case RenderCapability::ColorMaterial: g_state.colorMaterial = false; break;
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
    // OpenGL clamps the alpha-test reference to [0, 1]. Match that behavior
    // in the shader path rather than comparing against an out-of-range value.
    g_state.alphaReference = std::max(0.0f, std::min(1.0f, reference));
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
        g_meshes[i].mesh.destroyGpu();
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
void renderColorMaterial(RenderFace, RenderColorMaterialMode mode)
{
    // GLES2 has one-sided lighting in this compatibility renderer. Preserve
    // the legacy material mode and apply vertex/current color in the shader.
    g_state.colorMaterialMode = mode;
}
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
#if PLATFORM_FRAMEBUFFER_READBACK
bool renderReadPixelsRgb(int x, int y, int width, int height, void* pixels)
{
    if (pixels == nullptr || width <= 0 || height <= 0)
        return false;

    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    while (glGetError() != GL_NO_ERROR) {}
    glReadPixels(x, y, width, height, GL_RGB, GL_UNSIGNED_BYTE, pixels);
    return glGetError() == GL_NO_ERROR;
}
#endif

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
    for (std::size_t i = 1; i < g_meshes.size(); ++i)
    {
        if (!g_meshes[i].inUse)
        {
            g_meshes[i].inUse = true;
            return static_cast<int>(i);
        }
    }
    g_meshes.emplace_back();
    g_meshes.back().inUse = true;
    return static_cast<int>(g_meshes.size() - 1);
}
void renderDestroyPersistentMesh(int handle)
{
    if (handle <= 0 || static_cast<std::size_t>(handle) >= g_meshes.size()) return;
    PersistentMesh& mesh = g_meshes[static_cast<std::size_t>(handle)];
    mesh.mesh.destroyGpu();
    mesh = PersistentMesh{};
}
bool renderCompilePersistentMesh(int handle, const RenderInterleavedMesh& source)
{
    if (handle <= 0 || static_cast<std::size_t>(handle) >= g_meshes.size() ||
        !g_meshes[static_cast<std::size_t>(handle)].inUse || source.data == nullptr || source.stride <= 0 || source.count <= 0)
        return false;

    // A section mesh is capped at 512 KiB (the same upper bound used by the
    // Wii opaque face sorter). GLES2 uses 16-bit element indices on Pi 1.
    GLES2Mesh candidate;
    if (!candidate.buildFromInterleaved(source, GLES2Mesh::kDefaultMaxBytes))
        return false;

    // Bound total resident terrain VBO/IBO storage as well as each individual
    // section. The small temporary overlap permits replacing a live section
    // without first discarding its last known-good mesh.
    const std::size_t candidateBytes = candidate.cpuBytes();
    std::size_t residentBytes = 0;
    for (std::size_t i = 1; i < g_meshes.size(); ++i)
        residentBytes += g_meshes[i].mesh.gpuBytes();
    PersistentMesh& mesh = g_meshes[static_cast<std::size_t>(handle)];
    const std::size_t replacedBytes = mesh.mesh.gpuBytes();
    if (residentBytes < replacedBytes ||
        residentBytes - replacedBytes > kPiPersistentTerrainGpuBudget ||
        candidateBytes > kPiPersistentTerrainGpuBudget -
            (residentBytes - replacedBytes))
        return false;
    if (!candidate.upload(GLES2Mesh::kDefaultMaxBytes))
        return false;
    candidate.clearCpu();

    mesh.mesh.destroyGpu();
    mesh.mesh = std::move(candidate);
    mesh.hasTexture = source.hasTexture;
    mesh.hasBrightness = source.hasBrightness;
    return true;
}
bool renderDrawPersistentMesh(int handle)
{
    if (handle <= 0 || static_cast<std::size_t>(handle) >= g_meshes.size() ||
        !g_meshes[static_cast<std::size_t>(handle)].inUse)
        return false;
    const PersistentMesh& stored = g_meshes[static_cast<std::size_t>(handle)];
    if (!stored.mesh.uploaded() || !ensureShader())
        return false;

    applyShaderState();
    setUniform1i("uTextureEnabled", (g_state.textureEnabled[0] && stored.hasTexture) ? 1 : 0);
    setUniform1i("uLightmapEnabled", (g_state.textureEnabled[1] && stored.hasBrightness) ? 1 : 0);
    setUniform1i("uUseBrightness", stored.hasBrightness ? 1 : 0);
    glActiveTexture(GL_TEXTURE0);
    glActiveTexture(GL_TEXTURE1);
    glActiveTexture(static_cast<GLenum>(g_state.activeTexture));

    return stored.mesh.draw(g_shader.attribute("aPosition"),
        g_shader.attribute("aTexCoord"), g_shader.attribute("aColor"),
        g_shader.attribute("aNormal"), g_shader.attribute("aBrightness"));
}
#endif

#endif // PLATFORM_PI
