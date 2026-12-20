#include "Radio.h"
#include <CameraDefault.h>
#include <Arduino.h>
#include <BoardConfig.h>
#include <FS.h>
#include <FreeInkDisplay.h>
#include <InputManager.h>
#include <PowerManager.h>
#include <SDCardManager.h>
#include <SPI.h>
#include <XteinkDetect.h>
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <esp_timer.h>

namespace {
using namespace astro;
using Display = freeink::FreeInkDisplay;
using Power = freeink::PowerManager;
using Button = InputManager;

RTC_DATA_ATTR State retained;
// Read these on the next USB wake to check what happened while unplugged.
RTC_DATA_ATTR uint32_t timerWakes = 0;
RTC_DATA_ATTR uint32_t imageUpdates = 0;
RTC_DATA_ATTR uint32_t lastFrame = 0;
Display panel(8, 10, 21, 4, 5, 6);
Button keys;
Settings cfg;
// The driver's native B/W buffer is also the high bit of the final image.
uint8_t lowPlane[PlaneBytes];
Screen screen{lowPlane, nullptr};
volatile bool powerPressed = false;

void IRAM_ATTR powerEdge() {
  powerPressed = true;
}

// Give the USB serial device a predictable maintenance window even if the
// camera is offline, there is no card or the normal check interval is short.
bool maintenance() {
  for (int i = 0; i < 7; ++i) {
    keys.update();
    delay(15);
  }
  if (!keys.isPressed(Button::BTN_BACK)) return false;
  Power::waitForPowerButtonRelease();
  retained.hasImage = retained.hasNotice = false;
  notice(screen, "USB maintenance", "Wi-Fi off. Staying awake for 10 minutes.", "Press OK to resume");
  panel.displayBuffer(Display::FULL_REFRESH, true);
  const uint32_t start = millis();
  while (millis() - start < 600000) {
    delay(25);
    keys.update();
    if (keys.wasPressed(Button::BTN_CONFIRM)) break;
  }
  return true;
}

void showPhoto() {
  if (screen.low &&
      panel.displayGrayscaleBase(freeink::GrayscaleMode::Absolute, Display::FULL_REFRESH, false)) {
    panel.copyGrayscaleBuffers(screen.low, screen.high);
    panel.displayGrayBuffer(true);
  } else {
    panel.displayBuffer(Display::FULL_REFRESH, true);
  }
}

// Both X3 profiles name GPIO13 as the active-high SD supply. On this reader
// driving it low also cuts battery power to the chip and its wake timer.
constexpr gpio_num_t BatteryLatch = GPIO_NUM_13;
constexpr gpio_num_t PanelReset = GPIO_NUM_5;
static_assert(BoardConfig::XTEINK_X3.sd.powerEnable == BatteryLatch &&
              BoardConfig::XTEINK_X3_UC8279.sd.powerEnable == BatteryLatch &&
              BoardConfig::XTEINK_X3.sd.powerActiveHigh && BoardConfig::XTEINK_X3_UC8279.sd.powerActiveHigh);
static_assert(BoardConfig::XTEINK_X3.display.rst == PanelReset &&
              BoardConfig::XTEINK_X3_UC8279.display.rst == PanelReset);

void driveHigh(gpio_num_t pin) {
  // Preload the output before releasing the previous sleep hold. Releasing
  // first would briefly restore the pad's reset state and could drop power.
  ESP_ERROR_CHECK(gpio_set_level(pin, HIGH));
  pinMode(pin, OUTPUT);
  ESP_ERROR_CHECK(gpio_hold_dis(pin));
}

[[noreturn]] void sleepUntil(uint32_t seconds, uint32_t startedMs) {
  panel.deepSleep();
  keys.prepareForDeepSleep();
  Power::waitForPowerButtonRelease();
  Power::armPowerButtonWakeup();
  const uint32_t elapsed = uint32_t(esp_timer_get_time() / 1000) - startedMs;
  const auto remaining = untilNextPoll(seconds, elapsed);
  if (remaining) {
    // The SDK's general shutdown routine would drive GPIO13 low even if
    // we tried to raise it again afterward. Keep both pins high throughout.
    ESP_ERROR_CHECK(gpio_hold_en(BatteryLatch));
    driveHigh(PanelReset);
    ESP_ERROR_CHECK(gpio_hold_en(PanelReset));
    ESP_ERROR_CHECK(esp_sleep_enable_timer_wakeup(uint64_t(remaining) * 1000));
    Serial.printf("ASTRO sleep=%lu ms\n", static_cast<unsigned long>(remaining));
  } else {
    // Back in settings deliberately pauses polling until Power is pressed.
    Power::powerDownRailsForSleep();
  }
  delay(15);
  Power::deepSleep();
}

void controls() {
  Power::waitForPowerButtonRelease();
  keys.update();
  Settings draft = cfg;
  bool dirty = true;
  uint32_t last = millis();
  while (millis() - last < 30000) {
    if (dirty) {
      menu(screen, draft, false);
      panel.displayBuffer(Display::HALF_REFRESH);
      dirty = false;
      retained.hasImage = retained.hasNotice = false;
    }
    delay(20);
    keys.update();
    if (!keys.wasAnyPressed()) continue;
    last = millis();
    if (keys.wasPressed(Button::BTN_BACK)) {
      retained.paused = true;
      notice(screen, "Paused", "The camera will not be polled.", "Press Power to resume");
      panel.displayBuffer(Display::FULL_REFRESH, true);
      sleepUntil(0, 0);
    }
    if (keys.wasPressed(Button::BTN_CONFIRM) || keys.wasPressed(Button::BTN_POWER)) {
      cfg = draft;
      remember(retained, cfg);
      return;
    }
    if (keys.wasPressed(Button::BTN_UP) || keys.wasPressed(Button::BTN_DOWN)) {
      draft.seconds = nextInterval(draft.seconds, keys.wasPressed(Button::BTN_UP));
    }
    if (keys.wasPressed(Button::BTN_LEFT) || keys.wasPressed(Button::BTN_RIGHT)) {
      int direction = keys.wasPressed(Button::BTN_RIGHT) ? 1 : 2;
      draft.view = View((int(draft.view) + direction) % 3);
      if (draft.directPng() && draft.view == View::Stats)
        draft.view = direction == 1 ? View::Photo : View::Negative;
    }
    dirty = true;
  }
}

[[noreturn]] void failure(const char* reason, uint32_t start) {
  Serial.printf("ASTRO unavailable=%s\n", reason);
  if (!retained.hasImage && !retained.hasNotice) {
    char hint[75];
    snprintf(hint, sizeof(hint), "Retry in %lu s     /     Power for settings",
             static_cast<unsigned long>(cfg.seconds));
    notice(screen, "Waiting for an image", reason, hint);
    panel.displayBuffer(Display::FULL_REFRESH, true);
    retained.hasNotice = true;
  }
  sleepUntil(cfg.seconds, start);
}

[[noreturn]] void run() {
  Serial.begin(115200);
  const auto wake = esp_sleep_get_wakeup_cause();
  const bool timed = wake == ESP_SLEEP_WAKEUP_TIMER;
  const bool user = wake == ESP_SLEEP_WAKEUP_GPIO;
  if (!timed && !user) {
    retained = {};
    timerWakes = imageUpdates = lastFrame = 0;
  }
  if (timed) ++timerWakes;
  // The bus probe has to precede SPI.begin(). Never drive the panel if the
  // X3 fingerprint is missing, even if another ESP32-C3 is attached.
  if (!freeink::selectXteinkDevice()) {
    Serial.println("ASTRO X3 not identified");
    esp_sleep_enable_timer_wakeup(60ULL * 1000000);
    esp_deep_sleep_start();
  }
  // Set the output level before SdMan.begin() releases the GPIO13 hold.
  driveHigh(BatteryLatch);
  SPI.begin(8, 7, 10, 21);
  keys.begin();
  const bool card = SdMan.begin();
  panel.setDisplayX3();
  panel.begin();
  if (!panel.getFrameBuffer() || panel.getDisplayWidth() != Width || panel.getDisplayHeight() != Height ||
      panel.getBufferSize() != PlaneBytes) {
    Serial.println("ASTRO display unavailable");
    sleepUntil(60, 0);
  }
  screen.high = panel.getFrameBuffer();
  if (!panel.grayscaleCapabilities(freeink::GrayscaleMode::Absolute).supported()) screen.low = nullptr;
  const bool usb = !timed && maintenance();
  if (!card) failure("Reseat the X3 microSD card", 0);
  if (!loadConfig(cfg)) failure("Check astro.json on the card", 0);
  if (!cfg.url[0] && !setUrl(cfg, DefaultUrl)) failure("Set url in astro.json on the card", 0);
  if (cfg.directPng() && cfg.view == View::Stats) cfg.view = View::Photo;
  resume(retained, cfg, timed || user);
  screen.rotate = cfg.rotate;
  if (user && !retained.paused && !usb) controls();
  retained.paused = false;
  uint32_t started = (user || usb) ? uint32_t(esp_timer_get_time() / 1000) : 0;
  if (!timed && !user && !retained.hasImage) {
    notice(screen, "Connecting to the camera", cfg.url, "Power opens settings between checks");
    panel.displayBuffer(Display::FULL_REFRESH);
  }
  // A tap during a download would otherwise fall between wake and sleep.
  for (;;) {
    Power::waitForPowerButtonRelease();
    const auto& pins = BoardConfig::ACTIVE.input;
    powerPressed = false;
    attachInterrupt(digitalPinToInterrupt(pins.power), powerEdge, pins.powerActiveHigh ? RISING : FALLING);
    const auto joined = joinWifi();
    Serial.printf("ASTRO wake=%s timers=%lu images=%lu last=%lu\n",
                  timed  ? "timer"
                  : user ? "button"
                         : "boot",
                  static_cast<unsigned long>(timerWakes), static_cast<unsigned long>(imageUpdates),
                  static_cast<unsigned long>(lastFrame));
    Result result{Status::Network};
    if (joined == Join::Connected && !powerPressed) {
      Serial.printf("ASTRO connected heap=%lu\n", static_cast<unsigned long>(ESP.getFreeHeap()));
      result = fetchImage(cfg, retained, screen);
    }
    disconnect();
    if (result.status == Status::New && !powerPressed) {
      showPhoto();
      ++imageUpdates;
      lastFrame = result.number;
      retained.hasImage = true;
      retained.hasNotice = false;
      retained.key = result.key;
    }
    detachInterrupt(digitalPinToInterrupt(pins.power));
    if (powerPressed) {
      controls();
      started = uint32_t(esp_timer_get_time() / 1000);
      continue;
    }
    if (joined != Join::Connected)
      failure(joined == Join::NoProfile ? "No usable CrossPoint Wi-Fi profile" : "Wi-Fi connection failed",
              started);
    Serial.printf("ASTRO %s frame=%lu minimum_heap=%lu\n", describe(result),
                  static_cast<unsigned long>(result.number),
                  static_cast<unsigned long>(ESP.getMinFreeHeap()));
    if (result.status != Status::New && result.status != Status::Unchanged)
      failure(describe(result), started);
    sleepUntil(cfg.seconds, started);
  }
}
}  // namespace

void setup() {
  run();
}
void loop() {}
