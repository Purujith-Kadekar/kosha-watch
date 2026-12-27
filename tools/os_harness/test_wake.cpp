// Host tests for the wake-word engine's state handling.  make -f Makefile.wake run
#include "os/voice_engine_sr.h"
#include <stdio.h>
#include <atomic>
#include <thread>
#include <chrono>
#include <functional>

extern uint32_t g_os_ms;
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

struct Hw : OsWakeBackend {
  bool model = true, mic = true, spawnOk = true, loadOk = true, openOk = true, threaded = false;
  int detectAfter = 0;          // frame number that "contains" the wake word (0 = never)
  int detectErr = 0, readMode = 1;                   // readMode: 1 audio, 0 silence from driver, -1 error
  std::atomic<bool> open{false};
  int opens = 0, closes = 0, loads = 0, unloads = 0, frames = 0, spawns = 0;
  int16_t sample = 0, lastSample = 0;
  std::function<void()> onRead, onLoad;
  void (*fn)(void*) = nullptr; void* arg = nullptr;
  std::thread th;
  bool modelOk() override { return model; }
  bool micPresent() override { return mic; }
  bool spawn(void (*f)(void*), void* a) override { if (!spawnOk) return false; spawns++; fn = f; arg = a; if (threaded) th = std::thread(f, a); return true; }
  bool load() override { loads++; if (onLoad) onLoad(); return loadOk; }
  void unload() override { unloads++; }
  size_t frameSamples() override { return 512; }
  bool micOpen() override { if (!openOk) return false; opens++; open = true; return true; }
  int micRead(int16_t* o, int mx) override {
    CHECK(open);
    if (onRead) onRead();
    g_os_ms += 16;
    if (readMode <= 0) return readMode;
    int n = mx < 200 ? mx : 200;                     // partial reads, like the DMA
    for (int i = 0; i < n; i++) o[i] = sample++;
    lastSample = (int16_t)(sample - 1);
    if (threaded) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return n;
  }
  void micClose() override { closes++; open = false; }
  int detect(const int16_t*) override { frames++; if (detectErr) return -1; return detectAfter && frames >= detectAfter ? 1 : 0; }
  void nap(uint32_t ms) override { if (threaded) std::this_thread::sleep_for(std::chrono::milliseconds(ms)); else g_os_ms += ms; }
  void work() { if (fn) { auto f = fn; fn = nullptr; f(arg); } }
  bool clean() const { return !open && opens == closes && loads == unloads; }
};

struct Ver : OsSpeakerVerifier {
  bool isEnrolled = true; float s = 0.9f; int calls = 0; size_t got = 0; int16_t last = 0; bool micWasOpen = true; Hw* hw = nullptr;
  bool enrolled() override { return isEnrolled; }
  float score(const int16_t* p, size_t n) override {
    calls++; got = n; last = p[n - 1]; micWasOpen = hw->open;
    for (size_t i = 1; i < n; i++) if (p[i] != (int16_t)(p[i - 1] + 1)) { CHECK(!"clip is not contiguous"); break; }
    return s;
  }
  float threshold() override { return 0.5f; }
  bool enrollSample(const int16_t*, size_t) override { return true; }
  bool finishEnrollment() override { return true; }
  void erase() override {}
};

int main() {
  { OsWakeStats st; CHECK(st.rms() == 0 && st.audioMs() == 0);                                      // diag figures
    int16_t a[160]; for (int i = 0; i < 160; i++) a[i] = (int16_t)(100 + (i & 1 ? 50 : -50));
    st.add(a, 160); CHECK(st.peak == 150 && st.rms() == 50 && st.audioMs() == 10);
    int16_t low = -32768; st.add(&low, 1); CHECK(st.peak == 32768); }
  { Hw h; OsVoiceEngineSr e(h); CHECK(e.poll() == -1 && e.available()); e.stop(); CHECK(h.clean()); }   // idle
  { Hw h; h.model = false; OsVoiceEngineSr e(h); CHECK(!e.available());                                 // missing model
    e.startListening(8000); h.work(); CHECK(e.poll() == -1 && h.opens == 0 && h.loads == 0 && !e.busy()); }
  { Hw h; h.mic = false; OsVoiceEngineSr e(h); CHECK(!e.available()); }
  { Hw h; h.spawnOk = false; OsVoiceEngineSr e(h); e.startListening(8000); CHECK(e.poll() == -1 && !e.busy()); }
  { Hw h; h.loadOk = false; OsVoiceEngineSr e(h); e.startListening(8000); h.work(); CHECK(e.poll() == -1 && h.opens == 0 && h.clean()); }
  { Hw h; h.openOk = false; OsVoiceEngineSr e(h); e.startListening(8000); h.work(); CHECK(e.poll() == -1 && h.clean()); }
  { Hw h; h.readMode = -1; OsVoiceEngineSr e(h); e.startListening(8000); h.work(); CHECK(e.poll() == -1 && h.clean()); }
  { Hw h; h.readMode = 0; OsVoiceEngineSr e(h); uint32_t t = g_os_ms; e.startListening(8000); h.work();  // mic delivers nothing
    CHECK(e.poll() == -1 && h.clean() && g_os_ms - t < 2000); }
  { Hw h; h.detectErr = 1; OsVoiceEngineSr e(h); e.startListening(8000); h.work(); CHECK(e.poll() == -1 && h.clean()); }
  { Hw h; OsVoiceEngineSr e(h); uint32_t t = g_os_ms; e.startListening(8000); CHECK(e.poll() == 0);       // window timeout
    h.work(); CHECK(e.poll() == -1 && h.clean() && g_os_ms - t >= 8000 && g_os_ms - t < 8100 && h.frames > 0); }
  { Hw h; h.detectAfter = 5; OsVoiceEngineSr e(h); e.startListening(8000); h.work(); CHECK(e.poll() == 1 && h.clean()); }
  { Hw h; h.detectAfter = 100; Ver v; v.hw = &h; OsVoiceEngineSr e(h); e.setVerifier(&v);                 // speaker accepted
    e.startListening(8000); h.work(); CHECK(e.poll() == 1 && v.calls == 1 && !v.micWasOpen);
    CHECK(v.got == 16000u * OS_CFG_VOICE_CLIP_MS / 1000 && v.last == h.lastSample); }
  { Hw h; h.detectAfter = 3; Ver v; v.hw = &h; v.s = 0.2f; OsVoiceEngineSr e(h); e.setVerifier(&v);       // rejected
    e.startListening(8000); h.work(); CHECK(e.poll() == -1 && v.calls == 1 && h.clean()); }
  { Hw h; h.detectAfter = 3; Ver v; v.hw = &h; v.s = 0.0f / 0.0f; OsVoiceEngineSr e(h); e.setVerifier(&v);
    e.startListening(8000); h.work(); CHECK(e.poll() == -1); }
  { Hw h; h.detectAfter = 3; Ver v; v.hw = &h; v.isEnrolled = false; OsVoiceEngineSr e(h); e.setVerifier(&v);
    e.startListening(8000); h.work(); CHECK(e.poll() == 1 && v.calls == 0); }
  { Hw h; h.detectAfter = 3; OsVoiceEngineSr e(h); h.onLoad = [&] { e.stop(); };                          // stop while loading
    e.startListening(8000); h.work(); CHECK(e.poll() == -1 && h.opens == 0 && h.clean() && !e.busy()); }
  { Hw h; h.detectAfter = 3; OsVoiceEngineSr e(h); int reads = 0; h.onRead = [&] { if (++reads == 2) e.stop(); };
    e.startListening(8000); h.work(); CHECK(e.poll() == -1 && h.clean()); }                               // stop while listening
  { Hw h; h.detectAfter = 3; OsVoiceEngineSr e(h); bool again = false;                                     // restart mid-window
    h.onRead = [&] { if (!again) { again = true; e.stop(); e.startListening(8000); } };
    e.startListening(8000); h.work(); CHECK(e.poll() == 1 && h.spawns == 1 && h.opens == 2 && h.clean()); }
  { Hw h; h.threaded = true; OsVoiceEngineSr e(h); e.startListening(600000);                               // mic off when stop() returns
    for (int i = 0; i < 2000 && !e.listening(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(e.listening()); e.stop(); CHECK(!h.open && e.poll() == -1); h.th.join(); CHECK(h.clean() && !e.busy()); }
  printf("wake: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
