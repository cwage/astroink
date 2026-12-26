#pragma once
#include "Astro.h"

namespace astro {

class Transport {
 public:
  virtual ~Transport() = default;
  // Each open replaces the previous response, even on failure.
  virtual bool open(const char* url, Stream& stream) = 0;
  virtual void close() = 0;
};

// Only session and frame identifiers survive deep sleep. Credentials and
// images never need to be copied to the RTC, flash or SD card.
struct State {
  uint32_t magic;
  uint32_t config;
  uint32_t interval;
  uint32_t key;
  uint8_t view;
  bool hasImage;
  bool paused;
  bool hasNotice;
};

void resume(State& state, Settings& cfg, bool fromSleep);
void remember(State& state, const Settings& cfg);

enum class Status { New, Unchanged, NoFrame, Network, Stats, Image, Changed };
struct Result {
  Status status;
  uint32_t key = 0;
  uint32_t number = 0;
  Decode image = Decode::Ok;
};

// battery is the reader's charge in percent for the picture, or negative for none.
Result poll(Transport& network, const Settings& cfg, const State& state, Screen& screen, int battery = -1);
const char* describe(const Result& result);
}  // namespace astro
