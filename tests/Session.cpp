// Native test driver. The parent supplies only HTTP bodies over a pipe.
// All frame selection, parsing and pixel decisions use the firmware code.
#include "Monitor.h"
#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace astro;
namespace {
class Pipe : public Transport {
  std::vector<uint8_t> response;
  size_t offset = 0;
  static bool pull(void* context, uint8_t* out, size_t count) {
    auto& p = *static_cast<Pipe*>(context);
    if (count > p.response.size() - p.offset) return false;
    memcpy(out, p.response.data() + p.offset, count);
    p.offset += count;
    return true;
  }

 public:
  bool open(const char* url, Stream& stream) override {
    printf("GET %s\n", url);
    fflush(stdout);
    char digits[24]{};
    size_t n = 0;
    if (!fgets(digits, sizeof(digits), stdin) || sscanf(digits, "%zu", &n) != 1 || !n || n > MaxPng)
      return false;
    response.resize(n);
    if (fread(response.data(), 1, n, stdin) != n) return false;
    offset = 0;
    stream = {this, pull, n};
    return true;
  }
  void close() override { response.clear(); }
};

std::array<uint8_t, PlaneBytes> low{}, high{};
}  // namespace
int main(int argc, char** argv) {
  if (argc != 2) return 2;
  Settings original;
  if (!readSettings(argv[1], strlen(argv[1]), original)) return 2;
  State memory{};
  char command[16]{};
  while (fgets(command, sizeof(command), stdin)) {
    if (strcmp(command, "poll\n")) return 2;
    Pipe input;
    Settings cfg = original;
    resume(memory, cfg, true);
    low.fill(0x55);
    high.fill(0xaa);
    Screen s{low.data(), high.data(), cfg.rotate};
    Result r = poll(input, cfg, memory, s);
    if (r.status == Status::New) {
      memory.hasImage = true;
      memory.key = r.key;
    }
    printf("RESULT %u %u %08x %08x %s\n", unsigned(r.status), r.number, memory.key,
           crc(high.data(), high.size(), crc(low.data(), low.size())), describe(r));
    fflush(stdout);
  }
}
