#pragma once

#include <GLES2/gl2.h>
#include <cstddef>
#include <cstdint>
#include <vector>
#include "platform/RenderAPI.h"

// A bounded, context-owned GLES2 indexed mesh. Indices are 16-bit because
// GLES2 does not guarantee GL_UNSIGNED_INT element indices on Pi-era GPUs.
class GLES2Mesh
{
public:
    struct Vertex
    {
        float position[3];
        float texCoord[2];
        std::uint8_t color[4];
        std::int8_t normal[3];
        std::int16_t brightness[2];
    };

    static_assert(sizeof(Vertex) == 32, "GLES2 vertex layout must remain 32 bytes");

    static constexpr std::size_t kMaxVertices = 65535;
    static constexpr std::size_t kDefaultMaxBytes = 640u * 1024u;

    GLES2Mesh() = default;
    ~GLES2Mesh();
    GLES2Mesh(const GLES2Mesh&) = delete;
    GLES2Mesh& operator=(const GLES2Mesh&) = delete;
    GLES2Mesh(GLES2Mesh&& other) noexcept;
    GLES2Mesh& operator=(GLES2Mesh&& other) noexcept;

    bool buildFromInterleaved(const RenderInterleavedMesh& source, std::size_t maxBytes = kDefaultMaxBytes);
    bool buildFromCaptured(const RenderCapturedMesh& source, std::size_t maxBytes = kDefaultMaxBytes);
    bool addVertex(const Vertex& vertex);
    bool addTriangle(std::uint16_t a, std::uint16_t b, std::uint16_t c);
    bool addQuad(std::uint16_t a, std::uint16_t b, std::uint16_t c, std::uint16_t d);
    void clearCpu();
    void destroyGpu();

    // Upload must run while the owning GLES2 context is current.
    bool upload(std::size_t maxBytes = kDefaultMaxBytes);
    // Attribute locations are supplied by the active shader program.
    bool draw(GLint position, GLint texCoord, GLint color, GLint normal, GLint brightness) const;

    bool uploaded() const { return vertexBuffer_ != 0 && indexBuffer_ != 0; }
    std::size_t vertexCount() const { return vertices_.size(); }
    std::size_t indexCount() const { return indices_.size(); }
    std::size_t cpuBytes() const;
    std::size_t gpuBytes() const;
    GLuint vertexBuffer() const { return vertexBuffer_; }
    GLuint indexBuffer() const { return indexBuffer_; }

private:
    void moveFrom(GLES2Mesh& other) noexcept;

    std::vector<Vertex> vertices_;
    std::vector<std::uint16_t> indices_;
    GLuint vertexBuffer_ = 0;
    GLuint indexBuffer_ = 0;
    GLsizei uploadedIndexCount_ = 0;
    std::size_t uploadedBytes_ = 0;
};
