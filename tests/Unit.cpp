#include "Monitor.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

using namespace astro;
namespace {
bool config(Settings& cfg, const char* text) {
  return readSettings(text, strlen(text), cfg);
}
StatResult parse(Frame& f, const char* text) {
  return readStats(text, strlen(text), f);
}

void settings() {
  Settings cfg;
  assert(!cfg.url[0] && cfg.seconds == 30 && cfg.view == View::Stats && !cfg.directPng());
  assert(config(
      cfg,
      R"({"url":"http://telescope.lan:8083/path///","interval_seconds":45,"view":"negative","rotate":true})"));
  assert(!strcmp(cfg.url, "http://telescope.lan:8083/path") && cfg.view == View::Negative &&
         cfg.seconds == 45 && cfg.rotate);
  for (auto url : {"", "http://", "http:///", "https://camera", "http://a:b", "http://a:65536", "http://a:0",
                   "http://a:123x", "http://a/path?x", "http://a/#token", "http://a@b/", "http://a\nGET /x",
                   "http://a/ bad"}) {
    assert(!setUrl(cfg, url));
    assert(!strcmp(cfg.url, "http://telescope.lan:8083/path"));
  }
  for (auto text : {"", "null", "[]", "{", R"({"url":42})", R"({"url":"http://a\u0000b"})",
                    R"({"seconds":30})", R"({"interval_seconds":9})", R"({"interval_seconds":86401})",
                    R"({"view":"other"})", R"({"rotate":1})", R"({"interval_seconds":30.4})"}) {
    assert(!config(cfg, text));
    assert(cfg.seconds == 45);
  }
  assert(!setUrl(cfg, ("http://camera/" + std::string(160, 'z')).c_str()));
  assert(setUrl(cfg, "http://camera.example:9091/view.png") && cfg.directPng());
  assert(config(cfg, R"({"interval_seconds":10})"));
  assert(!cfg.url[0]);
  assert(config(cfg, R"({"interval_seconds":86400})"));
}

void frames() {
  Frame frame;
  assert(parse(frame, "{}") == StatResult::Invalid);
  assert(parse(frame, R"({"n":0})") == StatResult::Empty);
  assert(parse(frame, R"({"n":-1})") == StatResult::Invalid);
  assert(
      parse(
          frame,
          R"({"n":3,"name":"ngc7000_SII_60s_123.fits","taken":"18:55:33","mtime":1797729788.8417,"filter":"SII","temperature":-10,"fwhm":2.37,"exposure":60,"stars":123,"elongation":1.3})") ==
      StatResult::Frame);
  assert(!strcmp(frame.target, "NGC 7000") && !strcmp(frame.time, "18:55:33") && frame.seconds == 60);
  assert(frame.milliseconds == 1797729788842ULL && frame.stars == 123 && frame.temperature == -10);
  assert(!strcmp(frame.capture, "123"));
  const auto previous = frame.key();
  frame.milliseconds += 1;
  assert(previous != frame.key());
  assert(parse(frame, R"({"n":4,"name":"m42_12.fits","stars":null,"fwhm":null})") == StatResult::Frame);
  assert(!strcmp(frame.capture, "12"));
  assert(!strcmp(frame.target, "M 42") && frame.stars < 0 && frame.fwhm < 0 && !frame.time[0]);
  assert(parse(frame, R"({"n":5,"name":"unusual\u001bproject_01.fits"})") == StatResult::Frame);
  assert(!strcmp(frame.target, "UNUSUAL?PROJECT"));
  assert(parse(frame, R"({"n":92,"name":"ngc7000_SII_60s_040.fits"})") == StatResult::Frame);
  assert(!strcmp(frame.capture, "040") && frame.number == 92);
  assert(parse(frame, R"({"n":93,"name":"test_unknown.fits"})") == StatResult::Frame);
  assert(!*frame.capture);
  assert(parse(frame, R"({"n":94,"name":"ngc_7000/ngc7000_Ha_60s_077.fits"})") == StatResult::Frame);
  assert(!strcmp(frame.target, "NGC 7000") && !strcmp(frame.capture, "077"));
  assert(parse(frame, R"({"n":95,"name":"night_2/"})") == StatResult::Frame);
  assert(!strcmp(frame.target, "LIVE VIEW") && !*frame.capture);
}

void timing() {
  assert(nextInterval(10, false) == 10);
  assert(nextInterval(45, false) == 30);
  assert(nextInterval(45, true) == 60);
  assert(nextInterval(86400, true) == 86400);
  assert(untilNextPoll(0, 0) == 0);
  assert(untilNextPoll(0, 12345) == 0);
  for (uint32_t period : {10U, 30U, 60U, 86400U}) {
    for (const uint32_t elapsed : {0U, period * 1000 - 1, period * 1000, period * 2000 + 1, UINT32_MAX}) {
      // A timer overrun or clock wrap must never enter the power-off path.
      const auto delay = untilNextPoll(period, elapsed);
      assert(delay >= 1000 && delay < period * 1000 + 1000);
      assert((uint64_t(elapsed) + delay) % (period * 1000) == 0);
    }
  }
  assert(untilNextPoll(30, 0) == 30000);
  assert(untilNextPoll(30, 7123) == 22877);
  assert(untilNextPoll(30, 29800) == 30200);
  assert(untilNextPoll(30, 31234) == 28766);
  assert(untilNextPoll(86400, 5000) == 86395000);

  State state{};
  Settings first{};
  resume(state, first, false);
  first.seconds = 120;
  first.view = View::Photo;
  remember(state, first);
  state.hasImage = true;
  state.key = 123;
  Settings next{};
  resume(state, next, true);
  assert(next.seconds == 120 && next.view == View::Photo && state.hasImage && state.key == 123);
  Settings other{};
  assert(setUrl(other, "http://new-camera"));
  resume(state, other, true);
  assert(other.seconds == 30 && other.view == View::Stats && !state.hasImage);
  state.hasImage = true;
  resume(state, other, false);
  assert(!state.hasImage);
}

// Every control answers to its own outline and to nothing a finger width away.
void touch(Screen& s) {
  constexpr Touch all[] = {Touch::Shorter, Touch::Longer, Touch::PreviousView, Touch::NextView,
                           Touch::Leave,   Touch::Flip,   Touch::Apply};
  s.rotate = false;
  touchMenu(s, Settings{});
  int found[8]{};
  int left[8], right[8], top[8], bottom[8];
  for (int i = 0; i < 8; ++i) left[i] = top[i] = 1 << 20, right[i] = bottom[i] = -1;
  for (int y = -20; y < Height + 20; ++y) {
    for (int x = -20; x < Width + 20; ++x) {
      const int id = int(touchAt(x, y));
      assert(id >= 0 && id < 8);
      ++found[id];
      left[id] = std::min(left[id], x), right[id] = std::max(right[id], x);
      top[id] = std::min(top[id], y), bottom[id] = std::max(bottom[id], y);
    }
  }
  for (const Touch id : all) {
    const int i = int(id);
    // One solid rectangle each, inside the panel and at least a fingertip in size.
    assert(found[i] == (right[i] - left[i] + 1) * (bottom[i] - top[i] + 1));
    assert(left[i] >= 0 && top[i] >= 0 && right[i] < Width && bottom[i] < Height);
    assert(right[i] - left[i] >= 90 && bottom[i] - top[i] >= 72);
    // The outline is drawn in ink where the middle of the target says it is.
    const int x = (left[i] + right[i]) / 2;
    bool ink = false;
    for (int y = top[i]; y <= bottom[i]; ++y) {
      const size_t pos = size_t(y) * Stride + x / 8;
      if (!(s.high[pos] & (0x80 >> (x % 8)))) ink = true;
    }
    assert(ink);
  }
  // The address line between the rows and the buttons is not a control.
  assert(touchAt(Width / 2, Height - 130) == Touch::None && touchAt(10, 10) == Touch::None);
  s.rotate = true;
}

void screen() {
  const auto box = photoBox(1164, 880, View::Stats);
  const auto full = photoBox(1164, 880, View::Photo);
#if defined(ASTRO_X4PRO)
  assert(Width == 800 && Height == 480);
  assert(box.x == 0 && box.y == 0 && box.w == 576 && box.h == 435);
  assert(full.w == 635 && full.h == 480 && full.x == 82 && full.y == 0);
#else
  assert(Width == 792 && Height == 528);
  assert(box.x == 0 && box.y == 0 && box.w == 624 && box.h == 472);
  assert(full.w == 698 && full.h == 528 && full.x == 47 && full.y == 0);
#endif
  std::array<uint8_t, PlaneBytes> hi{}, lo{};
  Screen s{lo.data(), hi.data()};
  s.pixel(0, 0, 1);
  s.pixel(1, 0, 2);
  s.pixel(2, 0, 3);
  s.pixel(Width, 0, 3);
  s.pixel(-1, 0, 3);
  assert(lo[0] == 0xa0 && hi[0] == 0x60);
  s.rotate = true;
  s.pixel(0, 0, 3);
  assert(lo.back() == 1 && hi.back() == 1);
  menu(s, Settings{}, false);
  notice(s, "Title", "Details", "Hint");
  touch(s);
  s.low = nullptr;
  s.clear(3);
  s.pixel(0, 0, 0);
  assert(hi.back() == 254);
  assert(workspaceBytes() < 66 * 1024);
}
}  // namespace
// The battery readout stays inside its own corner or row on every view.
void charge() {
  struct Area {
    int x, y;
  };
  for (const View view : {View::Stats, View::Photo, View::Negative}) {
    // Where the readout may draw. The X3's details view has no row for it.
#if defined(ASTRO_X4PRO)
    const Area area = view == View::Stats ? Area{576, 408} : Area{Width - 64, Height - 30};
    const bool shown = true;
#else
    const Area area{Width - 64, Height - 30};
    const bool shown = view != View::Stats;
#endif
    std::array<uint8_t, PlaneBytes> lo, hi, lo2, hi2;
    const auto draw = [&](std::array<uint8_t, PlaneBytes>& low, std::array<uint8_t, PlaneBytes>& high,
                          int percent, bool tones) {
      low.fill(0x5a);
      high.fill(0xa5);
      Screen s{tones ? low.data() : nullptr, high.data()};
      battery(s, view, percent);
    };
    for (const bool tones : {true, false}) {
      draw(lo, hi, 87, tones);
      bool changed = false;
      for (int y = 0; y < Height; ++y) {
        for (int x = 0; x < Width; ++x) {
          const size_t pos = size_t(y) * Stride + x / 8;
          const uint8_t bit = 0x80 >> (x % 8);
          const bool same = (hi[pos] & bit) == (0xa5 & bit) && (lo[pos] & bit) == (0x5a & bit);
          if (!same) {
            assert(shown && x >= area.x && y >= area.y);
            changed = true;
          }
        }
      }
      assert(changed == shown);
      if (!tones) assert(lo[0] == 0x5a && lo.back() == 0x5a);
      // A different level draws different digits. Anything past full reads as full.
      draw(lo2, hi2, 12, tones);
      assert((hi2 != hi) == shown);
      draw(lo, hi, 100, tones);
      draw(lo2, hi2, 250, tones);
      assert(hi2 == hi && lo2 == lo);
      // No reading leaves a picture alone. The details row shows a dash instead.
      draw(lo, hi, -1, tones);
      lo2.fill(0x5a);
      hi2.fill(0xa5);
#if defined(ASTRO_X4PRO)
      assert((hi == hi2) == (view != View::Stats));
#else
      assert(hi == hi2 && lo == lo2);
#endif
    }
  }
}

int main() {
  settings();
  frames();
  timing();
  screen();
  charge();
  puts("Settings, metadata, RTC wake state, timer and display geometry passed");
}
