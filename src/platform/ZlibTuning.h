#pragma once

#include "platform/PlatformConfig.h"

// deflate's working memory is (1 << (windowBits + 2)) + (1 << (memLevel + 9))
// bytes: 256 KB + 128 KB... at zlib's defaults of 15 and 8, about 268 KB per
// stream. On a 4 MB DS that is a sixth of the heap for the duration of every
// chunk save. windowBits 12 / memLevel 5 costs 32 KB instead, for slightly
// larger output. The result is an ordinary zlib/gzip stream that any inflate
// (including the PC build's, with its default 32 KB window) reads unchanged.
//
// inflate is left alone: it must keep the full 15-bit window to read data that
// was written elsewhere.
#if PLATFORM_DSI
#  define PLATFORM_DEFLATE_WINDOW_BITS 12
#  define PLATFORM_DEFLATE_MEM_LEVEL   5
#else
#  define PLATFORM_DEFLATE_WINDOW_BITS 15
#  define PLATFORM_DEFLATE_MEM_LEVEL   8
#endif
