#include "platform/RenderAPI.h"

void renderStaticMeshCreate(RenderStaticMesh& mesh)
{
    renderStaticMeshDestroy(mesh);
#if PLATFORM_PERSISTENT_RENDER_MESH
    mesh.persistentHandle = renderCreatePersistentMesh();
#endif
}

void renderStaticMeshDestroy(RenderStaticMesh& mesh)
{
#if PLATFORM_PERSISTENT_RENDER_MESH
    if (mesh.persistentHandle > 0)
        renderDestroyPersistentMesh(mesh.persistentHandle);
#endif
    mesh.persistentHandle = 0;
    mesh.persistentReady = false;
    mesh.captured.clear();
}

bool renderStaticMeshCompile(RenderStaticMesh& mesh, const RenderInterleavedMesh& source, bool allowCpuFallback)
{
#if PLATFORM_PERSISTENT_RENDER_MESH
    if (mesh.persistentHandle > 0)
    {
        // Keep the last published GPU mesh alive if a replacement cannot fit
        // the Pi's aggregate VBO budget. CPU-copy fallback would quietly turn
        // a bounded GPU cache into an unbounded per-section RAM cache.
        if (renderCompilePersistentMesh(mesh.persistentHandle, source))
        {
            mesh.persistentReady = true;
            mesh.captured.clear();
            return true;
        }
        // A failed replacement leaves the previously uploaded mesh intact.
        // Keep it drawable when the caller explicitly forbids CPU fallback.
        if (!allowCpuFallback)
            return false;
        mesh.persistentReady = false;
#if PLATFORM_PI
        // A small non-terrain cache may use the bounded CPU fallback. Release
        // its failed GPU allocation first so it cannot strand the shared Pi
        // VBO budget while the captured copy is active.
        renderDestroyPersistentMesh(mesh.persistentHandle);
        mesh.persistentHandle = renderCreatePersistentMesh();
#endif
    }
#endif

    mesh.persistentReady = false;
#if PLATFORM_PI
    if (!allowCpuFallback)
        return false;
#endif
    mesh.captured.clear();
    return renderCaptureInterleaved(source, mesh.captured, false);
}

bool renderStaticMeshDraw(const RenderStaticMesh& mesh)
{
#if PLATFORM_PERSISTENT_RENDER_MESH
    if (mesh.persistentReady && renderDrawPersistentMesh(mesh.persistentHandle))
        return true;
#endif
    return renderDrawCaptured(mesh.captured);
}
