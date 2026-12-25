#include "platform/GLES2MatrixStack.h"

#include <cmath>
#include <cstring>

namespace GLES2MatrixStack
{
Stack::Stack()
{
    identity(modelView_.values[0]);
    identity(projection_.values[0]);
    identity(texture_[0].values[0]);
    identity(texture_[1].values[0]);
}

void Stack::identity(float m[16])
{
    std::memset(m, 0, 16 * sizeof(float));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

void Stack::multiply(float out[16], const float a[16], const float b[16])
{
    float result[16];
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row)
        {
            float value = 0.0f;
            for (int component = 0; component < 4; ++component)
                value += a[component * 4 + row] * b[column * 4 + component];
            result[column * 4 + row] = value;
        }
    std::memcpy(out, result, sizeof(result));
}

Stack::MatrixStack& Stack::active()
{
    if (mode_ == Mode::Projection) return projection_;
    if (mode_ == Mode::Texture) return texture_[textureUnit_];
    return modelView_;
}

const Stack::MatrixStack& Stack::get(Mode mode) const
{
    if (mode == Mode::Projection) return projection_;
    if (mode == Mode::Texture) return texture_[textureUnit_];
    return modelView_;
}

void Stack::setMode(Mode mode) { mode_ = mode; }
void Stack::setTextureUnit(int unit) { textureUnit_ = unit == 1 ? 1 : 0; }
Mode Stack::mode() const { return mode_; }
void Stack::loadIdentity() { identity(active().values[active().top]); }

bool Stack::push()
{
    MatrixStack& stack = active();
    if (stack.top + 1 >= kDepth)
        return false;
    std::memcpy(stack.values[stack.top + 1], stack.values[stack.top], sizeof(Matrix));
    ++stack.top;
    return true;
}

bool Stack::pop()
{
    MatrixStack& stack = active();
    if (stack.top == 0)
        return false;
    --stack.top;
    return true;
}

void Stack::multiply(const float matrix[16])
{
    Matrix result;
    multiply(result, active().values[active().top], matrix);
    std::memcpy(active().values[active().top], result, sizeof(result));
}

void Stack::translate(float x, float y, float z)
{
    Matrix m;
    identity(m);
    m[12] = x; m[13] = y; m[14] = z;
    multiply(m);
}

void Stack::scale(float x, float y, float z)
{
    Matrix m;
    identity(m);
    m[0] = x; m[5] = y; m[10] = z;
    multiply(m);
}

void Stack::rotate(float degrees, float x, float y, float z)
{
    const float length = std::sqrt(x*x + y*y + z*z);
    if (length < 1.0e-6f) return;
    x /= length; y /= length; z /= length;
    const float radians = degrees * (3.14159265358979323846f / 180.0f);
    const float c = std::cos(radians), s = std::sin(radians), t = 1.0f - c;
    Matrix m;
    identity(m);
    m[0] = t*x*x+c;     m[4] = t*x*y-s*z; m[8]  = t*x*z+s*y;
    m[1] = t*x*y+s*z;   m[5] = t*y*y+c;   m[9]  = t*y*z-s*x;
    m[2] = t*x*z-s*y;   m[6] = t*y*z+s*x; m[10] = t*z*z+c;
    multiply(m);
}

void Stack::frustum(float l, float r, float b, float t, float n, float f)
{
    if (n <= 0.0f || f <= 0.0f || n == f || l == r || b == t) return;
    Matrix m = {};
    m[0] = (2.0f*n)/(r-l);
    m[5] = (2.0f*n)/(t-b);
    m[8] = (r+l)/(r-l);
    m[9] = (t+b)/(t-b);
    m[10] = -(f+n)/(f-n);
    m[11] = -1.0f;
    m[14] = -(2.0f*f*n)/(f-n);
    multiply(m);
}

void Stack::ortho(float l, float r, float b, float t, float n, float f)
{
    if (l == r || b == t || n == f) return;
    Matrix m;
    identity(m);
    m[0] = 2.0f/(r-l); m[5] = 2.0f/(t-b); m[10] = -2.0f/(f-n);
    m[12] = -(r+l)/(r-l); m[13] = -(t+b)/(t-b); m[14] = -(f+n)/(f-n);
    multiply(m);
}

const float* Stack::current() const { return get(mode_).values[get(mode_).top]; }
const float* Stack::modelView() const { return modelView_.values[modelView_.top]; }
const float* Stack::projection() const { return projection_.values[projection_.top]; }
const float* Stack::texture() const { return texture_[textureUnit_].values[textureUnit_].values[textureUnit_].top]; }
const float* Stack::texture(int unit) const { const MatrixStack& stack = texture_[unit == 1 ? 1 : 0]; return stack.values[stack.top]; }
std::size_t Stack::depth(Mode mode) const { return get(mode).top + 1; }
}
