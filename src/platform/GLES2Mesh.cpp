#include "platform/GLES2Mesh.h"

#include <cstring>
#include <limits>
#include <utility>


namespace
{
template <typename T>
T readField(const unsigned char* vertex, int offset)
{
    T value{};
    std::memcpy(&value, vertex + offset, sizeof(T));
    return value;
}

bool fieldFits(int offset, std::size_t bytes, int stride)
{
    return offset >= 0 && stride > 0 &&
        static_cast<std::size_t>(offset) <= static_cast<std::size_t>(stride) &&
        bytes <= static_cast<std::size_t>(stride - offset);
}
}

bool GLES2Mesh::buildFromCaptured(const RenderCapturedMesh& source, std::size_t maxBytes)
{
    if (source.empty() || source.rawReleased || source.vertexCount <= 0 || source.stride <= 0)
        return false;
    RenderInterleavedMesh view;
    view.data = source.raw.data();
    view.stride = source.stride;
    view.count = source.vertexCount;
    view.primitive = source.primitive;
    view.positionShort = source.positionShort;
    view.hasTexture = source.hasTexture;
    view.texCoordOffset = source.texCoordOffset;
    view.hasColor = source.hasColor;
    view.colorOffset = source.colorOffset;
    view.hasNormals = source.hasNormals;
    view.normalOffset = source.normalOffset;
    view.hasBrightness = source.hasBrightness;
    view.brightnessOffset = source.brightnessOffset;
    return buildFromInterleaved(view, maxBytes);
}

bool GLES2Mesh::buildFromInterleaved(const RenderInterleavedMesh& source, std::size_t maxBytes)
{
    if (uploaded() || source.data == nullptr || source.count <= 0 || source.stride <= 0 ||
        source.first < 0 || maxBytes == 0)
        return false;

    const std::size_t positionBytes = source.positionShort ? sizeof(std::int16_t) * 3u : sizeof(float) * 3u;
    if (!fieldFits(0, positionBytes, source.stride) ||
        (source.hasTexture && !fieldFits(source.texCoordOffset, sizeof(float) * 2u, source.stride)) ||
        (source.hasColor && !fieldFits(source.colorOffset, 4u, source.stride)) ||
        (source.hasNormals && !fieldFits(source.normalOffset, 3u, source.stride)) ||
        (source.hasBrightness && !fieldFits(source.brightnessOffset, sizeof(std::int16_t) * 2u, source.stride)))
        return false;

    const std::size_t count = static_cast<std::size_t>(source.count);
    const std::size_t first = static_cast<std::size_t>(source.first);
    const std::size_t stride = static_cast<std::size_t>(source.stride);
    const std::size_t maxSize = std::numeric_limits<std::size_t>::max();
    if (count > kMaxVertices || count > maxBytes / sizeof(Vertex) ||
        first > maxSize / stride || count > maxSize / stride - first)
        return false;
    // The source is an interleaved view, so guard the byte-offset arithmetic
    // before doing pointer math (particularly important on 32-bit ARM).
    const unsigned char* base = static_cast<const unsigned char*>(source.data) + first * stride;

    GLES2Mesh candidate;
    for (std::size_t i = 0; i < count; ++i)
    {
        const unsigned char* raw = base + i * static_cast<std::size_t>(source.stride);
        Vertex vertex{};
        vertex.normal[2] = 127;
        if (source.positionShort)
        {
            for (int axis = 0; axis < 3; ++axis)
                vertex.position[axis] = static_cast<float>(readField<std::int16_t>(raw, axis * 2));
        }
        else
        {
            for (int axis = 0; axis < 3; ++axis)
                vertex.position[axis] = readField<float>(raw, axis * static_cast<int>(sizeof(float)));
        }

        vertex.color[0] = vertex.color[1] = vertex.color[2] = vertex.color[3] = 255;
        vertex.brightness[0] = vertex.brightness[1] = 1;
        if (source.hasTexture)
        {
            vertex.texCoord[0] = readField<float>(raw, source.texCoordOffset);
            vertex.texCoord[1] = readField<float>(raw, source.texCoordOffset + static_cast<int>(sizeof(float)));
        }
        if (source.hasColor)
            std::memcpy(vertex.color, raw + source.colorOffset, sizeof(vertex.color));
        if (source.hasNormals)
        {
            for (int axis = 0; axis < 3; ++axis)
                vertex.normal[axis] = readField<std::int8_t>(raw, source.normalOffset + axis);
        }
        if (source.hasBrightness)
        {
            const std::int16_t u = readField<std::int16_t>(raw, source.brightnessOffset);
            const std::int16_t v = readField<std::int16_t>(raw, source.brightnessOffset + 2);
            vertex.brightness[0] = u;
            vertex.brightness[1] = v;
        }
        if (!candidate.addVertex(vertex))
            return false;
    }

    auto triangle = [&](std::size_t a, std::size_t b, std::size_t c) {
        return a < count && b < count && c < count &&
            candidate.addTriangle(static_cast<std::uint16_t>(a),
                static_cast<std::uint16_t>(b), static_cast<std::uint16_t>(c));
    };
    switch (source.primitive)
    {
    case RenderPrimitive::Quads:
        if ((count % 4u) != 0u) return false;
        for (std::size_t i = 0; i < count; i += 4u)
            if (!candidate.addQuad(static_cast<std::uint16_t>(i), static_cast<std::uint16_t>(i + 1u),
                    static_cast<std::uint16_t>(i + 2u), static_cast<std::uint16_t>(i + 3u)))
                return false;
        break;
    case RenderPrimitive::Triangles:
        if ((count % 3u) != 0u) return false;
        for (std::size_t i = 0; i < count; i += 3u)
            if (!triangle(i, i + 1u, i + 2u)) return false;
        break;
    case RenderPrimitive::TriangleStrip:
        if (count < 3u) return false;
        for (std::size_t i = 0; i + 2u < count; ++i)
            if (i & 1u) { if (!triangle(i + 1u, i, i + 2u)) return false; }
            else if (!triangle(i, i + 1u, i + 2u)) return false;
        break;
    case RenderPrimitive::TriangleFan:
        if (count < 3u) return false;
        for (std::size_t i = 1; i + 1u < count; ++i)
            if (!triangle(0, i, i + 1u)) return false;
        break;
    default:
        return false;
    }

    if (candidate.cpuBytes() > maxBytes)
        return false;
    *this = std::move(candidate);
    return true;
}

GLES2Mesh::~GLES2Mesh() { destroyGpu(); }

GLES2Mesh::GLES2Mesh(GLES2Mesh&& other) noexcept { moveFrom(other); }

GLES2Mesh& GLES2Mesh::operator=(GLES2Mesh&& other) noexcept
{
    if (this != &other)
    {
        destroyGpu();
        moveFrom(other);
    }
    return *this;
}

void GLES2Mesh::moveFrom(GLES2Mesh& other) noexcept
{
    vertices_ = std::move(other.vertices_);
    indices_ = std::move(other.indices_);
    vertexBuffer_ = other.vertexBuffer_;
    indexBuffer_ = other.indexBuffer_;
    uploadedIndexCount_ = other.uploadedIndexCount_;
    uploadedBytes_ = other.uploadedBytes_;
    other.vertexBuffer_ = 0;
    other.indexBuffer_ = 0;
    other.uploadedIndexCount_ = 0;
    other.uploadedBytes_ = 0;
}

bool GLES2Mesh::addVertex(const Vertex& vertex)
{
    if (uploaded() || vertices_.size() >= kMaxVertices ||
        cpuBytes() > kDefaultMaxBytes - sizeof(Vertex))
        return false;
    vertices_.push_back(vertex);
    return true;
}

bool GLES2Mesh::addTriangle(std::uint16_t a, std::uint16_t b, std::uint16_t c)
{
    if (uploaded() || a >= vertices_.size() || b >= vertices_.size() || c >= vertices_.size())
        return false;
    if (indices_.size() > static_cast<std::size_t>(std::numeric_limits<GLsizei>::max()) - 3u ||
        cpuBytes() > kDefaultMaxBytes - 3u * sizeof(std::uint16_t))
        return false;
    indices_.push_back(a);
    indices_.push_back(b);
    indices_.push_back(c);
    return true;
}

bool GLES2Mesh::addQuad(std::uint16_t a, std::uint16_t b, std::uint16_t c, std::uint16_t d)
{
    if (indices_.size() > static_cast<std::size_t>(std::numeric_limits<GLsizei>::max()) - 6u ||
        cpuBytes() > kDefaultMaxBytes - 6u * sizeof(std::uint16_t))
        return false;
    if (a >= vertices_.size() || b >= vertices_.size() || c >= vertices_.size() || d >= vertices_.size())
        return false;
    if (uploaded()) return false;
    indices_.push_back(a); indices_.push_back(b); indices_.push_back(c);
    indices_.push_back(a); indices_.push_back(c); indices_.push_back(d);
    return true;
}

void GLES2Mesh::clearCpu()
{
    vertices_.clear();
    indices_.clear();
    vertices_.shrink_to_fit();
    indices_.shrink_to_fit();
}

void GLES2Mesh::destroyGpu()
{
    // Caller must ensure a valid owning context is current.
    if (vertexBuffer_ != 0) glDeleteBuffers(1, &vertexBuffer_);
    if (indexBuffer_ != 0) glDeleteBuffers(1, &indexBuffer_);
    vertexBuffer_ = indexBuffer_ = 0;
    uploadedIndexCount_ = 0;
    uploadedBytes_ = 0;
}

bool GLES2Mesh::upload(std::size_t maxBytes)
{
    if (uploaded() || vertices_.empty() || indices_.empty())
        return false;
    if (indices_.size() > static_cast<std::size_t>(std::numeric_limits<GLsizei>::max()))
        return false;
    const std::size_t vBytes = vertices_.size() * sizeof(Vertex);
    const std::size_t iBytes = indices_.size() * sizeof(std::uint16_t);
    if (vBytes > maxBytes || iBytes > maxBytes - vBytes)
        return false;

    // Ignore stale errors from unrelated renderer operations.
    while (glGetError() != GL_NO_ERROR) {}
    GLuint buffers[2] = {0, 0};
    glGenBuffers(2, buffers);
    if (buffers[0] == 0 || buffers[1] == 0)
    {
        if (buffers[0] != 0) glDeleteBuffers(1, &buffers[0]);
        if (buffers[1] != 0) glDeleteBuffers(1, &buffers[1]);
        return false;
    }

    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vBytes), vertices_.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(iBytes), indices_.data(), GL_STATIC_DRAW);

    const GLenum error = glGetError();
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    if (error != GL_NO_ERROR)
    {
        glDeleteBuffers(2, buffers);
        return false;
    }

    vertexBuffer_ = buffers[0];
    indexBuffer_ = buffers[1];
    uploadedIndexCount_ = static_cast<GLsizei>(indices_.size());
    uploadedBytes_ = vBytes + iBytes;
    return true;
}

bool GLES2Mesh::draw(GLint position, GLint texCoord, GLint color, GLint normal, GLint brightness) const
{
    if (!uploaded() || position < 0)
        return false;

    while (glGetError() != GL_NO_ERROR) {}
    glBindBuffer(GL_ARRAY_BUFFER, vertexBuffer_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indexBuffer_);
    const GLsizei stride = static_cast<GLsizei>(sizeof(Vertex));
    glEnableVertexAttribArray(static_cast<GLuint>(position));
    glVertexAttribPointer(static_cast<GLuint>(position), 3, GL_FLOAT, GL_FALSE, stride,
        reinterpret_cast<const GLvoid*>(offsetof(Vertex, position)));

    if (texCoord >= 0)
    {
        glEnableVertexAttribArray(static_cast<GLuint>(texCoord));
        glVertexAttribPointer(static_cast<GLuint>(texCoord), 2, GL_FLOAT, GL_FALSE, stride,
            reinterpret_cast<const GLvoid*>(offsetof(Vertex, texCoord)));
    }
    if (color >= 0)
    {
        glEnableVertexAttribArray(static_cast<GLuint>(color));
        glVertexAttribPointer(static_cast<GLuint>(color), 4, GL_UNSIGNED_BYTE, GL_TRUE, stride,
            reinterpret_cast<const GLvoid*>(offsetof(Vertex, color)));
    }
    if (normal >= 0)
    {
        glEnableVertexAttribArray(static_cast<GLuint>(normal));
        glVertexAttribPointer(static_cast<GLuint>(normal), 3, GL_BYTE, GL_TRUE, stride,
            reinterpret_cast<const GLvoid*>(offsetof(Vertex, normal)));
    }
    if (brightness >= 0)
    {
        glEnableVertexAttribArray(static_cast<GLuint>(brightness));
        glVertexAttribPointer(static_cast<GLuint>(brightness), 2, GL_SHORT, GL_FALSE, stride,
            reinterpret_cast<const GLvoid*>(offsetof(Vertex, brightness)));
    }

    glDrawElements(GL_TRIANGLES, uploadedIndexCount_, GL_UNSIGNED_SHORT, nullptr);

    glDisableVertexAttribArray(static_cast<GLuint>(position));
    if (texCoord >= 0) glDisableVertexAttribArray(static_cast<GLuint>(texCoord));
    if (color >= 0) glDisableVertexAttribArray(static_cast<GLuint>(color));
    if (normal >= 0) glDisableVertexAttribArray(static_cast<GLuint>(normal));
    if (brightness >= 0) glDisableVertexAttribArray(static_cast<GLuint>(brightness));
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    return glGetError() == GL_NO_ERROR;
}

std::size_t GLES2Mesh::cpuBytes() const
{
    return vertices_.size() * sizeof(Vertex) + indices_.size() * sizeof(std::uint16_t);
}

std::size_t GLES2Mesh::gpuBytes() const
{
    return uploadedBytes_;
}
