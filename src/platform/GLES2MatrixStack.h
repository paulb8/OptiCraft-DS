#pragma once

#include <cstddef>

// CPU-side OpenGL-compatible matrix stacks for GLES2. GLES2 has no fixed-
// function matrix stack, so the compatibility renderer owns these matrices
// and uploads the active values as shader uniforms.
namespace GLES2MatrixStack
{
enum class Mode { ModelView, Projection, Texture };

class Stack
{
public:
    static constexpr std::size_t kDepth = 32;
    using Matrix = float[16];

    Stack();

    void setMode(Mode mode);
    void setTextureUnit(int unit);
    Mode mode() const;
    void loadIdentity();
    bool push();
    bool pop();
    void multiply(const float matrix[16]);
    void translate(float x, float y, float z);
    void scale(float x, float y, float z);
    void rotate(float degrees, float x, float y, float z);
    void frustum(float left, float right, float bottom, float top, float nearValue, float farValue);
    void ortho(float left, float right, float bottom, float top, float nearValue, float farValue);

    const float* current() const;
    const float* modelView() const;
    const float* projection() const;
    const float* texture() const;
    const float* texture(int unit) const;
    std::size_t depth(Mode mode) const;

    static void identity(float matrix[16]);
    static void multiply(float out[16], const float left[16], const float right[16]);

private:
    struct MatrixStack
    {
        Matrix values[kDepth];
        std::size_t top = 0;
    };

    MatrixStack& active();
    const MatrixStack& get(Mode mode) const;

    MatrixStack modelView_;
    MatrixStack projection_;
    MatrixStack texture_[2];
    int textureUnit_ = 0;
    Mode mode_ = Mode::ModelView;
};
}
