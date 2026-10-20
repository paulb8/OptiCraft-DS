#pragma once

#ifdef DSI_PLATFORM

// Where chunk section meshes are kept on the DS: a fixed pool of 1 KB pages,
// reserved in .bss, that a mesh takes and hands back a page at a time.
//
// A section's compiled mesh used to be one heap block of its exact size, 3 to
// 69 KB, replaced by another of a different size each time the section was
// rebuilt or given up for the budget. Nothing else on the heap comes and goes
// in sizes like that, and after a few minutes of walking the holes it left no
// longer fitted anything: real hardware ran out of memory with 350 KB free
// (live 1438 KB, heap at its 1788 KB ceiling). Pages are all one size, so a
// mesh that goes leaves room any other mesh can use, and none of it is on the
// heap to begin with.
//
// The pool is also the hard limit on mesh memory. PLATFORM_DSI_MESH_BUDGET_BYTES
// (RenderGlobalDsi.cpp) keeps the published meshes below it; what is left over
// is for the section being built.

#include <cstddef>
#include <cstdint>

class DsiMeshPages
{
public:
	static const unsigned kPageWords = 256u;
	static const std::uint16_t kNone = 0xFFFFu;

	DsiMeshPages() = default;
	~DsiMeshPages() { release(); }
	DsiMeshPages(const DsiMeshPages &) = delete;
	DsiMeshPages &operator=(const DsiMeshPages &) = delete;
	DsiMeshPages(DsiMeshPages &&other) noexcept
		: head(other.head), tail(other.tail), pageCount(other.pageCount)
	{
		other.head = other.tail = kNone;
		other.pageCount = 0;
	}
	DsiMeshPages &operator=(DsiMeshPages &&other) noexcept
	{
		if (this != &other)
		{
			release();
			head = other.head;
			tail = other.tail;
			pageCount = other.pageCount;
			other.head = other.tail = kNone;
			other.pageCount = 0;
		}
		return *this;
	}

	// Adds one run of GPU command words, kept whole within a page (a page is
	// sent to the GPU on its own, so a packed command group must not straddle
	// two). False if the pool has no page left; nothing is added then.
	bool append(const std::uint32_t *words, unsigned count);
	void release();

	bool empty() const { return head == kNone; }
	std::size_t byteSize() const { return static_cast<std::size_t>(pageCount) * kPageWords * sizeof(std::uint32_t); }

	// For the draw call: each page is its own command list.
	std::uint16_t firstPage() const { return head; }
	static std::uint16_t nextPage(std::uint16_t page);
	static const std::uint32_t *pageWords(std::uint16_t page);
	static unsigned pageWordCount(std::uint16_t page);

	static unsigned freePages();
	static unsigned totalPages();

private:
	std::uint16_t head = kNone;
	std::uint16_t tail = kNone;
	std::uint16_t pageCount = 0;
};

#endif // DSI_PLATFORM
