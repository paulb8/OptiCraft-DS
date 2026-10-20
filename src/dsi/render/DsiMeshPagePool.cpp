#ifdef DSI_PLATFORM

#include "dsi/render/DsiMeshPagePool.h"

#include "platform/PlatformTuning.h"

#include <cstdlib>
#include <cstring>

namespace
{

// The pool reserved in .bss, which is the pool on a DS; with big RAM
// (DsLiteMemoryTuning.h) a larger one is taken from the heap, once.
const unsigned kStaticPages = PLATFORM_DSI_MESH_POOL_PAGES;
std::uint32_t g_staticWords[kStaticPages * DsiMeshPages::kPageWords];
std::uint16_t g_staticNext[kStaticPages];
std::uint16_t g_staticUsed[kStaticPages];

unsigned kPages = kStaticPages;
std::uint32_t *g_words = g_staticWords;
std::uint16_t *g_next = g_staticNext;
std::uint16_t *g_used = g_staticUsed;
std::uint16_t g_freeHead = DsiMeshPages::kNone;
unsigned g_freeCount = 0;
bool g_ready = false;

void ensureReady()
{
	if (g_ready)
		return;
	if (dsiBigRam())
	{
		const unsigned pages = PLATFORM_DSI_MESH_POOL_PAGES_BIG;
		void *words = std::malloc(static_cast<std::size_t>(pages) * DsiMeshPages::kPageWords * sizeof(std::uint32_t));
		void *links = std::malloc(static_cast<std::size_t>(pages) * 2 * sizeof(std::uint16_t));
		if (words != nullptr && links != nullptr)
		{
			kPages = pages;
			g_words = static_cast<std::uint32_t *>(words);
			g_next = static_cast<std::uint16_t *>(links);
			g_used = g_next + pages;
		}
		else
		{
			std::free(words);
			std::free(links);
		}
	}
	for (unsigned i = 0; i < kPages; ++i)
		g_next[i] = static_cast<std::uint16_t>(i + 1 < kPages ? i + 1 : DsiMeshPages::kNone);
	g_freeHead = 0;
	g_freeCount = kPages;
	g_ready = true;
}

} // namespace

bool DsiMeshPages::append(const std::uint32_t *words, unsigned count)
{
	if (count == 0 || count > kPageWords)
		return count == 0;
	if (tail == kNone || g_used[tail] + count > kPageWords)
	{
		ensureReady();
		if (g_freeHead == kNone)
			return false;
		const std::uint16_t page = g_freeHead;
		g_freeHead = g_next[page];
		--g_freeCount;
		g_next[page] = kNone;
		g_used[page] = 0;
		if (tail == kNone)
			head = page;
		else
			g_next[tail] = page;
		tail = page;
		++pageCount;
	}
	std::memcpy(g_words + static_cast<std::size_t>(tail) * kPageWords + g_used[tail], words, count * sizeof(std::uint32_t));
	g_used[tail] = static_cast<std::uint16_t>(g_used[tail] + count);
	return true;
}

void DsiMeshPages::release()
{
	if (head == kNone)
		return;
	g_next[tail] = g_freeHead;
	g_freeHead = head;
	g_freeCount += pageCount;
	head = tail = kNone;
	pageCount = 0;
}

std::uint16_t DsiMeshPages::nextPage(std::uint16_t page) { return g_next[page]; }
const std::uint32_t *DsiMeshPages::pageWords(std::uint16_t page) { return g_words + static_cast<std::size_t>(page) * kPageWords; }
unsigned DsiMeshPages::pageWordCount(std::uint16_t page) { return g_used[page]; }

unsigned DsiMeshPages::freePages()
{
	ensureReady();
	return g_freeCount;
}

unsigned DsiMeshPages::totalPages()
{
	ensureReady();
	return kPages;
}

#endif // DSI_PLATFORM
