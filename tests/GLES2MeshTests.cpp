#include "platform/GLES2Mesh.h"

#include <cassert>
#include <cstdint>
#include <cstring>

struct TestVertex
{
    float position[3];
    float uv[2];
    std::uint8_t color[4];
    std::int8_t normal[3];
    std::int8_t padding;
    std::int16_t lightmap[2];
};

int main()
{
    TestVertex vertices[4] = {
        {{0,0,0},{0,0},{255,255,255,255},{0,0,127},0,{0,0}},
        {{1,0,0},{1,0},{255,255,255,255},{0,0,127},0,{16,0}},
        {{1,1,0},{1,1},{255,255,255,255},{0,0,127},0,{16,16}},
        {{0,1,0},{0,1},{255,255,255,255},{0,0,127},0,{0,16}}
    };

    RenderInterleavedMesh source;
    source.data = vertices;
    source.stride = sizeof(TestVertex);
    source.count = 4;
    source.primitive = RenderPrimitive::Quads;
    source.hasTexture = true;
    source.texCoordOffset = offsetof(TestVertex, uv);
    source.hasColor = true;
    source.colorOffset = offsetof(TestVertex, color);
    source.hasNormals = true;
    source.normalOffset = offsetof(TestVertex, normal);
    source.hasBrightness = true;
    source.brightnessOffset = offsetof(TestVertex, lightmap);

    GLES2Mesh mesh;
    assert(mesh.buildFromInterleaved(source));
    assert(mesh.vertexCount() == 4);
    assert(mesh.indexCount() == 6);
    assert(mesh.cpuBytes() == 4 * sizeof(GLES2Mesh::Vertex) + 6 * sizeof(std::uint16_t));

    RenderCapturedMesh captured;
    captured.raw.resize((sizeof(vertices) + sizeof(std::int32_t) - 1) / sizeof(std::int32_t));
    std::memcpy(captured.raw.data(), vertices, sizeof(vertices));
    captured.vertexCount = 4;
    captured.stride = sizeof(TestVertex);
    captured.primitive = RenderPrimitive::Quads;
    captured.hasTexture = true;
    captured.texCoordOffset = offsetof(TestVertex, uv);
    captured.hasColor = true;
    captured.colorOffset = offsetof(TestVertex, color);
    captured.hasNormals = true;
    captured.normalOffset = offsetof(TestVertex, normal);
    captured.hasBrightness = true;
    captured.brightnessOffset = offsetof(TestVertex, lightmap);
    GLES2Mesh capturedMesh;
    assert(capturedMesh.buildFromCaptured(captured));
    assert(capturedMesh.vertexCount() == 4);
    assert(capturedMesh.indexCount() == 6);

    source.primitive = RenderPrimitive::TriangleStrip;
    GLES2Mesh strip;
    assert(strip.buildFromInterleaved(source));
    assert(strip.indexCount() == 6);

    source.primitive = RenderPrimitive::Lines;
    GLES2Mesh unsupported;
    assert(!unsupported.buildFromInterleaved(source));

    source.primitive = RenderPrimitive::Quads;
    GLES2Mesh tooSmall;
    assert(!tooSmall.buildFromInterleaved(source, 1));

#if SIZE_MAX <= UINT32_MAX
    // This view would wrap the byte offset on 32-bit targets before pointer
    // arithmetic; it must be rejected without dereferencing the fake buffer.
    source.data = vertices;
    source.first = INT32_MAX;
    source.count = 1;
    source.stride = sizeof(TestVertex);
    GLES2Mesh overflowingView;
    assert(!overflowingView.buildFromInterleaved(source));
#endif
    return 0;
}
