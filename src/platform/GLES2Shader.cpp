#include "platform/GLES2Shader.h"

#include <cstdio>
#include <cstddef>
#include <cstring>

namespace
{
void writeError(char* destination, int capacity, const char* message)
{
    if (destination == nullptr || capacity <= 0) return;
    std::snprintf(destination, static_cast<std::size_t>(capacity), "%s",
        message != nullptr ? message : "Unknown GLES2 shader error");
}
}

GLES2ShaderProgram::~GLES2ShaderProgram() { destroy(); }

GLuint GLES2ShaderProgram::compile(GLenum type, const char* source, char* error, int errorCapacity)
{
    if (source == nullptr)
    {
        writeError(error, errorCapacity, "Shader source is null");
        return 0;
    }
    const GLuint shader = glCreateShader(type);
    if (shader == 0)
    {
        writeError(error, errorCapacity, "glCreateShader failed");
        return 0;
    }
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_TRUE) return shader;

    if (error != nullptr && errorCapacity > 0)
    {
        GLsizei length = 0;
        glGetShaderInfoLog(shader, errorCapacity, &length, error);
        error[errorCapacity - 1] = '\0';
        if (length == 0) writeError(error, errorCapacity, "GLES2 shader compilation failed");
    }
    glDeleteShader(shader);
    return 0;
}

bool GLES2ShaderProgram::create(const char* vertexSource, const char* fragmentSource,
    char* error, int errorCapacity)
{
    destroy();
    const GLuint vertex = compile(GL_VERTEX_SHADER, vertexSource, error, errorCapacity);
    if (vertex == 0) return false;
    const GLuint fragment = compile(GL_FRAGMENT_SHADER, fragmentSource, error, errorCapacity);
    if (fragment == 0)
    {
        glDeleteShader(vertex);
        return false;
    }

    const GLuint candidate = glCreateProgram();
    if (candidate == 0)
    {
        glDeleteShader(vertex);
        glDeleteShader(fragment);
        writeError(error, errorCapacity, "glCreateProgram failed");
        return false;
    }
    glAttachShader(candidate, vertex);
    glAttachShader(candidate, fragment);
    glBindAttribLocation(candidate, 0, "aPosition");
    glBindAttribLocation(candidate, 1, "aTexCoord");
    glBindAttribLocation(candidate, 2, "aColor");
    glBindAttribLocation(candidate, 3, "aNormal");
    glBindAttribLocation(candidate, 4, "aBrightness");
    glLinkProgram(candidate);
    glDeleteShader(vertex);
    glDeleteShader(fragment);

    GLint linked = GL_FALSE;
    glGetProgramiv(candidate, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE)
    {
        if (error != nullptr && errorCapacity > 0)
        {
            GLsizei length = 0;
            glGetProgramInfoLog(candidate, errorCapacity, &length, error);
            error[errorCapacity - 1] = '\0';
            if (length == 0) writeError(error, errorCapacity, "GLES2 program link failed");
        }
        glDeleteProgram(candidate);
        return false;
    }

    program_ = candidate;
    if (error != nullptr && errorCapacity > 0) error[0] = '\0';
    return true;
}

void GLES2ShaderProgram::destroy()
{
    if (program_ != 0)
    {
        glDeleteProgram(program_);
        program_ = 0;
    }
}

void GLES2ShaderProgram::use() const { glUseProgram(program_); }
GLint GLES2ShaderProgram::attribute(const char* name) const { return program_ ? glGetAttribLocation(program_, name) : -1; }
GLint GLES2ShaderProgram::uniform(const char* name) const { return program_ ? glGetUniformLocation(program_, name) : -1; }
void GLES2ShaderProgram::setMatrix(GLint location, const float* matrix) const
{
    if (location >= 0 && matrix != nullptr) glUniformMatrix4fv(location, 1, GL_FALSE, matrix);
}
void GLES2ShaderProgram::setInt(GLint location, int value) const
{
    if (location >= 0) glUniform1i(location, value);
}
void GLES2ShaderProgram::setFloat(GLint location, float value) const
{
    if (location >= 0) glUniform1f(location, value);
}
void GLES2ShaderProgram::setVec4(GLint location, const float* value) const
{
    if (location >= 0 && value != nullptr) glUniform4fv(location, 1, value);
}

namespace GLES2DefaultShaders
{
const char* const Vertex =
    "attribute vec3 aPosition;\n"
    "attribute vec2 aTexCoord;\n"
    "attribute vec4 aColor;\n"
    "attribute vec3 aNormal;\n"
    "attribute vec2 aBrightness;\n"
    "uniform mat4 uModelView;\n"
    "uniform mat3 uNormalMatrix;\n"
    "uniform mat4 uProjection;\n"
    "uniform mat4 uTextureMatrix0;\n"
    "uniform mat4 uTextureMatrix1;\n"
    "uniform bool uUseTextureMatrix;\n"
    "uniform bool uUseColor;\n"
    "uniform bool uUseBrightness;\n"
    "uniform bool uLighting;\n"
    "uniform bool uColorMaterial;\n"
    "uniform int uColorMaterialMode;\n"
    "uniform bool uFogRadial;\n"
    "uniform vec4 uLightAmbient;\n"
    "uniform vec4 uLightDiffuse;\n"
    "uniform vec4 uLightPosition;\n"
    "varying mediump vec2 vTexCoord;\n"
    "varying mediump vec4 vColor;\n"
    "varying mediump float vFogDistance;\n"
    "varying mediump vec2 vBrightness;\n"
    "void main() {\n"
    "  vec4 eye = uModelView * vec4(aPosition, 1.0);\n"
    "  gl_Position = uProjection * eye;\n"
    "  vec4 uv = uUseTextureMatrix ? uTextureMatrix0 * vec4(aTexCoord, 0.0, 1.0) : vec4(aTexCoord, 0.0, 1.0);\n"
    "  vTexCoord = uv.xy;\n"
    "  vBrightness = (uTextureMatrix1 * vec4(aBrightness, 0.0, 1.0)).xy;\n"
    "  vec4 base = uUseColor ? aColor : vec4(1.0);\n"
    "  vec3 normal = normalize(uNormalMatrix * (aNormal + vec3(0.00001)));\n"
    "  vec3 lightVector = uLightPosition.w == 0.0 ? uLightPosition.xyz : uLightPosition.xyz - eye.xyz;\n"
    "  float diffuse = max(dot(normal, normalize(lightVector)), 0.0);\n"
    "  vec4 materialAmbient = uColorMaterial ? base : vec4(1.0);\n"
    "  vec4 materialDiffuse = (uColorMaterial && uColorMaterialMode == 0) ? vec4(1.0) : (uColorMaterial ? base : vec4(1.0));\n"
    "  vec4 lit = materialAmbient * uLightAmbient + materialDiffuse * uLightDiffuse * diffuse;\n"
    "  vColor = uLighting ? vec4(lit.rgb, base.a) : base;\n"
    "  vFogDistance = uFogRadial ? length(eye.xyz) : abs(eye.z);\n"
    "  if (!uUseBrightness) vBrightness = vec2(1.0);\n"
    "}\n";

const char* const Fragment =
    "precision mediump float;\n"
    "uniform sampler2D uTexture;\n"
    "uniform sampler2D uLightmap;\n"
    "uniform bool uTextureEnabled;\n"
    "uniform bool uLightmapEnabled;\n"
    "uniform bool uAlphaTest;\n"
    "uniform float uAlphaReference;\n"
    "uniform int uAlphaFunction;\n"
    "uniform bool uFogEnabled;\n"
    "uniform int uFogMode;\n"
    "uniform float uFogDensity;\n"
    "uniform float uFogStart;\n"
    "uniform float uFogEnd;\n"
    "uniform vec4 uFogColor;\n"
    "uniform bool uFogRadial;\n"
    "varying mediump vec2 vTexCoord;\n"
    "varying mediump vec4 vColor;\n"
    "varying mediump float vFogDistance;\n"
    "varying mediump vec2 vBrightness;\n"
    "void main() {\n"
    "  vec4 texel = uTextureEnabled ? texture2D(uTexture, vTexCoord) : vec4(1.0);\n"
    "  vec4 color = texel * vColor;\n"
    "  if (uLightmapEnabled) color.rgb *= texture2D(uLightmap, vBrightness).rgb;\n"
    "  if (uAlphaTest) {\n"
    "    bool reject = false;\n"
    "    if (uAlphaFunction == 0) reject = true;\n"
    "    else if (uAlphaFunction == 1) reject = !(color.a < uAlphaReference);\n"
    "    else if (uAlphaFunction == 2) reject = !(color.a == uAlphaReference);\n"
    "    else if (uAlphaFunction == 3) reject = !(color.a <= uAlphaReference);\n"
    "    else if (uAlphaFunction == 4) reject = !(color.a > uAlphaReference);\n"
    "    else if (uAlphaFunction == 5) reject = !(color.a != uAlphaReference);\n"
    "    else if (uAlphaFunction == 6) reject = !(color.a >= uAlphaReference);\n"
    "    if (reject) discard;\n"
    "  }\n"
    "  if (uFogEnabled) {\n"
    "    float fog = 1.0;\n"
    "    if (uFogMode == 0) fog = exp(-uFogDensity * vFogDistance);\n"
    "    else if (uFogMode == 1) { float d = uFogDensity * vFogDistance; fog = exp(-(d*d)); }\n"
    "    else fog = clamp((uFogEnd - vFogDistance) / max(uFogEnd-uFogStart, 0.0001), 0.0, 1.0);\n"
    "    color = mix(uFogColor, color, clamp(fog, 0.0, 1.0));\n"
    "  }\n"
    "  gl_FragColor = color;\n"
    "}\n";
}
