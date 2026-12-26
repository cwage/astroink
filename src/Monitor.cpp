#include "Monitor.h"
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

namespace astro {
namespace {
constexpr uint32_t Version = 0x41535403;
constexpr size_t PathLength = sizeof(Settings::url) + 40;

Status metadata(Transport& network, const Settings& cfg, Frame& frame) {
  char path[PathLength];
  snprintf(path, sizeof(path), "%s/stats", cfg.url);
  Stream in{};
  if (!network.open(path, in)) return Status::Network;
  if (!in.length || in.length > MaxJson) return Status::Stats;
#if defined(ASTRO_HEAP_WORKSPACE)
  // A host with other work to do gets this memory back between checks.
  const std::unique_ptr<char[]> storage(new (std::nothrow) char[MaxJson]);
  char* const text = storage.get();
  if (!text) return Status::Network;
#else
  static char text[MaxJson];
#endif
  if (!in.read(in.context, reinterpret_cast<uint8_t*>(text), in.length)) return Status::Network;
  network.close();
  switch (readStats(text, in.length, frame)) {
    case StatResult::Invalid:
      return Status::Stats;
    case StatResult::Empty:
      return Status::NoFrame;
    case StatResult::Frame:
      return Status::New;
  }
  return Status::Stats;
}

Result fetch(Transport& network, const Settings& cfg, const State& state, Screen& screen, int charge) {
  const bool png = cfg.directPng();
  Frame frame;
  if (!png) {
    auto status = metadata(network, cfg, frame);
    if (status != Status::New) return {status};
    if (state.hasImage && frame.key() == state.key) return {Status::Unchanged, state.key, frame.number};
  }
  // latest.png is a moving target. The query parameter on the web page
  // busts caches but does not pin the frame. Recheck before showing a label.
  for (int attempt = 0; attempt < 2; ++attempt) {
    char path[PathLength];
    if (png)
      snprintf(path, sizeof(path), "%s", cfg.url);
    else
      snprintf(path, sizeof(path), "%s/latest.png?%lu", cfg.url, static_cast<unsigned long>(frame.number));
    Stream in{};
    if (!network.open(path, in)) return {Status::Network};
    uint32_t digest = 0;
    const View view = png && cfg.view == View::Stats ? View::Photo : cfg.view;
    const auto result = decode(in, screen, view, digest);
    network.close();
    if (result != Decode::Ok) return {Status::Image, 0, frame.number, result};
    if (png) {
      if (state.hasImage && digest == state.key) return {Status::Unchanged, digest, 0};
      battery(screen, view, charge);
      return {Status::New, digest, 0};
    }
    Frame check;
    const auto status = metadata(network, cfg, check);
    if (status != Status::New) return {status};
    if (check.key() != frame.key()) {
      frame = check;
      continue;
    }
    if (view == View::Stats) caption(screen, frame);
    battery(screen, view, charge);
    return {Status::New, frame.key(), frame.number};
  }
  return {Status::Changed};
}
}  // namespace

void resume(State& state, Settings& cfg, bool fromSleep) {
  const uint8_t flags[] = {uint8_t(cfg.view), uint8_t(cfg.rotate)};
  auto fingerprint = crc(flags, sizeof(flags), crc(cfg.url, strlen(cfg.url)));
  fingerprint = crc(&cfg.seconds, sizeof(cfg.seconds), fingerprint);
  if (!fromSleep || state.magic != Version || state.config != fingerprint || state.interval < MinSeconds ||
      state.interval > MaxSeconds || state.view > uint8_t(View::Negative)) {
    state = {};
    state.magic = Version;
    state.config = fingerprint;
    remember(state, cfg);
  }
  cfg.view = View(state.view);
  cfg.seconds = state.interval;
}

void remember(State& state, const Settings& cfg) {
  state.view = uint8_t(cfg.view);
  state.interval = cfg.seconds;
}

Result poll(Transport& network, const Settings& cfg, const State& state, Screen& screen, int battery) {
  const Result r = fetch(network, cfg, state, screen, battery);
  network.close();
  return r;
}

const char* describe(const Result& result) {
  switch (result.status) {
    case Status::New:
      return "New image";
    case Status::Unchanged:
      return "Same frame";
    case Status::NoFrame:
      return "Waiting for the first exposure";
    case Status::Network:
      return "No answer from the camera";
    case Status::Stats:
      return "Unexpected camera metadata";
    case Status::Image:
      return decodeName(result.image);
    case Status::Changed:
      return "Capture changed during the download";
  }
  return "Unknown camera reply";
}
}  // namespace astro
