#pragma once

#include <iosfwd>
#include <memory>

// Row-streaming PNG decoder for memory-starved targets.
//
// stb_image holds the whole compressed file, the whole inflated image and the
// whole converted image at once, and BufferedImage then copies the result: a
// 256x256 atlas (terrain.png) peaks near 900 KB, which is most of a DS's heap.
// This decodes straight into the caller's final RGBA buffer one scanline at a
// time, so the only memory beyond the destination is zlib's inflate state
// (~40 KB) and two scanlines.
//
// Handles every non-interlaced PNG (all colour types and bit depths, PLTE and
// tRNS). Returns false with *error set for anything else, in which case the
// stream position is unspecified.
// Receives an image one finished RGBA8 scanline at a time. Lets a consumer that
// does not need the whole picture (a 64x64 sample of a colour map, a direct
// conversion into video memory) skip the width*height*4 buffer entirely.
struct PngRowSink
{
	virtual ~PngRowSink() {}
	// Called once the size is known. Return false to abort (reported as "outofmem").
	virtual bool begin(int width, int height) = 0;
	// Where scanline y should be written: width*4 bytes.
	virtual unsigned char* rowTarget(int y) = 0;
	// Scanline y is complete in the buffer rowTarget(y) returned.
	virtual void rowDone(int y) { (void)y; }
};

bool decodePngRows(std::istream& in, PngRowSink& sink, const char** error);

bool decodePngStreaming(std::istream& in, int& width, int& height,
                        std::unique_ptr<unsigned char[]>& rgba, const char** error);
