#pragma once

#include <SDL_opengles2.h>

class GLES2ShaderProgram
{
public:
    GLES2ShaderProgram() = default;
    ~GLES2ShaderProgram();

    GLES2ShaderProgram(const GLES2ShaderProgram&) = delete;
    GLES2ShaderProgram& operator=(const GLES2ShaderProgram&) = delete;

    bool create(const char* vertexSource, const char* fragmentSource, char* error, int errorCapacity);
    void destroy();
    bool valid() const { return program_ != 0; }
    GLuint handle() const { return program_; }

    void use() const;
    GLint attribute(const char* name) const;
    GLint uniform(const char* name) const;
    void setMatrix(GLint location, const float* matrix) const;
    void setInt(GLint location, int value) const;
    void setFloat(GLint location, float value) const;
    void setVec4(GLint location, const float* value) const;

private:
    static GLuint compile(GLenum type, const char* source, char* error, int errorCapacity);
    GLuint program_ = 0;
};

// GLSL ES 1.00 compatibility shader. Fixed-function state is supplied through
// uniforms/attributes; alpha testing and fog are shader operations in GLES2.
namespace GLES2DefaultShaders
{
extern const char* const Vertex;
extern const char* const Fragment;
}
