#include "Astro.h"

#include <MinizConfig.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace astro {
namespace {
constexpr unsigned MaxSide = 2048;
constexpr unsigned MaxRow = MaxSide * 3;
constexpr size_t Block = 2048;

uint32_t be32(const uint8_t* p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

uint8_t paeth(int a, int b, int c) {
  const int da = abs(b - c), db = abs(a - c), dc = abs(a + b - 2 * c);
  return uint8_t(da <= db && da <= dc ? a : db <= dc ? b : c);
}

// All transient storage is fixed. No source-sized bitmap or compressed file.
struct Workspace {
  tinfl_decompressor inflater;
  uint8_t history[TINFL_LZ_DICT_SIZE];
  uint8_t input[Block];
  uint8_t lines[2][MaxRow + 1];
  uint32_t sum[Width];
  uint8_t peak[Width];
  int16_t error[2][Width + 2];
};
#if defined(ASTRO_HEAP_WORKSPACE)
Workspace* lent = nullptr;
#define work (*lent)
#else
Workspace work;
#endif

class Decoder {
  Stream source;
  Screen& screen;
  View view;
  Box box{};
  unsigned width = 0, height = 0, channels = 0;
  size_t rowBytes = 0, rowFill = 0, head = 0;
  uint32_t checksum = 0;
  unsigned y = 0;
  int outputY = 0;
  bool finished = false;

  bool take(uint8_t* dest, size_t n) {
    if (n > source.length || !source.read(source.context, dest, n)) return false;
    checksum = crc(dest, n, checksum);
    source.length -= n;
    return true;
  }

  bool start(const uint8_t* bytes) {
    width = be32(bytes);
    height = be32(bytes + 4);
    if (!width || !height || width > MaxSide || height > MaxSide || bytes[8] != 8 ||
        (bytes[9] != 0 && bytes[9] != 2) || bytes[10] || bytes[11] || bytes[12])
      return false;
    channels = bytes[9] == 0 ? 1 : 3;
    rowBytes = 1 + channels * width;
    box = photoBox(int(width), int(height), view);
    memset(work.lines[1], 0, rowBytes);
    memset(work.sum, 0, sizeof(work.sum));
    memset(work.peak, 0, sizeof(work.peak));
    memset(work.error, 0, sizeof(work.error));
    tinfl_init(&work.inflater);
    screen.clear(view == View::Negative ? 3 : 0);
    return true;
  }

  void dither() {
    auto* error = work.error[outputY & 1] + 1;
    auto* next = work.error[(outputY + 1) & 1] + 1;
    memset(next - 1, 0, sizeof(work.error[0]));
    const int step = outputY & 1 ? -1 : 1;
    const uint32_t area = width * height;
    for (int x = step == 1 ? 0 : box.w - 1; x >= 0 && x < box.w; x += step) {
      int light = int((work.sum[x] + area / 2) / area);
      // Keep a subpixel star's core bright without raising the noise floor.
      if (work.peak[x] > 210) light = std::max(light, int(work.peak[x]) - 46);
      light = std::clamp((light - 18) * 255 / 212, 0, 255);
      if (view == View::Negative) light = 255 - light;
      const int value = std::clamp(light + error[x] / 16, 0, 255);
      const int tone = screen.low ? (value + 42) / 85 : (value >= 128 ? 3 : 0);
      screen.pixel(box.x + x, box.y + outputY, uint8_t(tone));
      const int residual = value - tone * 85;
      error[x + step] += int16_t(7 * residual);
      next[x - step] += int16_t(3 * residual);
      next[x] += int16_t(5 * residual);
      next[x + step] += int16_t(residual);
      work.sum[x] = work.peak[x] = 0;
    }
    ++outputY;
  }

  // Integer box filtering. One destination pixel covers width*height units,
  // independent of the scale. Bound above by 2048*2048*255, even on the C3.
  bool row() {
    if (y >= height) return false;
    const auto filter = work.lines[y & 1][0];
    if (filter > 4) return false;
    auto* line = work.lines[y & 1] + 1;
    const auto* above = work.lines[(y + 1) & 1] + 1;
    if (filter) {
      for (size_t i = 0; i < rowBytes - 1; ++i) {
        const int a = i >= channels ? line[i - channels] : 0;
        const int b = above[i];
        const int c = i >= channels ? above[i - channels] : 0;
        const int add = filter == 1 ? a : filter == 2 ? b : filter == 3 ? (a + b) / 2 : paeth(a, b, c);
        line[i] = uint8_t(line[i] + add);
      }
    }
    unsigned v = y * unsigned(box.h);
    const unsigned vend = v + box.h;
    while (v < vend) {
      if (outputY >= box.h) return false;
      const unsigned nextRow = (outputY + 1) * height;
      const unsigned dy = std::min(vend, nextRow) - v;
      unsigned x = 0, right = width;
      for (unsigned sx = 0, u = 0; sx < width; ++sx) {
        const uint8_t* p = line + sx * channels;
        const uint8_t light =
            channels == 1 ? p[0] : uint8_t((54 * p[0] + 183 * p[1] + 19 * p[2] + 128) / 256);
        const unsigned end = u + box.w;
        while (u < end) {
          const unsigned dx = std::min(end, right) - u;
          work.sum[x] += dx * dy * light;
          if (dx * dy >= width * height / 5) work.peak[x] = std::max(work.peak[x], light);
          u += dx;
          if (u == right) {
            ++x;
            right += width;
          }
        }
      }
      v += dy;
      if (v == nextRow) dither();
    }
    ++y;
    return true;
  }

  bool inflate(const uint8_t* p, size_t n) {
    if (finished) return false;
    while (true) {
      size_t used = n, count = sizeof(work.history) - head;
      const auto status = tinfl_decompress(&work.inflater, p, &used, work.history, work.history + head,
                                           &count, TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_HAS_MORE_INPUT);
      if (status < 0 || used > n) return false;
      p += used;
      n -= used;
      const uint8_t* out = work.history + head;
      head = (head + count) % sizeof(work.history);
      const bool progressed = used || count;
      while (count) {
        const size_t copy = std::min(rowBytes - rowFill, count);
        memcpy(work.lines[y & 1] + rowFill, out, copy);
        rowFill += copy;
        out += copy;
        count -= copy;
        if (rowFill == rowBytes) {
          if (!row()) return false;
          rowFill = 0;
        }
      }
      if (status == TINFL_STATUS_DONE) {
        finished = true;
        return n == 0 && !rowFill && y == height && outputY == box.h;
      }
      if (status == TINFL_STATUS_NEEDS_MORE_INPUT && !n) return true;
      if (!progressed) return false;
    }
  }

 public:
  Decoder(Stream stream, Screen& output, View mode) : source(stream), screen(output), view(mode) {}
  Decode run(uint32_t& fileKey) {
    uint8_t h[8];
    if (!source.read || !screen.high || source.length > MaxPng || !take(h, 8)) return Decode::ReadFailure;
    if (memcmp(h, "\211PNG\r\n\032\n", 8)) return Decode::Format;
    bool idat = false, afterData = false;
    for (int index = 0; index < 2048; ++index) {
      if (!take(h, 8)) return Decode::ReadFailure;
      const size_t len = be32(h);
      if (len > source.length || source.length - len < 4) return Decode::ReadFailure;
      const auto* type = h + 4;
      const bool header = !memcmp(type, "IHDR", 4);
      const bool data = !memcmp(type, "IDAT", 4);
      const bool end = !memcmp(type, "IEND", 4);
      if (header != (index == 0) || (header && len != 13) || (data && afterData) ||
          (end && (len || !finished)))
        return Decode::Format;
      if (!header && !data && !end && !(type[0] & 32) && memcmp(type, "PLTE", 4)) return Decode::Format;
      if (idat && !data) afterData = true;
      if (data) idat = true;
      uint32_t check = crc(type, 4);
      for (size_t remaining = len; remaining;) {
        const size_t size = std::min(remaining, Block);
        if (!take(work.input, size)) return Decode::ReadFailure;
        check = crc(work.input, size, check);
        if (data && !inflate(work.input, size)) return Decode::BadData;
        remaining -= size;
      }
      if (!take(h, 4)) return Decode::ReadFailure;
      if (be32(h) != check) return Decode::Checksum;
      if (header && !start(work.input)) return Decode::Format;
      if (end) {
        if (source.length) return Decode::Format;
        fileKey = checksum;
        return Decode::Ok;
      }
    }
    return Decode::Format;
  }
};
}  // namespace

Decode decode(Stream stream, Screen& screen, View view, uint32_t& fileKey) {
#if defined(ASTRO_HEAP_WORKSPACE)
  if (!lent) return Decode::ReadFailure;
#endif
  return Decoder(stream, screen, view).run(fileKey);
}
#if defined(ASTRO_HEAP_WORKSPACE)
void useWorkspace(void* storage) {
  lent = static_cast<Workspace*>(storage);
}
#endif
size_t workspaceBytes() {
  return sizeof(Workspace);
}
const char* decodeName(Decode result) {
  switch (result) {
    case Decode::Ok:
      return "ok";
    case Decode::ReadFailure:
      return "Short download";
    case Decode::Format:
      return "Unsupported PNG";
    case Decode::BadData:
      return "Bad image data";
    case Decode::Checksum:
      return "Bad PNG checksum";
  }
  return "PNG error";
}
}  // namespace astro
