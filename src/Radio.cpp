#include "Radio.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <FS.h>
#include <SDCardManager.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <CredentialIntegrity.h>
#include <esp_mac.h>
#include <mbedtls/base64.h>
#include <mbedtls/platform_util.h>

#include <cstring>
#include <memory>
#include <new>

namespace astro {
namespace {
constexpr char WifiPath[] = "/.crosspoint/wifi.json";
constexpr char ConfigPath[] = "/astro.json";

class Buffer {
  std::unique_ptr<char[]> data;
  size_t length = 0;

 public:
  ~Buffer() {
    if (data) mbedtls_platform_zeroize(data.get(), length + 1);
  }
  bool load(const char* path, size_t limit) {
    FsFile file;
    if (!SdMan.openFileForRead("astro", path, file)) return false;
    const auto size = file.fileSize();
    if (!size || size > limit) return false;
    length = size;
    data.reset(new (std::nothrow) char[length + 1]);
    if (!data) return false;
    const int read = file.read(data.get(), length);
    file.close();
    data[length] = 0;
    return read == int(length);
  }
  char* get() { return data.get(); }
  size_t size() const { return length; }
};

// Read just the last network from the existing on-card CrossPoint profile.
// Nothing is printed, sent to the host, written back to SD or saved in NVS.
struct Profile {
  char name[33]{};
  uint8_t pass[65]{};
  ~Profile() { mbedtls_platform_zeroize(pass, sizeof(pass)); }
  bool load() {
    Buffer file;
    if (!file.load(WifiPath, 8192)) return false;
    JsonDocument doc;
    if (deserializeJson(doc, file.get(), file.size(), DeserializationOption::NestingLimit(4))) return false;
    const char* saved = doc["lastConnectedSsid"] | "";
    for (JsonObjectConst entry : doc["credentials"].as<JsonArrayConst>()) {
      const char* ssid = entry["ssid"] | "";
      if (!*ssid || strlen(ssid) >= sizeof(name) || (*saved && strcmp(ssid, saved))) continue;
      strcpy(name, ssid);
      size_t size = 0;
      const char* encoded = entry["password_obf"].as<const char*>();
      if (encoded) {
        uint8_t mac[6];
        if (esp_efuse_mac_get_default(mac) != ESP_OK || strlen(encoded) > 88 ||
            mbedtls_base64_decode(pass, sizeof(pass) - 1, &size, reinterpret_cast<const uint8_t*>(encoded),
                                  strlen(encoded)))
          return false;
        for (size_t i = 0; i < size; ++i) pass[i] ^= mac[i % sizeof(mac)];
      } else {
        const char* legacy = entry["password"].as<const char*>();
        if (!legacy || strlen(legacy) > sizeof(pass) - 1) return false;
        size = strlen(legacy);
        memcpy(pass, legacy, size);
      }
      if (memchr(pass, 0, size)) return false;
      pass[size] = 0;
      if (!entry["password_len"].isNull() && entry["password_len"].as<size_t>() != size) return false;
      if (!entry["password_crc32"].isNull() &&
          !credential_integrity::validate(reinterpret_cast<const char*>(pass), size,
                                          entry["password_crc32"].as<uint32_t>()))
        return false;
      return true;
    }
    return false;
  }
};

class Camera final : public Transport {
  WiFiClient client;
  HTTPClient http;
  uint32_t start = 0;
  bool active = false;

  static bool pull(void* self, uint8_t* dest, size_t bytes) {
    auto& camera = *static_cast<Camera*>(self);
    uint32_t last = millis();
    while (bytes) {
      if (millis() - last >= 5000 || millis() - camera.start >= 25000) return false;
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
  bool open(const char* url, Stream& stream) override {
    close();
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

bool loadConfig(Settings& cfg) {
  if (!SdMan.exists(ConfigPath)) return true;
  Buffer file;
  return file.load(ConfigPath, MaxJson) && readSettings(file.get(), file.size(), cfg);
}

Join joinWifi() {
  WiFi.persistent(false);
  {
    Profile profile;
    if (!profile.load()) return Join::NoProfile;
    if (!WiFi.mode(WIFI_STA)) return Join::Unavailable;
    WiFi.setAutoReconnect(false);
    WiFi.begin(profile.name, reinterpret_cast<const char*>(profile.pass));
  }
  const uint32_t started = millis();
  while (millis() - started < 14000) {
    if (WiFi.status() == WL_CONNECTED) return Join::Connected;
    delay(75);
  }
  return Join::Unavailable;
}

Result fetchImage(const Settings& cfg, const State& state, Screen& screen) {
  Camera camera;
  return poll(camera, cfg, state, screen);
}

void disconnect() {
  WiFi.disconnect(true, false);
  WiFi.mode(WIFI_OFF);
}
}  // namespace astro
