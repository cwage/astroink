#include "Astro.h"
#include <builtinFonts/ubuntu_10_regular.h>
#include <builtinFonts/ubuntu_10_bold.h>
#include <builtinFonts/ubuntu_12_bold.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace astro {
namespace {
constexpr int PictureWidth = 624, PictureHeight = 472;
constexpr uint8_t Ink = 0, Paper = 3;
const auto& large = ubuntu_12_bold;
const auto& small = ubuntu_10_regular;
const auto& bold = ubuntu_10_bold;

const EpdGlyph& glyph(const EpdFontData& face, unsigned char ch) {
  if (ch < 32 || ch > 126) ch = '?';
  for (unsigned i = 0; i < face.intervalCount; ++i) {
    const auto& span = face.intervals[i];
    if (ch >= span.first && ch <= span.last) return face.glyph[span.offset + ch - span.first];
  }
  return face.glyph[0];
}

enum Align { Left, Center, Right };

void rect(Screen& screen, int x, int y, int w, int h, uint8_t shade) {
  for (int row = y; row < y + h; ++row)
    for (int col = x; col < x + w; ++col) screen.pixel(col, row, shade);
}

int measure(const EpdFontData& face, const char* text) {
  int total = 0;
  for (; *text; ++text) total += fp4::toPixel(glyph(face, *text).advanceX);
  return total;
}

void label(Screen& screen, int x, int y, int width, const char* text, const EpdFontData& style = large,
           Align align = Center, uint8_t color = Ink) {
  const auto& face = measure(style, text) > width ? bold : style;
  int remaining = std::max(0, width - measure(face, text));
  int pen = x + (align == Right ? remaining : align == Center ? remaining / 2 : 0);
  const int baseline = y + (face.ascender + face.descender) / 2;
  for (; *text; ++text) {
    const auto& g = glyph(face, *text);
    if (pen + g.left + g.width > x + width) break;
    for (int i = 0; i < g.width * g.height; ++i) {
      if (face.bitmap[g.dataOffset + i / 8] & (0x80 >> (i % 8))) {
        screen.pixel(pen + g.left + i % g.width, baseline - g.top + i / g.width, color);
      }
    }
    pen += fp4::toPixel(g.advanceX);
  }
}

void duration(char* buffer, size_t n, uint32_t seconds) {
  if (seconds % 3600 == 0)
    snprintf(buffer, n, "%lu h", static_cast<unsigned long>(seconds / 3600));
  else if (seconds % 60 == 0)
    snprintf(buffer, n, "%lu min", static_cast<unsigned long>(seconds / 60));
  else
    snprintf(buffer, n, "%lu s", static_cast<unsigned long>(seconds));
}

void metric(Screen& s, int row, const char* title, const char* value) {
  const int top = row * 88;
  if (row) rect(s, PictureWidth + 18, top, Width - PictureWidth - 36, 1, Ink);
  label(s, PictureWidth + 6, top + 25, Width - PictureWidth - 12, title, small);
  label(s, PictureWidth + 6, top + 57, Width - PictureWidth - 12, value);
}
}  // namespace

void Screen::clear(uint8_t level) {
  if (low) memset(low, (level & 1) ? 255 : 0, PlaneBytes);
  memset(high, (level & 2) ? 255 : 0, PlaneBytes);
}

Box photoBox(int width, int height, View view) {
  const int w = view == View::Stats ? PictureWidth : Width;
  const int h = view == View::Stats ? PictureHeight : Height;
  if (width < 1 || height < 1) return {};
  const int outW = std::clamp((h * width + height / 2) / height, 1, w);
  const int outH = std::clamp((w * height + width / 2) / width, 1, h);
  return {(w - outW) / 2, (h - outH) / 2, outW, outH};
}

void caption(Screen& screen, const Frame& frame) {
  rect(screen, PictureWidth, 0, Width - PictureWidth, Height, Paper);
  rect(screen, 0, PictureHeight, PictureWidth, Height - PictureHeight, Paper);
  rect(screen, PictureWidth - 1, PictureHeight, 1, Height - PictureHeight, Ink);
  char buffer[52]{};
  label(screen, 16, 500, 204, frame.target, large, Left);
  if (*frame.capture) {
    snprintf(buffer, sizeof(buffer), "Frame %s", frame.capture);
    label(screen, 226, 500, 200, buffer, large);
  }
  label(screen, 430, 500, 178, frame.time, large, Right);
  if (frame.seconds > 0)
    snprintf(buffer, sizeof(buffer), "%s %g s", frame.filter, double(frame.seconds));
  else
    snprintf(buffer, sizeof(buffer), "%s", frame.filter);
  metric(screen, 0, "Exposure", *buffer ? buffer : "-");
  snprintf(buffer, sizeof(buffer), "%d", frame.stars);
  metric(screen, 1, "Stars", frame.stars >= 0 ? buffer : "-");
  snprintf(buffer, sizeof(buffer), "%.2f px", double(frame.fwhm));
  metric(screen, 2, "FWHM", frame.fwhm >= 0 ? buffer : "-");
  snprintf(buffer, sizeof(buffer), "%.2f", double(frame.elongation));
  metric(screen, 3, "Elongation", frame.elongation >= 0 ? buffer : "-");
  snprintf(buffer, sizeof(buffer), "%.1f C", double(frame.temperature));
  metric(screen, 4, "Sensor", frame.temperature > -999 ? buffer : "-");
  snprintf(buffer, sizeof(buffer), "%d", frame.sky);
  metric(screen, 5, "Sky median", frame.sky >= 0 ? buffer : "-");
}

void notice(Screen& screen, const char* title, const char* detail, const char* hint) {
  screen.clear(Paper);
  rect(screen, 32, 34, Width - 64, 54, Ink);
  label(screen, 52, 60, Width - 104, "X3   /   ASTROINK", bold, Left, Paper);
  label(screen, 32, 220, Width - 64, title);
  label(screen, 32, 275, Width - 64, detail, small);
  rect(screen, 32, 430, Width - 64, 2, Ink);
  label(screen, 32, 463, Width - 64, hint, small);
}

void menu(Screen& s, const Settings& config, bool paused) {
  s.clear(Paper);
  rect(s, 0, 0, Width, 70, Ink);
  label(s, 30, 35, Width - 60, paused ? "Paused" : "AstroInk", large, Left, Paper);
  label(s, 30, 35, Width - 60, "X3", bold, Right, Paper);
  label(s, 30, 114, Width - 60, config.url, small, Left);
  char interval[32];
  duration(interval, sizeof(interval), config.seconds);
  for (int i = 0; i < 2; ++i) {
    const int top = 156 + i * 98;
    rect(s, 30, top, Width - 60, 1, Ink);
    label(s, 30, top + 45, 156, i ? "Left / Right" : "Up / Down", small, Left);
    label(s, 225, top + 45, 240, i ? "View" : "Check every", large, Left);
    label(s, 475, top + 45, Width - 505, i ? viewName(config.view) : interval, large, Right);
  }
  rect(s, 30, 352, Width - 60, 1, Ink);
  label(s, 30, 405, Width - 60, "OK    Apply and fetch now", large, Left);
  label(s, 30, 464, Width - 60, "Back    Pause until the next Power press", small, Left);
}
}  // namespace astro
