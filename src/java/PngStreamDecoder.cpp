#include "java/PngStreamDecoder.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <istream>
#include <new>

#include <zlib.h>

namespace
{

std::uint32_t be32(const unsigned char* p)
{
	return (std::uint32_t)p[0] << 24 | (std::uint32_t)p[1] << 16 | (std::uint32_t)p[2] << 8 | p[3];
}

bool readExact(std::istream& in, unsigned char* dst, std::size_t n)
{
	in.read(reinterpret_cast<char*>(dst), (std::streamsize)n);
	return (std::size_t)in.gcount() == n;
}

bool skipBytes(std::istream& in, std::uint32_t n)
{
	unsigned char scratch[64];
	while (n > 0)
	{
		const std::uint32_t step = n < sizeof(scratch) ? n : (std::uint32_t)sizeof(scratch);
		if (!readExact(in, scratch, step))
			return false;
		n -= step;
	}
	return true;
}

int paeth(int a, int b, int c)
{
	const int p = a + b - c;
	const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
	if (pa <= pb && pa <= pc)
		return a;
	return pb <= pc ? b : c;
}

struct Header
{
	int width = 0, height = 0, bitDepth = 0, colorType = 0;
	int channels = 0;      // samples per pixel as stored
	int bytesPerPixel = 0; // filter distance, at least 1
	std::size_t rowBytes = 0;
};

struct Palette
{
	unsigned char rgb[256 * 3];
	unsigned char alpha[256];
	int count = 0;
	bool hasKey = false; // tRNS colour key for gray/RGB
	std::uint16_t key[3] = {0, 0, 0};
};

void unfilterRow(int filter, unsigned char* cur, const unsigned char* prev, std::size_t n, int bpp)
{
	switch (filter)
	{
	case 1:
		for (std::size_t i = (std::size_t)bpp; i < n; ++i)
			cur[i] = (unsigned char)(cur[i] + cur[i - bpp]);
		break;
	case 2:
		for (std::size_t i = 0; i < n; ++i)
			cur[i] = (unsigned char)(cur[i] + prev[i]);
		break;
	case 3:
		for (std::size_t i = 0; i < n; ++i)
		{
			const int left = i >= (std::size_t)bpp ? cur[i - bpp] : 0;
			cur[i] = (unsigned char)(cur[i] + ((left + prev[i]) >> 1));
		}
		break;
	case 4:
		for (std::size_t i = 0; i < n; ++i)
		{
			const int left = i >= (std::size_t)bpp ? cur[i - bpp] : 0;
			const int upLeft = i >= (std::size_t)bpp ? prev[i - bpp] : 0;
			cur[i] = (unsigned char)(cur[i] + paeth(left, prev[i], upLeft));
		}
		break;
	default:
		break;
	}
}

// One sample of `depth` bits at index `i` of a packed row, widened to 16 bits
// only for depth 16 (colour-key comparison needs the exact value).
unsigned sampleAt(const unsigned char* row, int i, int depth)
{
	if (depth == 8)
		return row[i];
	if (depth == 16)
		return (unsigned)row[i * 2] << 8 | row[i * 2 + 1];
	const int bit = i * depth;
	return (row[bit >> 3] >> (8 - depth - (bit & 7))) & ((1u << depth) - 1u);
}

unsigned char to8(unsigned v, int depth)
{
	switch (depth)
	{
	case 1: return v ? 255 : 0;
	case 2: return (unsigned char)(v * 85);
	case 4: return (unsigned char)(v * 17);
	case 16: return (unsigned char)(v >> 8);
	default: return (unsigned char)v;
	}
}

void expandRow(const Header& h, const Palette& pal, const unsigned char* row, unsigned char* out)
{
	const int d = h.bitDepth;
	for (int x = 0; x < h.width; ++x, out += 4)
	{
		switch (h.colorType)
		{
		case 0: // gray
		{
			const unsigned v = sampleAt(row, x, d);
			out[0] = out[1] = out[2] = to8(v, d);
			out[3] = (pal.hasKey && v == pal.key[0]) ? 0 : 255;
			break;
		}
		case 2: // RGB
		{
			const unsigned r = sampleAt(row, x * 3, d), g = sampleAt(row, x * 3 + 1, d), b = sampleAt(row, x * 3 + 2, d);
			out[0] = to8(r, d);
			out[1] = to8(g, d);
			out[2] = to8(b, d);
			out[3] = (pal.hasKey && r == pal.key[0] && g == pal.key[1] && b == pal.key[2]) ? 0 : 255;
			break;
		}
		case 3: // palette
		{
			const unsigned v = sampleAt(row, x, d);
			if ((int)v < pal.count)
			{
				out[0] = pal.rgb[v * 3];
				out[1] = pal.rgb[v * 3 + 1];
				out[2] = pal.rgb[v * 3 + 2];
				out[3] = pal.alpha[v];
			}
			else
			{
				out[0] = out[1] = out[2] = 0;
				out[3] = 255;
			}
			break;
		}
		case 4: // gray + alpha
			out[0] = out[1] = out[2] = to8(sampleAt(row, x * 2, d), d);
			out[3] = to8(sampleAt(row, x * 2 + 1, d), d);
			break;
		default: // 6: RGBA
			out[0] = to8(sampleAt(row, x * 4, d), d);
			out[1] = to8(sampleAt(row, x * 4 + 1, d), d);
			out[2] = to8(sampleAt(row, x * 4 + 2, d), d);
			out[3] = to8(sampleAt(row, x * 4 + 3, d), d);
			break;
		}
	}
}

struct Buffers
{
	unsigned char* cur = nullptr;
	unsigned char* prev = nullptr;
	z_stream z;
	bool zReady = false;
	~Buffers()
	{
		if (zReady)
			inflateEnd(&z);
		std::free(cur);
		std::free(prev);
	}
};

} // namespace

bool decodePngRows(std::istream& in, PngRowSink& sink, const char** error)
{
	const char* dummy = nullptr;
	const char*& err = error ? *error : dummy;

	static const unsigned char kSignature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
	unsigned char head[8];
	if (!readExact(in, head, 8) || std::memcmp(head, kSignature, 8) != 0)
	{
		err = "not a PNG";
		return false;
	}

	Header h;
	Palette pal;
	std::memset(pal.alpha, 255, sizeof(pal.alpha));
	Buffers b;
	std::size_t rowFill = 0; // bytes of the current filtered row (incl. filter byte) received
	int y = 0;
	bool sawHeader = false;

	for (;;)
	{
		if (!readExact(in, head, 8))
		{
			err = "truncated PNG";
			return false;
		}
		std::uint32_t length = be32(head);
		const unsigned char* type = head + 4;

		if (std::memcmp(type, "IHDR", 4) == 0)
		{
			unsigned char ihdr[13];
			if (length != 13 || !readExact(in, ihdr, 13))
			{
				err = "bad IHDR";
				return false;
			}
			h.width = (int)be32(ihdr);
			h.height = (int)be32(ihdr + 4);
			h.bitDepth = ihdr[8];
			h.colorType = ihdr[9];
			if (ihdr[12] != 0)
			{
				err = "interlaced PNG not supported";
				return false;
			}
			switch (h.colorType)
			{
			case 0: h.channels = 1; break;
			case 2: h.channels = 3; break;
			case 3: h.channels = 1; break;
			case 4: h.channels = 2; break;
			case 6: h.channels = 4; break;
			default: err = "bad colour type"; return false;
			}
			const bool depthOk = h.bitDepth == 8 || h.bitDepth == 16 ||
				((h.colorType == 0 || h.colorType == 3) && (h.bitDepth == 1 || h.bitDepth == 2 || h.bitDepth == 4));
			if (!depthOk || (h.colorType == 3 && h.bitDepth == 16))
			{
				err = "bad bit depth";
				return false;
			}
			if (h.width <= 0 || h.height <= 0 || h.width > 4096 || h.height > 4096)
			{
				err = "bad dimensions";
				return false;
			}
			const int bitsPerPixel = h.channels * h.bitDepth;
			h.bytesPerPixel = bitsPerPixel >= 8 ? bitsPerPixel / 8 : 1;
			h.rowBytes = ((std::size_t)h.width * (std::size_t)bitsPerPixel + 7) / 8;

			b.cur = static_cast<unsigned char*>(std::malloc(h.rowBytes + 1));
			b.prev = static_cast<unsigned char*>(std::calloc(h.rowBytes + 1, 1));
			if (!b.cur || !b.prev || !sink.begin(h.width, h.height))
			{
				err = "outofmem";
				return false;
			}
			std::memset(&b.z, 0, sizeof(b.z));
			if (inflateInit(&b.z) != Z_OK)
			{
				err = "outofmem";
				return false;
			}
			b.zReady = true;
			b.z.next_out = b.cur;
			b.z.avail_out = (uInt)(h.rowBytes + 1);
			sawHeader = true;
		}
		else if (!sawHeader)
		{
			err = "missing IHDR";
			return false;
		}
		else if (std::memcmp(type, "PLTE", 4) == 0)
		{
			if (length > 768 || length % 3 != 0 || !readExact(in, pal.rgb, length))
			{
				err = "bad PLTE";
				return false;
			}
			pal.count = (int)(length / 3);
		}
		else if (std::memcmp(type, "tRNS", 4) == 0)
		{
			unsigned char trns[256];
			if (length > 256 || !readExact(in, trns, length))
			{
				err = "bad tRNS";
				return false;
			}
			if (h.colorType == 3)
				std::memcpy(pal.alpha, trns, length);
			else if (h.colorType == 0 && length >= 2)
			{
				pal.hasKey = true;
				pal.key[0] = (std::uint16_t)(trns[0] << 8 | trns[1]);
			}
			else if (h.colorType == 2 && length >= 6)
			{
				pal.hasKey = true;
				for (int i = 0; i < 3; ++i)
					pal.key[i] = (std::uint16_t)(trns[i * 2] << 8 | trns[i * 2 + 1]);
			}
		}
		else if (std::memcmp(type, "IDAT", 4) == 0)
		{
			unsigned char inbuf[512];
			while (length > 0)
			{
				const std::uint32_t step = length < sizeof(inbuf) ? length : (std::uint32_t)sizeof(inbuf);
				if (!readExact(in, inbuf, step))
				{
					err = "truncated IDAT";
					return false;
				}
				length -= step;
				b.z.next_in = inbuf;
				b.z.avail_in = step;
				while (b.z.avail_in > 0 && y < h.height)
				{
					const int rc = inflate(&b.z, Z_NO_FLUSH);
					if (rc != Z_OK && rc != Z_STREAM_END && rc != Z_BUF_ERROR)
					{
						err = rc == Z_MEM_ERROR ? "outofmem" : "zlib corrupt";
						return false;
					}
					rowFill = (h.rowBytes + 1) - b.z.avail_out;
					if (b.z.avail_out == 0)
					{
						unfilterRow(b.cur[0], b.cur + 1, b.prev + 1, h.rowBytes, h.bytesPerPixel);
						expandRow(h, pal, b.cur + 1, sink.rowTarget(y));
						sink.rowDone(y);
						unsigned char* t = b.prev;
						b.prev = b.cur;
						b.cur = t;
						++y;
						b.z.next_out = b.cur;
						b.z.avail_out = (uInt)(h.rowBytes + 1);
					}
					else if (rc == Z_STREAM_END || rc == Z_BUF_ERROR)
						break;
				}
			}
		}
		else if (std::memcmp(type, "IEND", 4) == 0)
		{
			break;
		}
		else if (!skipBytes(in, length))
		{
			err = "truncated chunk";
			return false;
		}

		if (!skipBytes(in, 4)) // CRC, not verified
		{
			// A missing final CRC after complete image data is harmless.
			if (y == h.height && sawHeader)
				break;
			err = "truncated PNG";
			return false;
		}
		if (y == h.height && sawHeader)
			break;
	}

	(void)rowFill;
	if (!sawHeader || y != h.height)
	{
		err = "incomplete image data";
		return false;
	}

	return true;
}

namespace
{
struct WholeImageSink : PngRowSink
{
	int width = 0, height = 0;
	std::unique_ptr<unsigned char[]> pixels;
	bool begin(int w, int h) override
	{
		width = w;
		height = h;
		pixels.reset(new (std::nothrow) unsigned char[(std::size_t)w * (std::size_t)h * 4u]);
		return pixels != nullptr;
	}
	unsigned char* rowTarget(int y) override { return pixels.get() + (std::size_t)y * (std::size_t)width * 4u; }
};
}

bool decodePngStreaming(std::istream& in, int& width, int& height,
                        std::unique_ptr<unsigned char[]>& rgba, const char** error)
{
	WholeImageSink sink;
	if (!decodePngRows(in, sink, error))
		return false;
	width = sink.width;
	height = sink.height;
	rgba = std::move(sink.pixels);
	return true;
}
