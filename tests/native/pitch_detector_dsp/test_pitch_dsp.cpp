// Host tests for the ESPHome-independent DSP core of components/pitch_detector (design 9.1, detection rows).
#include "dsp_note.h"
#include "dsp_preprocess.h"
#include "dsp_yin.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <vector>

using namespace esphome::pitch_detector::dsp;

static int g_failed = 0, g_checks = 0;
#define CHECK(cond)                                                \
  do {                                                             \
    ++g_checks;                                                    \
    if (!(cond)) {                                                 \
      ++g_failed;                                                  \
      std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    }                                                              \
  } while (0)
#define CHECK_NEAR(a, b, tol)                                                                                  \
  do {                                                                                                         \
    ++g_checks;                                                                                                \
    const double va = (a), vb = (b);                                                                           \
    if (!(std::fabs(va - vb) <= (tol))) {                                                                      \
      ++g_failed;                                                                                              \
      std::printf("  FAIL %s:%d: %s=%g vs %s=%g (tol %g)\n", __FILE__, __LINE__, #a, va, #b, vb, (double) (tol)); \
    }                                                                                                          \
  } while (0)

static const double PI = 3.14159265358979323846;

static int16_t to_i16(double v) {
  if (v > 1.0) v = 1.0;
  if (v < -1.0) v = -1.0;
  return static_cast<int16_t>(std::lround(v * 32767.0));
}

// Full pipeline: int16 -> DC blocker (one lead-in frame to settle) -> level -> YIN on the second frame.
struct Analyzer {
  Yin yin;
  DcBlocker dc;
  float fs;
  std::vector<float> buf;
  std::vector<int16_t> pcm;
  bool ok;
  explicit Analyzer(float sample_rate, float fmin = 70.0f, float fmax = 3000.0f) : fs(sample_rate) {
    YinConfig c;
    c.sample_rate = sample_rate;
    c.min_frequency = fmin;
    c.max_frequency = fmax;
    ok = yin.init(c);
    dc.configure(sample_rate, 40.0f);
    buf.resize(yin.frame_size());
  }
  // gen(i) returns sample i of the signal (-1..1); analysed frame covers [N, 2N).
  YinResult run(const std::function<double(size_t)> &gen, float *level = nullptr) {
    const size_t n = yin.frame_size();
    pcm.resize(2 * n);
    for (size_t i = 0; i < 2 * n; i++) pcm[i] = to_i16(gen(i));
    dc.reset();
    dc.process(pcm.data(), buf.data(), n);       // lead-in
    dc.process(pcm.data() + n, buf.data(), n);   // analysed frame
    if (level) *level = rms_dbfs(buf.data(), n);
    return yin.process(buf.data());
  }
};

static std::string name_of(int midi) {
  char b[16];
  format_note_name(b, sizeof(b), midi);
  return b;
}

// ---------------------------------------------------------------------------------------------------------------
static void test_note_math() {
  std::printf("note math\n");
  CHECK_NEAR(frequency_to_midi(440.0f), 69.0, 1e-4);
  CHECK_NEAR(frequency_to_midi(261.6256f), 60.0, 1e-3);
  CHECK_NEAR(midi_to_frequency(69.0f), 440.0, 1e-3);
  CHECK_NEAR(midi_to_frequency(60.0f), 261.6256, 1e-2);
  for (int m = 21; m <= 108; m++) {
    float f = midi_to_frequency((float) m);
    NoteInfo n = nearest_note(f);
    CHECK(n.midi == m);
    CHECK(std::fabs(n.cents) < 0.5f);
  }
  // cents sign: sharp is positive
  NoteInfo sharp = nearest_note(440.0f * std::pow(2.0f, 20.0f / 1200.0f));
  CHECK(sharp.midi == 69);
  CHECK_NEAR(sharp.cents, 20.0, 0.1);
  NoteInfo flat = nearest_note(440.0f * std::pow(2.0f, -30.0f / 1200.0f));
  CHECK(flat.midi == 69);
  CHECK_NEAR(flat.cents, -30.0, 0.1);
  // a4 reference change
  CHECK(nearest_note(442.0f, 442.0f).midi == 69);
  CHECK_NEAR(nearest_note(442.0f, 442.0f).cents, 0.0, 0.01);
  CHECK_NEAR(nearest_note(442.0f, 440.0f).cents, 7.85, 0.05);
  CHECK_NEAR(midi_to_frequency(69.0f, 432.0f), 432.0, 1e-3);
  // names
  CHECK(name_of(69) == "A4");
  CHECK(name_of(60) == "C4");
  CHECK(name_of(73) == "C#5");
  CHECK(name_of(21) == "A0");
  CHECK(name_of(11) == "B-1" || name_of(11) == "B-1");
  char b[16];
  format_note_name(b, sizeof(b), 69, NoteNaming::SOLFEGE);
  CHECK(std::strcmp(b, "라4") == 0);
  format_note_name(b, sizeof(b), 73, NoteNaming::SOLFEGE);
  CHECK(std::strcmp(b, "도#5") == 0);
  format_note_name(b, sizeof(b), 60, NoteNaming::SOLFEGE);
  CHECK(std::strcmp(b, "도4") == 0);
  format_note_name(b, sizeof(b), 71, NoteNaming::SOLFEGE);
  CHECK(std::strcmp(b, "시4") == 0);
  // truncation is safe and NUL terminated
  char small[3];
  format_note_name(small, sizeof(small), 73);
  CHECK(small[2] == '\0');
  CHECK(format_note_name(small, 0, 73) == 0);
}

static void test_preprocess() {
  std::printf("preprocess\n");
  // DC is removed, a 440 Hz tone passes with ~unity gain.
  DcBlocker dc;
  dc.configure(16000.0f, 40.0f);
  std::vector<int16_t> in(16000);
  std::vector<float> out(16000);
  for (size_t i = 0; i < in.size(); i++) in[i] = to_i16(0.3 + 0.2 * std::sin(2 * PI * 440.0 * i / 16000.0));
  dc.process(in.data(), out.data(), in.size());
  double mean = 0, peak = 0;
  for (size_t i = 8000; i < out.size(); i++) mean += out[i];
  mean /= 8000;
  for (size_t i = 8000; i < out.size(); i++) peak = std::fmax(peak, std::fabs(out[i]));
  CHECK(std::fabs(mean) < 0.005);
  CHECK_NEAR(peak, 0.2, 0.01);
  // level: full-scale sine = -3.01 dBFS, silence = -120
  std::vector<float> s(1024);
  for (size_t i = 0; i < s.size(); i++) s[i] = (float) std::sin(2 * PI * 500.0 * i / 16000.0);
  CHECK_NEAR(rms_dbfs(s.data(), s.size()), -3.01, 0.1);
  std::vector<float> z(1024, 0.0f);
  CHECK_NEAR(rms_dbfs(z.data(), z.size()), -120.0, 1e-6);
}

static void test_init() {
  std::printf("init / frame sizes\n");
  Yin a, b, c;
  YinConfig c16;
  YinConfig c8;
  c8.sample_rate = 8000.0f;
  CHECK(a.init(c16));
  CHECK(a.frame_size() == 1024);
  CHECK(b.init(c8));
  CHECK(b.frame_size() == 512);
  CHECK_NEAR(b.effective_max_frequency(), 1500.0, 1e-3);  // design 4.4 cap
  CHECK_NEAR(a.effective_max_frequency(), 3000.0, 1e-3);
  YinConfig bad;
  bad.min_frequency = 500.0f;
  bad.max_frequency = 100.0f;
  CHECK(!c.init(bad));
}

static void test_sines(float fs, float f_limit, int midi_lo, const char *label) {
  Analyzer an(fs, 70.0f, f_limit);
  CHECK(an.ok);
  int total = 0, name_ok = 0;
  double max_err = 0;
  int worst_midi = 0;
  for (int m = midi_lo; m <= 110; m++) {
    double f = midi_to_frequency((float) m);
    if (f > f_limit) break;
    // several phases/offsets, plus two amplitudes
    for (int variant = 0; variant < 4; variant++) {
      double phase = variant * 1.3, amp = (variant % 2) ? 0.05 : 0.6;
      YinResult r = an.run([&](size_t i) { return amp * std::sin(2 * PI * f * i / fs + phase); });
      total++;
      if (r.voiced) {
        NoteInfo n = nearest_note(r.frequency);
        double err = 1200.0 * std::log2(r.frequency / f);
        if (n.midi == m) name_ok++;
        else std::printf("  note mismatch %.1f Hz: got %s (%.1f Hz)\n", f, name_of(n.midi).c_str(), r.frequency);
        if (std::fabs(err) > max_err) {
          max_err = std::fabs(err);
          worst_midi = m;
        }
      } else {
        std::printf("  unvoiced at %.1f Hz\n", f);
      }
    }
  }
  std::printf("%s: %d/%d names correct, max error %.2f cents (at %s)\n", label, name_ok, total, max_err,
              name_of(worst_midi).c_str());
  CHECK(name_ok == total);
  if (fs >= 16000.0f) CHECK(max_err <= 10.0);
}

static void test_harmonics() {
  std::printf("harmonic-rich signals (16 kHz)\n");
  const float fs = 16000.0f;
  Analyzer an(fs);
  int bad = 0, total = 0;
  const double f0s[] = {73.4, 110.0, 146.8, 220.0, 329.6, 440.0, 659.3, 880.0, 1174.7};
  for (double f0 : f0s) {
    // sawtooth (band-limited sum of harmonics below Nyquist)
    auto saw = [&](size_t i) {
      double s = 0;
      for (int h = 1; h * f0 < fs / 2 - 100; h++) s += std::sin(2 * PI * f0 * h * i / fs) / h;
      return 0.4 * s;
    };
    // 2nd and 3rd harmonics stronger than the fundamental
    auto strong = [&](size_t i) {
      return 0.12 * std::sin(2 * PI * f0 * i / fs) + 0.45 * std::sin(2 * PI * 2 * f0 * i / fs + 0.5) +
             0.35 * std::sin(2 * PI * 3 * f0 * i / fs + 1.1);
    };
    for (int k = 0; k < 2; k++) {
      YinResult r = an.run(k == 0 ? std::function<double(size_t)>(saw) : std::function<double(size_t)>(strong));
      total++;
      double err = r.voiced ? 1200.0 * std::log2(r.frequency / f0) : 99999.0;
      if (!(std::fabs(err) < 50.0)) {
        bad++;
        std::printf("  octave/pitch error: %s f0=%.1f -> %.1f Hz\n", k == 0 ? "saw" : "strong-h2h3", f0,
                    r.voiced ? r.frequency : 0.0);
      }
    }
  }
  std::printf("  %d/%d correct\n", total - bad, total);
  CHECK(bad == 0);
}

static void test_noise_silence() {
  std::printf("noise / silence\n");
  for (float fs : {16000.0f, 8000.0f}) {
    Analyzer an(fs);
    // silence: digital zero and a tiny dither below the gate
    float level;
    YinResult r = an.run([](size_t) { return 0.0; }, &level);
    CHECK(!r.voiced);
    CHECK(level < -50.0f);
    std::mt19937 rng(1);
    std::normal_distribution<double> nd(0.0, 1.0);
    r = an.run([&](size_t) { return 0.0002 * nd(rng); }, &level);
    CHECK(level < -50.0f);
    // white noise at audible level: unvoiced for every trial
    int voiced = 0;
    for (int t = 0; t < 200; t++) {
      r = an.run([&](size_t) { return 0.1 * nd(rng); }, &level);
      if (r.voiced) voiced++;
    }
    std::printf("  fs=%.0f white noise: %d/200 voiced\n", fs, voiced);
    CHECK(voiced == 0);
    CHECK(level > -50.0f);
  }
}

static void test_snr() {
  std::printf("sine + noise, SNR 10 dB\n");
  const float fs = 16000.0f;
  Analyzer an(fs);
  std::mt19937 rng(7);
  std::normal_distribution<double> nd(0.0, 1.0);
  int total = 0, ok = 0;
  double max_err = 0;
  for (int m = 45; m <= 96; m += 3) {  // A2 .. C7
    double f = midi_to_frequency((float) m);
    const double amp = 0.3;
    const double sigma = amp / std::sqrt(2.0) / std::sqrt(10.0);  // noise RMS = signal RMS / sqrt(10) -> 10 dB
    for (int t = 0; t < 10; t++) {
      YinResult r = an.run([&](size_t i) { return amp * std::sin(2 * PI * f * i / fs + t) + sigma * nd(rng); });
      total++;
      if (r.voiced && nearest_note(r.frequency).midi == m) {
        ok++;
        max_err = std::fmax(max_err, std::fabs(1200.0 * std::log2(r.frequency / f)));
      } else {
        std::printf("  miss at %s (%s)\n", name_of(m).c_str(), r.voiced ? "wrong note" : "unvoiced");
      }
    }
  }
  std::printf("  %d/%d correct, max error %.1f cents\n", ok, total, max_err);
  CHECK(ok == total);
}

static void test_dc_offset() {
  std::printf("sine with DC offset\n");
  Analyzer an(16000.0f);
  YinResult r = an.run([](size_t i) { return 0.25 + 0.3 * std::sin(2 * PI * 440.0 * i / 16000.0); });
  CHECK(r.voiced);
  CHECK(nearest_note(r.frequency).midi == 69);
}

static void test_timing() {
  for (float fs : {16000.0f, 8000.0f}) {
    Analyzer an(fs);
    const size_t n = an.yin.frame_size();
    std::vector<float> frame(n);
    for (size_t i = 0; i < n; i++) frame[i] = 0.3f * std::sin(2.0f * (float) PI * 220.0f * i / fs);
    volatile float sink = 0;
    const int iters = 300;
    auto t0 = std::chrono::steady_clock::now();
    for (int k = 0; k < iters; k++) sink = sink + an.yin.process(frame.data()).frequency;
    auto t1 = std::chrono::steady_clock::now();
    double us = std::chrono::duration<double, std::micro>(t1 - t0).count() / iters;
    std::printf("timing (informational): fs=%.0f N=%zu -> %.1f us/frame on host\n", fs, n, us);
  }
}

int main() {
  test_note_math();
  test_preprocess();
  test_init();
  std::printf("sines 16 kHz\n");
  test_sines(16000.0f, 3000.0f, 38, "16k");
  std::printf("sines 8 kHz\n");
  test_sines(8000.0f, 1500.0f, 38, "8k");
  test_harmonics();
  test_noise_silence();
  test_snr();
  test_dc_offset();
  test_timing();
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed == 0 ? 0 : 1;
}
