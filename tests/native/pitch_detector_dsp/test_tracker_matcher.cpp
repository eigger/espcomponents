// Host tests for NoteTracker and MelodyMatcher (design 9.1, tracking and matching rows).
#include "dsp_melody_matcher.h"
#include "dsp_note.h"
#include "dsp_note_history.h"
#include "dsp_note_tracker.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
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
static const uint32_t HOP_MS = 32;  // analysis frame interval

// ---------------------------------------------------------------------------------------------------------------------
// NoteTracker
// ---------------------------------------------------------------------------------------------------------------------

struct Run {
  NoteTracker tracker;
  std::vector<TrackerEvent> events;
  uint32_t t{0};

  explicit Run(NoteTrackerConfig cfg = NoteTrackerConfig()) { tracker.configure(cfg); }

  void frame(bool voiced, float midi, float level_db = -20.0f) {
    TrackerFrame f;
    f.voiced = voiced;
    f.midi = midi;
    f.level_db = level_db;
    f.t_ms = t;
    t += HOP_MS;
    TrackerEvent out[NoteTracker::MAX_EVENTS_PER_FRAME];
    const size_t n = tracker.update(f, out);
    for (size_t i = 0; i < n; i++)
      events.push_back(out[i]);
  }
  void voiced(float midi, uint32_t ms, float level_db = -20.0f) {
    for (uint32_t i = 0; i < ms / HOP_MS; i++)
      frame(true, midi, level_db);
  }
  void silence(uint32_t ms) {
    for (uint32_t i = 0; i < ms / HOP_MS; i++)
      frame(false, 0.0f, -80.0f);
  }
  int count(TrackerEvent::Type type) const {
    int n = 0;
    for (const TrackerEvent &e : events)
      n += e.type == type;
    return n;
  }
};

static void test_steady_note() {
  std::printf("steady note\n");
  Run r;
  r.voiced(69.0f, 640);
  CHECK(r.count(TrackerEvent::NOTE_ON) == 1);
  CHECK(r.events.size() == 1);
  CHECK(r.events[0].midi == 69);
  CHECK(r.events[0].start_ms == 0);
  CHECK_NEAR(r.events[0].frequency, 440.0, 0.5);
  CHECK_NEAR(r.events[0].cents, 0.0, 0.1);
  CHECK(r.events[0].t_ms >= 100 && r.events[0].t_ms <= 100 + HOP_MS);  // min_note_duration, not instant
  r.silence(32 * 2);                                                     // shorter than release: still on
  CHECK(r.count(TrackerEvent::NOTE_OFF) == 0);
  r.silence(32 * 2);
  CHECK(r.count(TrackerEvent::NOTE_OFF) == 1);
  CHECK(r.events.back().midi == 69);
  CHECK(r.events.back().duration_ms >= 600 && r.events.back().duration_ms <= 640);
}

static void test_short_blip_and_dropout() {
  std::printf("short blip, short dropout\n");
  Run r;
  r.voiced(64.0f, 64);  // 2 frames: below min_note_duration
  r.silence(320);
  CHECK(r.events.empty());

  Run d;
  d.voiced(64.0f, 320);
  d.silence(HOP_MS);  // one unvoiced frame inside a note is bridged
  d.voiced(64.0f, 320);
  d.silence(320);
  CHECK(d.count(TrackerEvent::NOTE_ON) == 1);
  CHECK(d.count(TrackerEvent::NOTE_OFF) == 1);
}

static void test_vibrato() {
  std::printf("vibrato +-30 cent @ 5 Hz\n");
  // Also with the largest tolerated offset between two notes (note centre 50 cent from the next semitone).
  for (float centre : {60.0f, 60.1f, 59.9f}) {
    Run r;
    for (uint32_t t = 0; t < 2000; t += HOP_MS)
      r.frame(true, centre + 0.30f * std::sin(2.0 * PI * 5.0 * t / 1000.0));
    r.silence(320);
    CHECK(r.count(TrackerEvent::NOTE_ON) == 1);
    CHECK(r.count(TrackerEvent::NOTE_OFF) == 1);
    CHECK(r.events[0].midi == 60);
  }
  // voice preset: larger hysteresis, +-45 cent
  NoteTrackerConfig voice;
  voice.min_note_ms = 120;
  voice.hysteresis_cents = 60.0f;
  Run v(voice);
  for (uint32_t t = 0; t < 2000; t += HOP_MS)
    v.frame(true, 60.0f + 0.45f * std::sin(2.0 * PI * 5.5 * t / 1000.0));
  v.silence(320);
  CHECK(v.count(TrackerEvent::NOTE_ON) == 1);
}

static void test_octave_glitch() {
  std::printf("one-frame octave error\n");
  Run r;
  r.voiced(67.0f, 320);
  r.frame(true, 79.0f);
  r.voiced(67.0f, 320);
  r.frame(true, 55.0f);
  r.voiced(67.0f, 320);
  r.silence(320);
  CHECK(r.count(TrackerEvent::NOTE_ON) == 1);
  CHECK(r.count(TrackerEvent::NOTE_OFF) == 1);
}

static void test_note_change_and_glide() {
  std::printf("note change, glide\n");
  Run r;
  r.voiced(60.0f, 320);
  r.voiced(62.0f, 320);
  r.silence(320);
  CHECK(r.events.size() == 4);
  CHECK(r.events[0].type == TrackerEvent::NOTE_ON && r.events[0].midi == 60);
  CHECK(r.events[1].type == TrackerEvent::NOTE_OFF && r.events[1].midi == 60);
  CHECK(r.events[2].type == TrackerEvent::NOTE_ON && r.events[2].midi == 62);
  CHECK(r.events[3].type == TrackerEvent::NOTE_OFF && r.events[3].midi == 62);
  CHECK(r.events[1].t_ms == r.events[2].t_ms);  // old note ends when the new one is confirmed

  // Glide C4 -> G4 over 160 ms: the semitones in between are not stable for min_note_duration.
  Run g;
  g.voiced(60.0f, 320);
  const int steps = 160 / HOP_MS;
  for (int i = 1; i <= steps; i++)
    g.frame(true, 60.0f + 7.0f * i / steps);
  g.voiced(67.0f, 320);
  g.silence(320);
  int ons = 0;
  for (const TrackerEvent &e : g.events) {
    if (e.type == TrackerEvent::NOTE_ON) {
      ons++;
      CHECK(e.midi == 60 || e.midi == 67);
    }
  }
  CHECK(ons == 2);

  // Glide from silence into a note (a rising whistle start) does not report the lower notes.
  Run s;
  const int rise = 160 / HOP_MS;
  for (int i = 0; i < rise; i++)
    s.frame(true, 62.0f + 5.0f * i / rise);
  s.voiced(67.0f, 320);
  s.silence(320);
  CHECK(s.count(TrackerEvent::NOTE_ON) == 1);
  CHECK(s.events[0].midi == 67);
}

static void test_repeated_note() {
  std::printf("same note repeated\n");
  Run r;
  r.voiced(62.0f, 320, -20.0f);
  r.voiced(62.0f, 96, -38.0f);  // level dip, pitch still detected
  r.voiced(62.0f, 320, -20.0f);
  r.silence(320);
  CHECK(r.count(TrackerEvent::NOTE_ON) == 2);
  CHECK(r.count(TrackerEvent::NOTE_OFF) == 2);
  CHECK(r.events[0].midi == 62 && r.events[2].midi == 62);

  Run small;  // 3 dB wobble is not a new note
  small.voiced(62.0f, 320, -20.0f);
  small.voiced(62.0f, 96, -23.0f);
  small.voiced(62.0f, 320, -20.0f);
  small.silence(320);
  CHECK(small.count(TrackerEvent::NOTE_ON) == 1);

  Run gap;  // unvoiced gap longer than release: two notes without needing the level rule
  gap.voiced(62.0f, 320);
  gap.silence(160);
  gap.voiced(62.0f, 320);
  gap.silence(320);
  CHECK(gap.count(TrackerEvent::NOTE_ON) == 2);
  CHECK(gap.count(TrackerEvent::NOTE_OFF) == 2);

  Run decay;  // natural decay without a rise stays one note
  float lvl = -10.0f;
  for (int i = 0; i < 40; i++, lvl -= 1.0f)
    decay.frame(true, 62.0f, lvl);
  decay.silence(320);
  CHECK(decay.count(TrackerEvent::NOTE_ON) == 1);
}

static void test_tracker_flush() {
  std::printf("flush\n");
  Run r;
  r.voiced(60.0f, 320);
  TrackerEvent out[NoteTracker::MAX_EVENTS_PER_FRAME];
  CHECK(r.tracker.flush(r.t, out) == 1);
  CHECK(out[0].type == TrackerEvent::NOTE_OFF && out[0].midi == 60);
  CHECK(out[0].duration_ms >= 250);
  CHECK(!r.tracker.note_active());
  CHECK(r.tracker.flush(r.t, out) == 0);
}

static void test_tracker_reset() {
  std::printf("reset\n");
  Run r;
  r.voiced(60.0f, 320);
  CHECK(r.tracker.note_active());
  r.tracker.reset();
  CHECK(!r.tracker.note_active());
  CHECK(r.tracker.current_midi() == -1);
}

// ---------------------------------------------------------------------------------------------------------------------
// MelodyMatcher
// ---------------------------------------------------------------------------------------------------------------------

struct Matcher {
  MelodyMatcher m;
  uint32_t t{1000};
  std::vector<size_t> hit;

  size_t add(std::vector<int> notes, MatchMode mode = MatchMode::RELATIVE, int tol = 0, bool merge = true,
             uint32_t gap = 2000, uint32_t cooldown = 3000) {
    MelodyPattern p;
    p.notes = notes;
    p.mode = mode;
    p.tolerance = tol;
    p.merge_repeats = merge;
    p.max_gap_ms = gap;
    p.cooldown_ms = cooldown;
    return m.add_pattern(p);
  }
  // Plays notes `step` ms apart (start to start), each sounding for `hold` ms; returns the number of pattern hits.
  int play(const std::vector<int> &notes, uint32_t step = 300, uint32_t hold = 200) {
    int hits = 0;
    for (int n : notes) {
      m.on_note(n, t, hit);
      hits += static_cast<int>(hit.size());
      m.on_note_end(t + hold);
      t += step;
    }
    return hits;
  }
  // One note held for `hold` ms, followed by `silence` ms of silence.
  int note(int n, uint32_t hold, uint32_t silence) {
    m.on_note(n, t, hit);
    const int hits = static_cast<int>(hit.size());
    m.on_note_end(t + hold);
    t += hold + silence;
    return hits;
  }
  void wait(uint32_t ms) { t += ms; }
};

static const std::vector<int> EDCDE = {64, 62, 60, 62, 64};
static std::vector<int> shifted(std::vector<int> v, int by) {
  for (int &x : v)
    x += by;
  return v;
}

static void test_modes() {
  std::printf("match modes\n");
  {
    Matcher a;  // relative: any key and octave, wrong interval does not match
    a.add(EDCDE, MatchMode::RELATIVE);
    CHECK(a.play(EDCDE) == 1);
    a.wait(5000);
    CHECK(a.play(shifted(EDCDE, 3)) == 1);
    a.wait(5000);
    CHECK(a.play(shifted(EDCDE, -24)) == 1);
    a.wait(5000);
    CHECK(a.play({64, 62, 60, 62, 65}) == 0);
  }
  {
    Matcher a;  // pitch_class: transposed melody does not match, octave jumps do
    a.add(EDCDE, MatchMode::PITCH_CLASS);
    CHECK(a.play(shifted(EDCDE, 3)) == 0);
    a.wait(5000);
    CHECK(a.play({76, 62, 72, 74, 64}) == 1);  // E5 D4 C5 D5 E4
    a.wait(5000);
    CHECK(a.play(EDCDE) == 1);
  }
  {
    Matcher a;  // absolute: octave matters
    a.add(EDCDE, MatchMode::ABSOLUTE);
    CHECK(a.play(shifted(EDCDE, 12)) == 0);
    a.wait(5000);
    CHECK(a.play(shifted(EDCDE, 1)) == 0);
    a.wait(5000);
    CHECK(a.play(EDCDE) == 1);
  }
}

static void test_tolerance() {
  std::printf("tolerance\n");
  {
    Matcher a;
    a.add(EDCDE, MatchMode::RELATIVE, 1);
    CHECK(a.play({64, 62, 60, 62, 65}) == 1);  // last interval +3 instead of +2
    a.wait(5000);
    CHECK(a.play({64, 62, 60, 62, 66}) == 0);  // +4
  }
  {
    Matcher a;
    a.add(EDCDE, MatchMode::ABSOLUTE, 1);
    CHECK(a.play({65, 61, 60, 63, 64}) == 1);
    a.wait(5000);
    CHECK(a.play({66, 62, 60, 62, 64}) == 0);
  }
  {
    Matcher a;  // pitch class tolerance wraps around the octave (B and C are 1 apart)
    a.add({59, 62, 64}, MatchMode::PITCH_CLASS, 1);
    CHECK(a.play({60, 62, 64}) == 1);
  }
}

static void test_merge_repeats() {
  std::printf("merge_repeats\n");
  const std::vector<int> pat = {64, 62, 60, 62, 64, 64, 64};  // E D C D E E E
  {
    Matcher a;
    a.add(pat);  // merged: E D C D E
    CHECK(a.play(pat) == 1);
    a.wait(5000);
    CHECK(a.play({64, 64, 62, 62, 60, 62, 64, 64}) == 1);  // repeats anywhere in the input are merged
    a.wait(5000);
    CHECK(a.play({64, 62, 60, 62, 64}) == 1);              // and the repeats may be missing
  }
  {
    Matcher a;  // an extra repeat after the match does not fire again
    a.add(EDCDE, MatchMode::RELATIVE, 0, true, 2000, 0);
    CHECK(a.play(EDCDE) == 1);
    CHECK(a.play({64, 64}) == 0);
  }
  {
    Matcher a;  // merge off: exact count of repeats
    a.add(pat, MatchMode::RELATIVE, 0, false);
    CHECK(a.play({64, 62, 60, 62, 64, 64}) == 0);
    a.wait(5000);
    CHECK(a.play(pat) == 1);
  }
}

static void test_gap_cooldown_suffix() {
  std::printf("max_gap, cooldown, suffix, reset\n");
  {
    Matcher a;  // max_gap
    a.add(EDCDE);
    CHECK(a.play({64, 62, 60}) == 0);
    a.wait(2500 - 100);  // 2.5 s of silence after the C (it ended 100 ms before the next step)
    CHECK(a.play({62, 64}) == 0);  // history was cleared
    a.wait(5000);
    CHECK(a.play({64, 62, 60}) == 0);
    a.wait(1700 - 100);            // 1.7 s of silence: still inside max_gap
    CHECK(a.play({62, 64}) == 1);
  }
  {
    Matcher a;  // max_gap is the silence between notes: a long held note does not break the match
    a.add(EDCDE);
    int hits = 0;
    hits += a.note(64, 200, 300);
    hits += a.note(62, 200, 300);
    hits += a.note(60, 3000, 300);  // held for 3 s (> max_gap 2 s)
    hits += a.note(62, 200, 300);
    hits += a.note(64, 200, 300);
    CHECK(hits == 1);
    a.wait(5000);
    hits = 0;  // 2.5 s of silence inside the pattern still clears it
    hits += a.note(64, 200, 300);
    hits += a.note(62, 200, 300);
    hits += a.note(60, 200, 2500);
    hits += a.note(62, 200, 300);
    hits += a.note(64, 200, 300);
    CHECK(hits == 0);
  }
  {
    Matcher a;  // a note replaced directly by the next one (no on_note_end) leaves no silence
    a.add(EDCDE);
    int hits = 0;
    for (int n : EDCDE) {
      a.m.on_note(n, a.t, a.hit);
      hits += static_cast<int>(a.hit.size());
      a.t += 3000;  // 3 s between starts, never silent
    }
    CHECK(hits == 1);
  }
  {
    Matcher a;  // per pattern max_gap
    a.add(EDCDE, MatchMode::RELATIVE, 0, true, 500);
    a.add(EDCDE, MatchMode::RELATIVE, 0, true, 2000);
    const int hits = a.play(EDCDE, 800);
    CHECK(hits == 1);
    CHECK(a.hit.size() == 1 && a.hit[0] == 1);
  }
  {
    Matcher a;  // cooldown
    a.add(EDCDE);
    CHECK(a.play(EDCDE) == 1);
    CHECK(a.play(EDCDE) == 0);  // about 1.5 s later: in cooldown (3 s)
    a.wait(3000);
    CHECK(a.play(EDCDE) == 1);
  }
  {
    Matcher a;  // unrelated notes before the pattern
    a.add(EDCDE);
    CHECK(a.play({50, 55, 71, 40}) == 0);
    CHECK(a.play(EDCDE) == 1);
  }
  {
    Matcher a;  // reset clears the history and the cooldown
    a.add(EDCDE);
    CHECK(a.play({64, 62, 60, 62}) == 0);
    a.m.reset();
    CHECK(a.play({64}) == 0);
    a.m.reset();
    CHECK(a.play(EDCDE) == 1);
    a.m.reset();
    CHECK(a.play(EDCDE) == 1);  // cooldown cleared as well
  }
  {
    Matcher a;  // two patterns can both be active; indices are reported
    a.add(EDCDE);
    a.add({60, 62, 64}, MatchMode::ABSOLUTE);
    CHECK(a.play({60, 62, 64}) == 1);
    CHECK(a.hit.size() == 1 && a.hit[0] == 1);
    a.wait(5000);
    CHECK(a.play(EDCDE) == 2);  // E D C D E contains C D E as well
    CHECK(a.hit.size() == 2 && a.hit[0] == 0 && a.hit[1] == 1);  // both fired on the last note
  }
  {
    Matcher a;  // long history wraps the ring buffer
    a.add(EDCDE);
    std::vector<int> lead(70, 30);
    for (size_t i = 0; i < lead.size(); i++)
      lead[i] = 30 + (i % 2) * 5;
    CHECK(a.play(lead) == 0);
    CHECK(a.play(EDCDE) == 1);
  }
}

static void test_note_history() {
  NoteHistory h;
  h.set_max_gap(1000);
  h.append(60, 0);
  h.on_note_end(3000);
  h.append(62, 4000);  // Exactly at the limit, including after a long held note.
  h.append(64, 6000);  // Direct replacement without silence.
  h.on_note_end(6500);
  CHECK(h.size() == 3 && h[0] == 60 && h[2] == 64);
  h.append(65, 7501);
  CHECK(h.size() == 1 && h[0] == 65);
  h.on_note_end(8000);
  h.set_max_gap(2000);
  h.append(67, 9500);
  CHECK(h.size() == 2);
  h.restart();
  CHECK(h.size() == 2);
  h.append(69, 0);
  CHECK(h.size() == 1 && h[0] == 69);
  h.on_note_end(UINT32_MAX - 100);
  h.append(71, 100);
  CHECK(h.size() == 2);
  h.clear();
  CHECK(h.size() == 0);
  h.set_max_gap(0);
  for (int i = 0; i < 20; i++) {
    h.append(i, i * 10000);
    h.on_note_end(i * 10000 + 500);
  }
  CHECK(h.size() == 16 && h[0] == 4 && h[15] == 19);
}

int main() {
  test_note_history();
  test_steady_note();
  test_short_blip_and_dropout();
  test_vibrato();
  test_octave_glitch();
  test_note_change_and_glide();
  test_repeated_note();
  test_tracker_flush();
  test_tracker_reset();
  test_modes();
  test_tolerance();
  test_merge_repeats();
  test_gap_cooldown_suffix();
  std::printf("%d/%d checks passed\n", g_checks - g_failed, g_checks);
  return g_failed ? 1 : 0;
}
