#include "platform/GLES2MatrixStack.h"

#include <cassert>
#include <cmath>

using GLES2MatrixStack::Mode;
using GLES2MatrixStack::Stack;

static bool near(float a, float b) { return std::fabs(a-b) < 1.0e-5f; }

int main()
{
    Stack stack;
    assert(near(stack.modelView()[0], 1.0f));
    assert(stack.depth(Mode::ModelView) == 1);

    stack.translate(2.0f, 3.0f, 4.0f);
    assert(near(stack.modelView()[12], 2.0f));
    assert(near(stack.modelView()[13], 3.0f));
    assert(near(stack.modelView()[14], 4.0f));

    assert(stack.push());
    stack.scale(2.0f, 3.0f, 4.0f);
    assert(near(stack.modelView()[0], 2.0f));
    assert(near(stack.modelView()[5], 3.0f));
    assert(stack.pop());
    assert(near(stack.modelView()[0], 1.0f));
    assert(near(stack.modelView()[12], 2.0f));

    stack.setMode(Mode::Projection);
    stack.loadIdentity();
    stack.ortho(-2, 2, -1, 1, -10, 10);
    assert(near(stack.projection()[0], 0.5f));
    assert(near(stack.projection()[5], 1.0f));
    assert(near(stack.projection()[10], -0.1f));

    stack.setMode(Mode::ModelView);
    stack.loadIdentity();
    stack.rotate(90.0f, 0.0f, 0.0f, 1.0f);
    assert(near(stack.modelView()[0], 0.0f));
    assert(near(stack.modelView()[1], 1.0f));
    assert(near(stack.modelView()[4], -1.0f));
    assert(near(stack.modelView()[5], 0.0f));

    stack.setMode(Mode::Projection);
    stack.loadIdentity();
    stack.frustum(-1, 1, -1, 1, 1, 10);
    assert(near(stack.projection()[0], 1.0f));
    assert(near(stack.projection()[5], 1.0f));
    assert(near(stack.projection()[11], -1.0f));
    assert(near(stack.projection()[14], -20.0f / 9.0f));

    stack.setMode(Mode::Texture);
    stack.translate(0.25f, 0.5f, 0.0f);
    assert(stack.push());
    stack.scale(2.0f, 2.0f, 1.0f);
    assert(near(stack.texture()[0], 2.0f));
    assert(stack.pop());
    assert(near(stack.texture()[0], 1.0f));
    assert(near(stack.texture()[12], 0.25f));
    stack.setTextureUnit(1);
    assert(near(stack.texture()[0], 1.0f));
    stack.translate(0.75f, 0.0f, 0.0f);
    assert(near(stack.texture()[12], 0.75f));
    stack.setTextureUnit(0);
    assert(near(stack.texture()[12], 0.25f));

    stack.setMode(Mode::ModelView);
    for (std::size_t i = 1; i < Stack::kDepth; ++i) assert(stack.push());
    assert(!stack.push());
    for (std::size_t i = 1; i < Stack::kDepth; ++i) assert(stack.pop());
    assert(!stack.pop());
    return 0;
}
