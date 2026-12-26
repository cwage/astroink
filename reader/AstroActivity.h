#pragma once

#include <Monitor.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <array>
#include <atomic>

#include "activities/Activity.h"

// AstroInk as one screen of CrossPoint on the X4 Pro. It polls the camera
// while it is open and leaves the reader untouched once it closes.
class AstroActivity final : public Activity {
 public:
  AstroActivity(GfxRenderer& renderer, MappedInputManager& input) : Activity("AstroInk", renderer, input) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  // An error notice may sleep like any other screen. A live picture may not.
  bool preventAutoSleep() override { return !fatal_ && !leaving_; }
  bool handleHomeGesture() override;

 private:
  enum class Page : uint8_t { Notice, Picture, Settings };
  enum class Job : uint8_t { Idle, Running, Finished };
  using Planes = std::array<uint8_t*, 2>;  // low, high
  struct View {
    Page page = Page::Notice;
    bool flipped = false;
    int battery = -1;
    astro::Settings menu{};
    const char* title = "";
    const char* hint = "";
    char detail[sizeof(astro::Settings::url)]{};
  };

  // The loop task owns everything from here to the next comment.
  View ui_;
  astro::Settings cfg_{};
  astro::State state_{};
  GfxRenderer::Orientation previous_ = GfxRenderer::Portrait;
  bool dirty_ = true, fatal_ = false, leaving_ = false, joining_ = false, ready_ = false;
  uint32_t joinStarted_ = 0, nextPoll_ = 0, touched_ = 0, lastBack_ = 0, generation_ = 0;
  // The charge written on the picture now showing, and when it was last compared.
  int drawnBattery_ = -1;
  uint32_t batteryChecked_ = 0;

  // Changed only with the render lock held.
  View paint_;
  Planes shown_{};
  bool shownGray_ = false;

  // Written by the loop task while the worker is idle, then by the worker
  // until it reports Finished.
  Planes target_{};
  astro::Settings jobCfg_{};
  astro::State jobState_{};
  astro::Result result_{astro::Status::Network};
  bool jobGray_ = false;
  int jobBattery_ = -1;
  uint32_t jobStarted_ = 0, jobGeneration_ = 0;

  std::atomic<Job> job_{Job::Idle};
  std::atomic_bool stop_{false};
  TaskHandle_t worker_ = nullptr;
  SemaphoreHandle_t finished_ = nullptr;
  void* memory_ = nullptr;

  static void task(void* self);
  void work();
  bool loadSettings();
  bool startLastNetwork();
  void chooseNetwork();
  void face(bool rotate);
  void notice(const char* title, const char* detail, const char* hint);
  void fail(const char* title, const char* detail);
  void join(uint32_t now);
  void collect(uint32_t now);
  void schedule(uint32_t now);
  void refreshBattery(uint32_t now);
  void tap(int x, int y, uint32_t now);
  void apply(uint32_t now);
  void closeMenu(uint32_t now);
  void back(uint32_t now);
  void leave();
  void publish();
};
