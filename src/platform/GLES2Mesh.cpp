#include "platform/GLES2Mesh.h"

#include <cstring>
#include <limits>
#include <utility>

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
    other.vertexBuffer_ = 0;
    other.indexBuffer_ = 0;
    other.uploadedIndexCount_ = 0;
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
        glVertexAttribPointer(static_cast<GLuint>(normal), 3, GL_FLOAT, GL_FALSE, stride,
            reinterpret_cast<const GLvoid*>(offsetof(Vertex, normal)));
    }
    if (brightness >= 0)
    {
        glEnableVertexAttribArray(static_cast<GLuint>(brightness));
        glVertexAttribPointer(static_cast<GLuint>(brightness), 2, GL_UNSIGNED_BYTE, GL_TRUE, stride,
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
    return uploaded() ? cpuBytes() : 0;
}
