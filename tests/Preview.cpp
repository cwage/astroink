#include "Astro.h"

#include <array>
#include <cstdio>
#include <cstring>

using namespace astro;

namespace {
std::array<uint8_t, PlaneBytes> lo{}, hi{};
Screen screen{lo.data(), hi.data()};
bool readFile(void* f, uint8_t* data, size_t n) {
  return fread(data, 1, n, static_cast<FILE*>(f)) == n;
}
bool save(const char* path) {
  auto* out = fopen(path, "wb");
  if (!out) return false;
  fprintf(out, "P5\n%d %d\n255\n", Width, Height);
  for (size_t i = 0; i < PlaneBytes; ++i) {
    for (int b = 7; b >= 0; --b) {
      unsigned tone = ((hi[i] >> b) & 1) * 2 + ((lo[i] >> b) & 1);
      fputc(tone * 85, out);
    }
  }
  return fclose(out) == 0;
}
}  // namespace
int main(int argc, char** argv) {
  if (argc != 5) {
    fprintf(stderr, "usage: preview stats.json image.png stats|photo|negative|menu|touch|error output.pgm\n");
    return 2;
  }
  Settings cfg;
  if (!strcmp(argv[3], "menu")) {
    setUrl(cfg, "http://camera.example:8083");
    menu(screen, cfg, false);
    return !save(argv[4]);
  }
  if (!strcmp(argv[3], "touch")) {
    setUrl(cfg, "http://camera.example:8083");
    touchMenu(screen, cfg, 87);
    return !save(argv[4]);
  }
  if (!strcmp(argv[3], "error")) {
    notice(screen, "Waiting for a frame", "The camera has not posted an image yet.",
           "Checking again in 30 seconds.");
    return !save(argv[4]);
  }
  if (!strcmp(argv[3], "photo"))
    cfg.view = View::Photo;
  else if (!strcmp(argv[3], "negative"))
    cfg.view = View::Negative;
  else if (strcmp(argv[3], "stats"))
    return 2;
  Frame frame;
  char body[MaxJson + 1];
  auto* f = fopen(argv[1], "rb");
  if (!f) return 2;
  size_t count = fread(body, 1, sizeof(body), f);
  fclose(f);
  if (!count) {
    // A direct PNG has no camera metadata to show.
    if (cfg.view == View::Stats) cfg.view = View::Photo;
  } else if (readStats(body, count, frame) != StatResult::Frame)
    return 2;
  f = fopen(argv[2], "rb");
  if (!f) return 2;
  fseek(f, 0, SEEK_END);
  const auto length = size_t(ftell(f));
  rewind(f);
  uint32_t imageKey = 0;
  auto status = decode({f, readFile, length}, screen, cfg.view, imageKey);
  fclose(f);
  printf("frame %u, %zu bytes, %s, workspace %zu, digest %08x\n", frame.number, length, decodeName(status),
         workspaceBytes(), imageKey);
  if (status != Decode::Ok) return 1;
  if (cfg.view == View::Stats) caption(screen, frame);
#if defined(ASTRO_X4PRO)
  battery(screen, cfg.view, 87);
#endif
  return !save(argv[4]);
}
