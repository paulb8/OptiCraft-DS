#pragma once

#include <new>
#include <utility>

// A local object too large for a small stack, kept in static storage instead.
//
// The DS has about 15 KB of stack in all; a ChunkCache alone is 4.4 KB. This
// builds the object in a static buffer and destroys it at the end of the
// scope, so the code reads as if it were a local. One buffer per (T, Tag): the
// function must not be entered again while its object is alive, and two
// places that could be live at once need different tags.
template <class T, class Tag>
class StaticLocal
{
public:
	template <class... Args>
	explicit StaticLocal(Args&&... args) : object(new (storage()) T(std::forward<Args>(args)...)) {}
	~StaticLocal() { object->~T(); }
	StaticLocal(const StaticLocal&) = delete;
	StaticLocal& operator=(const StaticLocal&) = delete;

	T& get() { return *object; }

private:
	static void* storage()
	{
		alignas(T) static unsigned char bytes[sizeof(T)];
		return bytes;
	}

	T* object;
};
