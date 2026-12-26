#include "Astro.h"

#include <ArduinoJson.h>
#include <MinizConfig.h>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace astro {
uint32_t crc(const void* data, size_t bytes, uint32_t seed) {
  return static_cast<uint32_t>(mz_crc32(seed, static_cast<const uint8_t*>(data), bytes));
}

namespace {
template <size_t N>
void text(char (&dest)[N], const char* src) {
  size_t n = 0;
  while (src && *src && n + 1 < N) {
    const unsigned char ch = *src++;
    dest[n++] = ch >= 32 && ch < 127 ? ch : '?';
  }
  dest[n] = 0;
}

float value(JsonVariantConst field, float fallback, float minimum, float maximum) {
  if (!field.is<double>()) return fallback;
  const double number = field.as<double>();
  return number >= minimum && number <= maximum ? float(number) : fallback;
}

void title(Frame& frame) {
  // Capture names typically look like ngc7000_SII_60s_040.fits. The feed may
  // put the file inside a folder for its target.
  const char* folder = strrchr(frame.name, '/');
  const char* file = folder ? folder + 1 : frame.name;
  const char* suffix = strrchr(file, '_');
  if (suffix) {
    const char* p = ++suffix;
    while (*p >= '0' && *p <= '9') ++p;
    const auto length = size_t(p - suffix);
    if (length && length < sizeof(frame.capture) &&
        (!strcmp(p, ".fits") || !strcmp(p, ".fit") || !strcmp(p, ".FITS") || !strcmp(p, ".FIT"))) {
      memcpy(frame.capture, suffix, length);
      frame.capture[length] = 0;
    }
  }
  char base[29]{};
  size_t n = 0;
  for (const char* s = file; *s && *s != '_' && *s != '.' && n + 1 < sizeof(base); ++s) {
    const char ch = *s;
    base[n++] = ch >= 'a' && ch <= 'z' ? char(ch - 'a' + 'A') : ch;
  }
  for (const char* catalog : {"NGC", "IC", "M", "SH2"}) {
    const auto len = strlen(catalog);
    if (!strncmp(base, catalog, len) && base[len] >= '0' && base[len] <= '9') {
      snprintf(frame.target, sizeof(frame.target), "%s %s", catalog, base + len);
      return;
    }
  }
  text(frame.target, *base ? base : "LIVE VIEW");
}

bool digit(char c) {
  return c >= '0' && c <= '9';
}
}  // namespace

bool setUrl(Settings& settings, const char* url) {
  if (!url || strncmp(url, "http://", 7) != 0 || strlen(url) >= sizeof(settings.url)) return false;
  const char* p = url + 7;
  const char* host = p;
  while (*p && *p != ':' && *p != '/') {
    if (!digit(*p) && !(*p >= 'A' && *p <= 'Z') && !(*p >= 'a' && *p <= 'z') && *p != '-' && *p != '.')
      return false;
    ++p;
  }
  if (p == host) return false;
  if (*p == ':') {
    ++p;
    unsigned port = 0;
    while (digit(*p)) {
      port = port * 10 + (*p++ - '0');
      if (port > 65535) return false;
    }
    if (!port || (*p && *p != '/')) return false;
  }
  for (; *p; ++p) {
    if (*p <= 32 || *p >= 127 || strchr("@?#\\", *p)) return false;
  }
  while (p > host && p[-1] == '/') --p;
  size_t len = size_t(p - url);
  memmove(settings.url, url, len);
  settings.url[len] = 0;
  return true;
}

bool Settings::directPng() const {
  const size_t n = strlen(url);
  return n >= 4 && !strcmp(url + n - 4, ".png");
}

const char* viewName(View view) {
  switch (view) {
    case View::Stats:
      return "Details";
    case View::Photo:
      return "Photo only";
    case View::Negative:
      return "Negative";
  }
  return "";
}

bool readSettings(const char* body, size_t size, Settings& settings) {
  JsonDocument doc;
  if (!size || size > MaxJson || deserializeJson(doc, body, size, DeserializationOption::NestingLimit(3)) ||
      !doc.is<JsonObject>())
    return false;
  Settings candidate;
  for (JsonPairConst pair : doc.as<JsonObjectConst>()) {
    const char* key = pair.key().c_str();
    const auto field = pair.value();
    if (!strcmp(key, "url")) {
      if (!field.is<const char*>() || field.as<JsonString>().size() != strlen(field.as<const char*>()) ||
          !setUrl(candidate, field.as<const char*>()))
        return false;
    } else if (!strcmp(key, "interval_seconds")) {
      if (!field.is<uint32_t>()) return false;
      candidate.seconds = field.as<uint32_t>();
      if (candidate.seconds < MinSeconds || candidate.seconds > MaxSeconds) return false;
    } else if (!strcmp(key, "rotate")) {
      if (!field.is<bool>()) return false;
      candidate.rotate = field.as<bool>();
    } else if (!strcmp(key, "view")) {
      if (field == "stats")
        candidate.view = View::Stats;
      else if (field == "photo")
        candidate.view = View::Photo;
      else if (field == "negative")
        candidate.view = View::Negative;
      else
        return false;
    } else
      return false;
  }
  settings = candidate;
  return true;
}

uint32_t Frame::key() const {
  uint32_t id = crc(&number, sizeof(number));
  id = crc(&milliseconds, sizeof(milliseconds), id);
  return crc(name, strlen(name), id);
}

StatResult readStats(const char* body, size_t size, Frame& frame) {
  JsonDocument doc;
  if (!size || size > MaxJson || deserializeJson(doc, body, size, DeserializationOption::NestingLimit(4)) ||
      !doc["n"].is<uint32_t>())
    return StatResult::Invalid;
  Frame parsed;
  parsed.number = doc["n"].as<uint32_t>();
  if (!parsed.number) return StatResult::Empty;
  const double time = doc["mtime"] | 0.0;
  if (time > 0 && time < 1e11) parsed.milliseconds = static_cast<uint64_t>(time * 1000.0 + 0.5);
  text(parsed.name, doc["name"] | "");
  text(parsed.time, doc["taken"] | "");
  text(parsed.filter, doc["filter"] | "");
  parsed.seconds = value(doc["exposure"], -1, 0, 99999);
  parsed.temperature = value(doc["temperature"], -999, -150, 150);
  parsed.stars = int(value(doc["stars"], -1, 0, 10000000));
  parsed.sky = int(value(doc["median"], -1, 0, 10000000));
  parsed.fwhm = value(doc["fwhm"], -1, 0, 9999);
  parsed.elongation = value(doc["elongation"], -1, 0, 9999);
  title(parsed);
  frame = parsed;
  return StatResult::Frame;
}

uint32_t nextInterval(uint32_t seconds, bool longer) {
  constexpr uint32_t steps[] = {10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 21600, 43200, 86400};
  uint32_t prev = MinSeconds;
  for (auto current : steps) {
    if (longer && current > seconds) return current;
    if (!longer && current >= seconds) return prev;
    prev = current;
  }
  return MaxSeconds;
}

uint32_t untilNextPoll(uint32_t seconds, uint32_t elapsedMs) {
  if (!seconds) return 0;  // Only an explicit pause permits a complete power-off.
  const uint32_t period = seconds * 1000;
  const uint32_t remaining = period - elapsedMs % period;
  // If a long download overruns a slot, skip it instead of starting a burst.
  return remaining < 1000 ? remaining + period : remaining;
}
}  // namespace astro
