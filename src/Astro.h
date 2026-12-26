#pragma once
#include <cstddef>
#include <cstdint>

// One build draws for one panel. The X4 Pro is held sideways and has touch.
#if defined(ASTRO_X4PRO)
#define ASTRO_DEVICE "X4 PRO"
#define ASTRO_WIDTH 800
#define ASTRO_HEIGHT 480
#else
#define ASTRO_DEVICE "X3"
#define ASTRO_WIDTH 792
#define ASTRO_HEIGHT 528
#endif

namespace astro {
constexpr int Width = ASTRO_WIDTH, Height = ASTRO_HEIGHT, Stride = Width / 8;
constexpr size_t PlaneBytes = Stride * Height;
constexpr size_t MaxJson = 4096, MaxPng = 4096 * 1024;
constexpr uint32_t MinSeconds = 10, MaxSeconds = 86400;
enum class View : uint8_t { Stats, Photo, Negative };

struct Settings {
  char url[160] = {};
  uint32_t seconds = 30;
  View view = View::Stats;
  bool rotate = false;
  bool directPng() const;
};
struct Frame {
  uint32_t number = 0;
  uint64_t milliseconds = 0;
  char name[100] = {};
  char target[36] = {};
  char capture[9] = {};
  char time[12] = {};
  char filter[14] = {};
  int stars = -1;
  int sky = -1;
  float seconds = -1;
  float fwhm = -1;
  float elongation = -1;
  float temperature = -999;
  uint32_t key() const;
};

enum class StatResult { Invalid, Empty, Frame };
StatResult readStats(const char* body, size_t size, Frame& frame);
bool readSettings(const char* body, size_t size, Settings& settings);
bool setUrl(Settings& settings, const char* url);
const char* viewName(View view);
uint32_t nextInterval(uint32_t seconds, bool longer);
uint32_t untilNextPoll(uint32_t seconds, uint32_t elapsedMs);
uint32_t crc(const void* data, size_t bytes, uint32_t seed = 0);

struct Screen {
  uint8_t* low;
  uint8_t* high;
  bool rotate = false;

  void clear(uint8_t level);
  void pixel(int x, int y, uint8_t level) {
    if (unsigned(x) >= Width || unsigned(y) >= Height) return;
    if (rotate) {
      x = Width - 1 - x;
      y = Height - 1 - y;
    }
    const size_t pos = y * Stride + x / 8;
    const uint8_t bit = 0x80 >> (x % 8);
    if (low) low[pos] = (low[pos] & ~bit) | ((level & 1) ? bit : 0);
    high[pos] = (high[pos] & ~bit) | ((level & 2) ? bit : 0);
  }
};
struct Box {
  int x, y, w, h;
};
Box photoBox(int width, int height, View view);
void caption(Screen& screen, const Frame& frame);
// The reader's own charge in percent, or negative when it cannot say. Drawn
// over a finished picture, and again later when only the charge has changed.
void battery(Screen& screen, View view, int percent);
void notice(Screen& screen, const char* title, const char* detail, const char* hint);
void menu(Screen& screen, const Settings& config, bool paused);

// Settings for a touch panel. Taps use the same unrotated coordinates as pixel().
enum class Touch : uint8_t { None, Shorter, Longer, PreviousView, NextView, Flip, Leave, Apply };
void touchMenu(Screen& screen, const Settings& config, int battery = -1);
Touch touchAt(int x, int y);

using Read = bool (*)(void* context, uint8_t* data, size_t bytes);
struct Stream {
  void* context;
  Read read;
  size_t length;
};
enum class Decode { Ok, ReadFailure, Format, BadData, Checksum };
const char* decodeName(Decode result);
// Uses one fixed workspace. Only publish the framebuffer after Decode::Ok.
Decode decode(Stream stream, Screen& screen, View view, uint32_t& fileKey);
size_t workspaceBytes();
#if defined(ASTRO_HEAP_WORKSPACE)
// The host lends workspaceBytes() of memory aligned for any type, or null to
// take it back. decode() reports a read failure while there is none.
void useWorkspace(void* storage);
#endif
}  // namespace astro
