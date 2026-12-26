#include "AstroActivity.h"

#include <AstroDefault.h>
#include <HTTPClient.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <Logging.h>
#include <WiFi.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "WifiCredentialStore.h"
#include "activities/network/WifiSelectionActivity.h"
#include "network/WifiPowerSaveGuard.h"
#include "util/TaskWatchdog.h"

namespace {
using namespace astro;
constexpr char ConfigPath[] = "/astro.json";
constexpr char TapHint[] = "Tap for settings     /     Home to leave";
constexpr char LeaveHint[] = "Home to leave";
constexpr uint32_t JoinLimitMs = 12000, MenuIdleMs = 30000, RetryMs = 2000;
// Without a new exposure the picture is repainted only for a real change in
// charge. Every repaint is a full flash of the panel.
constexpr uint32_t BatteryCheckMs = 60000;
constexpr int BatteryStep = 5;

int charge() {
  return int(powerManager.getBatteryPercentage());
}
// The margin left is logged after every check. HTTPClient and lwIP use most of it.
constexpr uint32_t WorkerStackBytes = 16 * 1024;

// Same limits as the X3 transport, plus a way to give up when the screen closes.
class Camera final : public Transport {
  WiFiClient client;
  HTTPClient http;
  const std::atomic_bool& stop;
  uint32_t start = 0;
  bool active = false;

  static bool pull(void* self, uint8_t* dest, size_t bytes) {
    auto& camera = *static_cast<Camera*>(self);
    uint32_t last = millis();
    while (bytes) {
      if (camera.stop || millis() - last >= 5000 || millis() - camera.start >= 25000) return false;
      const int available = camera.client.available();
      if (available <= 0) {
        if (!camera.client.connected()) return false;
        delay(2);
        continue;
      }
      const int n = camera.client.read(dest, std::min(bytes, size_t(available)));
      if (n <= 0) return false;
      bytes -= n;
      dest += n;
      last = millis();
    }
    return true;
  }

 public:
  explicit Camera(const std::atomic_bool& cancel) : stop(cancel) {}
  ~Camera() override { close(); }

  bool open(const char* url, astro::Stream& stream) override {
    close();
    if (stop) return false;
    start = millis();
    http.useHTTP10(true);
    http.setReuse(false);
    http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    http.setConnectTimeout(4500);
    http.setTimeout(5000);
    if (!http.begin(client, url)) return false;
    active = true;
    if (http.GET() != HTTP_CODE_OK || http.getSize() <= 0) return false;
    stream = {this, pull, size_t(http.getSize())};
    return true;
  }

  void close() override {
    if (!active) return;
    http.end();
    client.stop();
    active = false;
  }
};
}  // namespace

void AstroActivity::task(void* self) {
  static_cast<AstroActivity*>(self)->work();
}

void AstroActivity::work() {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (stop_) break;
    {
      const WifiPowerSaveGuard radio;
      Camera camera(stop_);
      Screen screen{jobGray_ ? target_[0] : nullptr, target_[1], jobCfg_.rotate};
      result_ = poll(camera, jobCfg_, jobState_, screen, jobBattery_);
    }
    job_.store(Job::Finished);
  }
  xSemaphoreGive(finished_);
  vTaskSuspend(nullptr);
}

void AstroActivity::face(bool rotate) {
  // Taps then arrive in the coordinates the picture and menu are drawn in.
  renderer.setOrientation(rotate ? GfxRenderer::LandscapeClockwise : GfxRenderer::LandscapeCounterClockwise);
}

void AstroActivity::notice(const char* title, const char* detail, const char* hint) {
  if (ui_.page == Page::Notice && ui_.title == title && ui_.hint == hint && !strcmp(ui_.detail, detail))
    return;
  ui_.page = Page::Notice;
  ui_.title = title;
  ui_.hint = hint;
  snprintf(ui_.detail, sizeof(ui_.detail), "%s", detail);
  dirty_ = true;
}

void AstroActivity::fail(const char* title, const char* detail) {
  fatal_ = true;
  notice(title, detail, LeaveHint);
}

bool AstroActivity::loadSettings() {
  std::string text;
  bool present = false, read = false;
  {
    RenderLock lock;
    present = Storage.exists(ConfigPath);
    read = present && Storage.readFileToString("AST", ConfigPath, MaxJson, text);
  }
  if (present && (!read || !readSettings(text.data(), text.size(), cfg_))) {
    fail("Check astro.json on the card", "The file is there but AstroInk cannot use it.");
    return false;
  }
  if (!cfg_.url[0] && !setUrl(cfg_, DefaultUrl)) {
    fail("No camera address", "Put astro.json with a url on the card.");
    return false;
  }
  if (cfg_.directPng() && cfg_.view == astro::View::Stats) cfg_.view = astro::View::Photo;
  return true;
}

bool AstroActivity::startLastNetwork() {
  if (WiFi.isConnected() && WiFi.getMode() == WIFI_STA) return true;
  {
    RenderLock lock;
    WIFI_STORE.loadFromFile();
  }
  WiFi.persistent(false);
  if (!WiFi.mode(WIFI_STA)) return false;
  auto last = WIFI_STORE.findCredential(WIFI_STORE.getLastConnectedSsid());
  if (!last || last->ssid.empty()) return false;
  WiFi.setAutoReconnect(true);
  WiFi.begin(last->ssid.c_str(), last->password.c_str());
  std::fill(last->password.begin(), last->password.end(), '\0');
  return true;
}

void AstroActivity::chooseNetwork() {
  joining_ = false;
  renderer.setOrientation(previous_);
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) {
                           if (result.isCancelled || !WiFi.isConnected()) {
                             leave();
                             return;
                           }
                           face(cfg_.rotate);
                           WiFi.setAutoReconnect(true);
                           ready_ = true;
                           nextPoll_ = millis();
                           notice("Connecting to the camera", cfg_.url, TapHint);
                           dirty_ = true;
                           // CrossPoint repaints as soon as this returns.
                           publish();
                         });
}

void AstroActivity::onEnter() {
  Activity::onEnter();
  previous_ = renderer.getOrientation();
  if (renderer.getDisplayWidth() != Width || renderer.getDisplayHeight() != Height ||
      renderer.getBufferSize() != PlaneBytes || !renderer.getFrameBuffer()) {
    LOG_ERR("AST", "This build draws for a %d x %d panel", Width, Height);
    leaving_ = true;
    return;
  }
  face(false);
  const size_t scratch = (workspaceBytes() + 15) & ~size_t(15);
  memory_ = heap_caps_aligned_alloc(16, scratch + 4 * PlaneBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  finished_ = xSemaphoreCreateBinary();
  if (!memory_ || !finished_ ||
      xTaskCreatePinnedToCore(task, "AstroInk", WorkerStackBytes, this, tskIDLE_PRIORITY, &worker_, 1) !=
          pdPASS) {
    worker_ = nullptr;
    fail("Not enough memory", "Close other features and open AstroInk again.");
    return;
  }
  auto* planes = static_cast<uint8_t*>(memory_) + scratch;
  shown_ = {planes, planes + PlaneBytes};
  target_ = {planes + 2 * PlaneBytes, planes + 3 * PlaneBytes};
  useWorkspace(memory_);
  if (!loadSettings()) return;
  face(cfg_.rotate);
  if (startLastNetwork()) {
    joining_ = true;
    joinStarted_ = millis();
    notice("Joining Wi-Fi", cfg_.url, TapHint);
  } else {
    chooseNetwork();
  }
}

void AstroActivity::onExit() {
  if (worker_) {
    // A download stops at its next read. A connection attempt to a silent
    // camera can take its 4.5 s timeout first.
    stop_ = true;
    xTaskNotifyGive(worker_);
    while (xSemaphoreTake(finished_, pdMS_TO_TICKS(100)) != pdTRUE) resetTaskWatchdogIfSubscribed();
    vTaskDelete(worker_);
    worker_ = nullptr;
  }
  if (finished_) vSemaphoreDelete(finished_);
  finished_ = nullptr;
  useWorkspace(nullptr);
  heap_caps_free(memory_);
  memory_ = nullptr;
  renderer.setOrientation(previous_);
  WiFi.disconnect(true);
  Activity::onExit();
}

void AstroActivity::leave() {
  if (leaving_) return;
  leaving_ = true;
  onGoHome();
}

void AstroActivity::join(uint32_t now) {
  if (!joining_) return;
  if (WiFi.isConnected()) {
    joining_ = false;
    ready_ = true;
    nextPoll_ = now;
    if (ui_.page == Page::Notice) notice("Connecting to the camera", cfg_.url, TapHint);
  } else if (now - joinStarted_ >= JoinLimitMs && ui_.page != Page::Settings) {
    chooseNetwork();
  }
}

void AstroActivity::schedule(uint32_t now) {
  if (!ready_ || ui_.page == Page::Settings || job_.load() != Job::Idle || int32_t(now - nextPoll_) < 0)
    return;
  if (!WiFi.isConnected()) {
    if (!state_.hasImage) notice("Waiting for an image", "Wi-Fi is not connected", TapHint);
    nextPoll_ = now + RetryMs;
    return;
  }
  {
    // Dark mode and other display settings decide whether four tones exist.
    RenderLock lock(RenderLock::Mode::Try);
    if (!lock.ownsLock()) return;
    jobGray_ = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();
  }
  jobCfg_ = cfg_;
  jobState_ = state_;
  jobBattery_ = charge();
  jobGeneration_ = generation_;
  jobStarted_ = now;
  job_.store(Job::Running);
  xTaskNotifyGive(worker_);
}

void AstroActivity::collect(uint32_t now) {
  if (job_.load() != Job::Finished) return;
  // A check that began before the settings changed describes the old view.
  const bool current = jobGeneration_ == generation_;
  if (current && result_.status == Status::New) {
    RenderLock lock(RenderLock::Mode::Try);
    if (!lock.ownsLock()) return;
    std::swap(shown_, target_);
    shownGray_ = jobGray_;
  }
  job_.store(Job::Idle);
  LOG_INF("AST", "%s frame=%lu stack_left=%u", describe(result_), static_cast<unsigned long>(result_.number),
          unsigned(uxTaskGetStackHighWaterMark(worker_)));
  if (!current) {
    nextPoll_ = now;
    return;
  }
  nextPoll_ = now + untilNextPoll(cfg_.seconds, now - jobStarted_);
  if (result_.status == Status::New) {
    state_.hasImage = true;
    state_.key = result_.key;
    drawnBattery_ = jobBattery_;
    batteryChecked_ = now;
    if (ui_.page != Page::Settings) {
      ui_.page = Page::Picture;
      dirty_ = true;
    }
  } else if (result_.status != Status::Unchanged && !state_.hasImage && ui_.page != Page::Settings) {
    // With a picture on screen a failed check is silent, as on the X3.
    notice("Waiting for an image", describe(result_), TapHint);
  }
}

void AstroActivity::refreshBattery(uint32_t now) {
  if (ui_.page != Page::Picture || now - batteryChecked_ < BatteryCheckMs) return;
  batteryChecked_ = now;
  const int level = charge();
  if (std::abs(level - drawnBattery_) < BatteryStep) return;
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock()) return;
  // The picture on screen was drawn for the current view and rotation.
  Screen screen{shownGray_ ? shown_[0] : nullptr, shown_[1], cfg_.rotate};
  battery(screen, cfg_.view, level);
  drawnBattery_ = level;
  dirty_ = true;
}

void AstroActivity::apply(uint32_t now) {
  const bool redraw = ui_.menu.view != cfg_.view || ui_.menu.rotate != cfg_.rotate;
  cfg_ = ui_.menu;
  nextPoll_ = now;
  if (redraw) {
    // The picture in memory was drawn for the old view. Fetch it again.
    ++generation_;
    state_.hasImage = false;
  }
  if (state_.hasImage) {
    ui_.page = Page::Picture;
    dirty_ = true;
  } else {
    notice(ready_ ? "Connecting to the camera" : "Joining Wi-Fi", cfg_.url, TapHint);
  }
}

void AstroActivity::closeMenu(uint32_t now) {
  face(cfg_.rotate);
  ui_.page = state_.hasImage ? Page::Picture : Page::Notice;
  nextPoll_ = now;
  dirty_ = true;
}

void AstroActivity::tap(int x, int y, uint32_t now) {
  if (fatal_) return;
  touched_ = now;
  ui_.battery = charge();
  if (ui_.page != Page::Settings) {
    ui_.menu = cfg_;
    ui_.page = Page::Settings;
    dirty_ = true;
    return;
  }
  auto& draft = ui_.menu;
  const auto control = touchAt(x, y);
  switch (control) {
    case Touch::None:
      return;
    case Touch::Shorter:
    case Touch::Longer:
      draft.seconds = nextInterval(draft.seconds, control == Touch::Longer);
      break;
    case Touch::PreviousView:
    case Touch::NextView: {
      const int step = control == Touch::NextView ? 1 : 2;
      draft.view = astro::View((int(draft.view) + step) % 3);
      // A plain PNG feed has no details to show.
      if (draft.directPng() && draft.view == astro::View::Stats)
        draft.view = step == 1 ? astro::View::Photo : astro::View::Negative;
      break;
    }
    case Touch::Flip:
      draft.rotate = !draft.rotate;
      face(draft.rotate);
      break;
    case Touch::Leave:
      leave();
      return;
    case Touch::Apply:
      apply(now);
      return;
  }
  dirty_ = true;
}

void AstroActivity::back(uint32_t now) {
  // The Home key can arrive as both a button and a gesture in one pass.
  if (lastBack_ && now - lastBack_ < 400) return;
  lastBack_ = now ? now : 1;
  if (ui_.page == Page::Settings)
    closeMenu(now);
  else
    leave();
}

bool AstroActivity::handleHomeGesture() {
  back(millis());
  return true;
}

void AstroActivity::publish() {
  if (!dirty_) return;
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock()) return;
  paint_ = ui_;
  paint_.flipped = ui_.page == Page::Settings ? ui_.menu.rotate : cfg_.rotate;
  dirty_ = false;
  requestUpdate();
}

void AstroActivity::loop() {
  if (leaving_) {
    // Only reached when onEnter could not use this panel.
    onGoHome();
    return;
  }
  const uint32_t now = millis();
  int x = 0, y = 0;
  if (mappedInput.wasPressed(MappedInputManager::Button::Back))
    back(now);
  else if (mappedInput.wasScreenTapped(x, y))
    tap(x, y, now);
  if (leaving_) return;
  if (!fatal_) {
    if (ui_.page == Page::Settings && now - touched_ >= MenuIdleMs) closeMenu(now);
    join(now);
    collect(now);
    schedule(now);
    refreshBattery(now);
  }
  publish();
}

void AstroActivity::render(RenderLock&&) {
  uint8_t* frame = renderer.getFrameBuffer();
  // Nothing has been published yet when a repaint arrives before the first loop.
  if (!frame || (paint_.page == Page::Notice && !paint_.title[0])) return;
  if (paint_.page == Page::Picture && shown_[1]) {
    // The high plane alone is the two-tone picture. It is also the base the
    // panel needs under the four-tone pass, and what stays in the framebuffer.
    memcpy(frame, shown_[1], PlaneBytes);
    if (shownGray_ && renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute)) {
      memcpy(frame, shown_[0], PlaneBytes);
      renderer.copyGrayscaleLsbBuffers();
      memcpy(frame, shown_[1], PlaneBytes);
      renderer.copyGrayscaleMsbBuffers();
      renderer.displayGrayBuffer();
      renderer.cleanupGrayscaleWithFrameBuffer();
    } else {
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    }
    return;
  }
  Screen screen{nullptr, frame, paint_.flipped};
  if (paint_.page == Page::Settings) {
    touchMenu(screen, paint_.menu, paint_.battery);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  } else {
    astro::notice(screen, paint_.title, paint_.detail, paint_.hint);
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  }
}
