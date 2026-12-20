#pragma once
#include "Monitor.h"

namespace astro {
bool loadConfig(Settings& cfg);
enum class Join { NoProfile, Unavailable, Connected };
Join joinWifi();
Result fetchImage(const Settings& cfg, const State& state, Screen& screen);
void disconnect();
}  // namespace astro
