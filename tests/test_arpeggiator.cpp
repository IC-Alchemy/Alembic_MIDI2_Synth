// Arpeggiator: pattern order, octave range, latch, Euclidean rhythm, chance,
// accent, ratchet and the 0..127 note range.
#include <initializer_list>
#include <set>
#include <string>
#include <vector>

#include "core/arpeggiator.h"
#include "test_main.h"

namespace arp = alembic::arp;

namespace {

arp::Arp chordOf(arp::Pattern p, int octaves, std::initializer_list<int> notes, float velocity = 0.8f) {
  arp::Arp a;
  arp::Settings s;
  s.pattern = p;
  s.octaves = uint8_t(octaves);
  a.setSettings(s);
  for (int n : notes) a.keyDown(uint8_t(n), velocity);
  return a;
}

// The first note of each of the next `steps` grid steps (-1 for a rest).
std::vector<int> run(arp::Arp& a, int steps) {
  std::vector<int> out;
  for (int i = 0; i < steps; ++i) {
    const arp::Step st = a.next();
    out.push_back(st.count > 0 ? st.notes[0] : -1);
  }
  return out;
}

using V = std::vector<int>;

bool near(float a, float b) { return (a > b ? a - b : b - a) < 1e-5f; }

}  // namespace

TEST(arp_up_climbs_the_octave_range) {
  arp::Arp a = chordOf(arp::Pattern::Up, 2, {67, 60, 64});
  CHECK((run(a, 13) == V{60, 64, 67, 72, 76, 79, 60, 64, 67, 72, 76, 79, 60}));
}

TEST(arp_down_descends_from_the_top_octave) {
  arp::Arp a = chordOf(arp::Pattern::Down, 2, {60, 64, 67});
  CHECK((run(a, 7) == V{79, 76, 72, 67, 64, 60, 79}));
}

TEST(arp_updown_does_not_repeat_the_turning_points) {
  arp::Arp a = chordOf(arp::Pattern::UpDown, 2, {60, 64, 67});
  CHECK((run(a, 11) == V{60, 64, 67, 72, 76, 79, 76, 72, 67, 64, 60}));
}

TEST(arp_downup_does_not_repeat_the_turning_points) {
  arp::Arp a = chordOf(arp::Pattern::DownUp, 2, {60, 64, 67});
  CHECK((run(a, 11) == V{79, 76, 72, 67, 64, 60, 64, 67, 72, 76, 79}));
}

TEST(arp_single_note_repeats_in_every_pattern) {
  for (int p = 0; p < arp::kPatternCount; ++p) {
    arp::Arp a = chordOf(arp::Pattern(p), 1, {64});
    CHECK_MSG((run(a, 4) == V{64, 64, 64, 64}), "pattern %d", p);
  }
}

TEST(arp_order_follows_press_order) {
  arp::Arp a = chordOf(arp::Pattern::Order, 1, {67, 60, 64});
  CHECK((run(a, 4) == V{67, 60, 64, 67}));
  // The octave range repeats the chord in the order it was played.
  arp::Arp b = chordOf(arp::Pattern::Order, 2, {67, 60, 64});
  CHECK((run(b, 7) == V{67, 60, 64, 79, 72, 76, 67}));
  // Releasing a key drops it from the order too.
  b.keyUp(60);
  CHECK(b.keyCount() == 2 && !b.held(60));
  b.restart();
  CHECK((run(b, 5) == V{67, 64, 79, 76, 67}));
}

TEST(arp_chord_pattern_returns_all_notes) {
  arp::Arp a = chordOf(arp::Pattern::Chord, 2, {67, 60, 64}, 0.5f);
  const arp::Step s0 = a.next();
  CHECK(s0.count == 3);
  CHECK(s0.notes[0] == 60 && s0.notes[1] == 64 && s0.notes[2] == 67);
  CHECK(s0.velocity[0] == 0.5f && s0.velocity[2] == 0.5f);
  // One octave up per pass through the range, then round again.
  const arp::Step s1 = a.next();
  CHECK(s1.count == 3 && s1.notes[0] == 72 && s1.notes[1] == 76 && s1.notes[2] == 79);
  const arp::Step s2 = a.next();
  CHECK(s2.count == 3 && s2.notes[0] == 60);
}

TEST(arp_chord_pattern_caps_at_max_chord) {
  arp::Arp a = chordOf(arp::Pattern::Chord, 1, {40, 42, 44, 46, 48, 50, 52, 54, 56, 58});
  const arp::Step s = a.next();
  CHECK(s.count == arp::kMaxChord);
  CHECK(s.notes[0] == 40 && s.notes[arp::kMaxChord - 1] == 54);
}

TEST(arp_converge_alternates_low_and_high) {
  arp::Arp a = chordOf(arp::Pattern::Converge, 1, {60, 64, 67, 71});
  CHECK((run(a, 5) == V{60, 71, 64, 67, 60}));
}

TEST(arp_diverge_is_converge_backwards) {
  arp::Arp a = chordOf(arp::Pattern::Diverge, 1, {60, 64, 67, 71});
  CHECK((run(a, 5) == V{67, 64, 71, 60, 67}));
}

TEST(arp_thumb_and_pinky_patterns) {
  const std::initializer_list<int> chord{60, 64, 67, 71};
  arp::Arp tu = chordOf(arp::Pattern::ThumbUp, 1, chord);
  CHECK((run(tu, 7) == V{60, 64, 60, 67, 60, 71, 60}));
  arp::Arp pu = chordOf(arp::Pattern::PinkyUp, 1, chord);
  CHECK((run(pu, 7) == V{60, 71, 64, 71, 67, 71, 60}));
  arp::Arp td = chordOf(arp::Pattern::ThumbDown, 1, chord);
  CHECK((run(td, 7) == V{60, 71, 60, 67, 60, 64, 60}));
  arp::Arp pd = chordOf(arp::Pattern::PinkyDown, 1, chord);
  CHECK((run(pd, 7) == V{67, 71, 64, 71, 60, 71, 67}));
}

TEST(arp_random_stays_in_the_chord_and_visits_every_note) {
  arp::Arp a = chordOf(arp::Pattern::Random, 2, {60, 64, 67});
  std::set<int> seen;
  for (int n : run(a, 300)) {
    CHECK(n == 60 || n == 64 || n == 67 || n == 72 || n == 76 || n == 79);
    seen.insert(n);
  }
  CHECK(seen.size() == 6);
}

TEST(arp_shuffle_replays_one_permutation_until_the_chord_changes) {
  arp::Arp a = chordOf(arp::Pattern::Shuffle, 1, {60, 62, 64, 65});
  const V first = run(a, 4);
  CHECK((std::set<int>(first.begin(), first.end()) == std::set<int>{60, 62, 64, 65}));
  CHECK(run(a, 4) == first);
  CHECK(run(a, 4) == first);
  // A new key deals a new riff over the bigger list.
  a.keyDown(67, 0.8f);
  const V second = run(a, 5);
  CHECK((std::set<int>(second.begin(), second.end()) == std::set<int>{60, 62, 64, 65, 67}));
  CHECK(run(a, 5) == second);
}

TEST(arp_drunk_moves_one_place_at_a_time) {
  arp::Arp a = chordOf(arp::Pattern::Drunk, 1, {60, 62, 64, 65, 67});
  const V notes = run(a, 200);
  CHECK(notes[0] == 60);
  const V chord{60, 62, 64, 65, 67};
  for (size_t i = 1; i < notes.size(); ++i) {
    int from = -1, to = -1;
    for (int k = 0; k < 5; ++k) {
      if (chord[size_t(k)] == notes[i - 1]) from = k;
      if (chord[size_t(k)] == notes[i]) to = k;
    }
    CHECK_MSG(from >= 0 && to >= 0 && (from - to == 1 || to - from == 1), "step %d", int(i));
  }
}

TEST(arp_pattern_names) {
  CHECK(std::string(arp::patternName(arp::Pattern::Up)) == "Up");
  CHECK(std::string(arp::patternName(arp::Pattern::Down)) == "Down");
  CHECK(std::string(arp::patternName(arp::Pattern::UpDown)) == "Up-Down");
  CHECK(std::string(arp::patternName(arp::Pattern::DownUp)) == "Down-Up");
  CHECK(std::string(arp::patternName(arp::Pattern::Random)) == "Random");
  CHECK(std::string(arp::patternName(arp::Pattern::Order)) == "Order");
  CHECK(std::string(arp::patternName(arp::Pattern::Chord)) == "Chord");
  CHECK(std::string(arp::patternName(arp::Pattern::Converge)) == "Converge");
  CHECK(std::string(arp::patternName(arp::Pattern::Diverge)) == "Diverge");
  CHECK(std::string(arp::patternName(arp::Pattern::ThumbUp)) == "Thumb Up");
  CHECK(std::string(arp::patternName(arp::Pattern::PinkyUp)) == "Pinky Up");
  CHECK(std::string(arp::patternName(arp::Pattern::ThumbDown)) == "Thumb Down");
  CHECK(std::string(arp::patternName(arp::Pattern::PinkyDown)) == "Pinky Down");
  CHECK(std::string(arp::patternName(arp::Pattern::Shuffle)) == "Shuffle");
  CHECK(std::string(arp::patternName(arp::Pattern::Drunk)) == "Drunk");
  static_assert(arp::kPatternCount == 15, "every pattern is named above");
}

// --- Keys, latch -------------------------------------------------------------

TEST(arp_keys_stay_sorted_and_velocity_updates_in_place) {
  arp::Arp a;
  a.keyDown(67, 0.3f);
  a.keyDown(60, 0.6f);
  a.keyDown(64, 0.9f);
  CHECK(a.keyCount() == 3 && !a.empty());
  CHECK(a.held(60) && a.held(64) && a.held(67) && !a.held(61));
  // A key already held only changes its velocity; the chord keeps its size.
  a.keyDown(60, 0.2f);
  CHECK(a.keyCount() == 3);
  const arp::Step s = a.next();
  CHECK(s.count == 1 && s.notes[0] == 60 && s.velocity[0] == 0.2f);
  a.keyUp(60);
  a.keyUp(64);
  a.keyUp(67);
  CHECK(a.empty());
}

TEST(arp_latch_keeps_notes_and_a_fresh_press_replaces_the_chord) {
  arp::Arp a;
  arp::Settings s;
  s.latch = true;
  a.setSettings(s);
  a.keyDown(60, 0.8f);
  a.keyDown(64, 0.8f);
  a.keyUp(60);
  a.keyUp(64);
  CHECK(a.keyCount() == 2 && a.held(60) && a.held(64));  // fingers up, chord stays
  CHECK(run(a, 3) == (V{60, 64, 60}));

  a.keyDown(67, 0.8f);  // no finger down: a new chord
  CHECK(a.keyCount() == 1 && a.held(67) && !a.held(60));
  a.keyDown(71, 0.8f);  // a finger is down: joins the chord
  CHECK(a.keyCount() == 2 && a.held(67) && a.held(71));

  a.releaseAll();  // latched keys survive
  CHECK(a.keyCount() == 2);
  a.keyDown(50, 0.8f);
  CHECK(a.keyCount() == 1 && a.held(50));

  a.clear();  // forgets latched keys too
  CHECK(a.empty());
}

TEST(arp_latch_off_lets_go_of_latched_keys_but_not_held_ones) {
  arp::Arp a;
  arp::Settings s;
  s.latch = true;
  a.setSettings(s);
  a.keyDown(60, 0.8f);
  a.keyDown(64, 0.8f);
  a.keyUp(60);  // 60 latched, 64 still down
  s.latch = false;
  a.setSettings(s);
  CHECK(a.keyCount() == 1 && a.held(64) && !a.held(60));
  a.keyUp(64);
  CHECK(a.empty());
}

TEST(arp_without_latch_keys_leave_the_chord_on_release) {
  arp::Arp a;
  a.keyDown(60, 0.8f);
  a.keyDown(64, 0.8f);
  a.keyUp(60);
  CHECK(a.keyCount() == 1 && !a.held(60));
  a.keyDown(67, 0.8f);  // joins; nothing is "fresh" without latch
  CHECK(a.keyCount() == 2);
  a.releaseAll();
  CHECK(a.empty());
  a.keyUp(64);  // stray release: harmless
  CHECK(a.empty());
}

TEST(arp_chord_holds_at_most_max_keys_and_the_newest_press_wins) {
  arp::Arp a;
  for (int n = 40; n < 40 + arp::kMaxKeys + 4; ++n) a.keyDown(uint8_t(n), 0.8f);
  CHECK(a.keyCount() == arp::kMaxKeys);
  CHECK(a.held(uint8_t(40 + arp::kMaxKeys + 3)) && !a.held(40));
  a.keyDown(200, 0.8f);  // not a MIDI note
  CHECK(a.keyCount() == arp::kMaxKeys && !a.held(200));
}

// --- Euclidean rhythm ----------------------------------------------------------

namespace {
std::string rhythmString(int hits, int length, int rotation, int steps = -1) {
  std::string s;
  for (int i = 0; i < (steps < 0 ? length : steps); ++i)
    s += arp::rhythmHit(uint32_t(i), uint8_t(hits), uint8_t(length), uint8_t(rotation)) ? 'x' : '.';
  return s;
}
}  // namespace

TEST(arp_euclid_three_over_eight_is_the_classic_pattern) {
  CHECK(rhythmString(3, 8, 0) == "x..x..x.");
  CHECK(rhythmString(3, 8, 0, 16) == "x..x..x.x..x..x.");  // any step wraps into the length
  CHECK(rhythmString(8, 8, 0) == "xxxxxxxx");
  CHECK(rhythmString(12, 8, 0) == "xxxxxxxx");  // hits >= length: every step
  CHECK(rhythmString(0, 8, 0) == "........");
  CHECK(rhythmString(4, 8, 0) == "x.x.x.x.");
  CHECK(!arp::rhythmHit(0, 3, 0, 0));  // a zero-length grid never hits
}

TEST(arp_euclid_rotation_shifts_the_pattern_later) {
  CHECK(rhythmString(3, 8, 1) == ".x..x..x");
  CHECK(rhythmString(3, 8, 2) == "x.x..x..");
  CHECK(rhythmString(3, 8, 3) == ".x.x..x.");
  // Rotating by the whole length changes nothing.
  CHECK(rhythmString(3, 8, 8) == rhythmString(3, 8, 0));
}

TEST(arp_euclid_plays_exactly_the_requested_hits) {
  for (int length = 1; length <= arp::kMaxRhythm; ++length)
    for (int hits = 0; hits <= length; ++hits)
      for (int rotation = 0; rotation < length; ++rotation) {
        int n = 0;
        for (int i = 0; i < length; ++i) n += arp::rhythmHit(uint32_t(i), uint8_t(hits), uint8_t(length), uint8_t(rotation));
        CHECK_MSG(n == hits, "%d over %d rotated %d: %d hits", hits, length, rotation, n);
        // The rotated first hit is always there when anything plays.
        CHECK(hits == 0 || arp::rhythmHit(uint32_t(rotation), uint8_t(hits), uint8_t(length), uint8_t(rotation)));
      }
}

TEST(arp_rhythm_gates_the_steps) {
  arp::Arp a;
  arp::Settings s;
  s.hits = 3;
  s.length = 8;
  a.setSettings(s);
  a.keyDown(60, 0.8f);
  CHECK((run(a, 8) == V{60, -1, -1, 60, -1, -1, 60, -1}));
  CHECK((run(a, 8) == V{60, -1, -1, 60, -1, -1, 60, -1}));  // loops
}

// --- Chance, accent, ratchet ---------------------------------------------------

TEST(arp_chance_zero_still_plays_the_rotated_first_hit) {
  arp::Arp a;
  arp::Settings s;
  s.hits = 3;
  s.length = 8;
  s.rotation = 2;  // hits on steps 2, 5 and 0; step 2 is the first
  s.chance = 0.f;
  a.setSettings(s);
  a.keyDown(60, 0.8f);
  CHECK((run(a, 8) == V{-1, -1, 60, -1, -1, -1, -1, -1}));

  s.rotation = 0;
  a.setSettings(s);
  a.restart();
  CHECK((run(a, 8) == V{60, -1, -1, -1, -1, -1, -1, -1}));
}

TEST(arp_chance_thins_the_other_hits) {
  arp::Arp a;
  arp::Settings s;
  s.chance = 0.5f;
  a.setSettings(s);
  a.keyDown(60, 0.8f);
  int played = 0;
  const int total = 800;
  for (int i = 0; i < total; ++i) played += a.next().count;
  // Step 0 of every 8 is the anchor and always plays; the rest play about half the time.
  const int expected = total / 8 + (total - total / 8) / 2;
  CHECK_MSG(played > expected - 60 && played < expected + 60, "played %d, expected about %d", played, expected);
}

TEST(arp_chance_skip_does_not_advance_the_pattern) {
  arp::Arp a = chordOf(arp::Pattern::Up, 1, {60, 64, 67});
  arp::Settings s = a.settings();
  s.chance = 0.5f;
  a.setSettings(s);
  // Whatever plays still walks 60 64 67 in order: skipped hits leave the position alone.
  V played;
  for (int i = 0; i < 400; ++i) {
    const arp::Step st = a.next();
    if (st.count) played.push_back(st.notes[0]);
  }
  CHECK(played.size() > 100);
  for (size_t i = 0; i < played.size(); ++i) CHECK(played[i] == (V{60, 64, 67})[i % 3]);
}

TEST(arp_accent_softens_every_hit_but_the_rotated_first) {
  arp::Arp a;
  arp::Settings s;
  s.accent = 0.5f;
  s.rotation = 1;  // anchor on step 1
  a.setSettings(s);
  a.keyDown(60, 0.8f);
  const arp::Step s0 = a.next();  // step 0: not the anchor
  const arp::Step s1 = a.next();  // step 1: the anchor
  const arp::Step s2 = a.next();
  CHECK(near(s0.velocity[0], 0.4f));
  CHECK(near(s1.velocity[0], 0.8f));
  CHECK(near(s2.velocity[0], 0.4f));
}

TEST(arp_accent_zero_leaves_velocity_alone) {
  arp::Arp a;
  a.keyDown(60, 0.7f);
  for (int i = 0; i < 8; ++i) CHECK(a.next().velocity[0] == 0.7f);
}

TEST(arp_ratchet_reports_repeats) {
  arp::Arp a;
  arp::Settings s;
  s.ratchet = 3;
  a.setSettings(s);
  a.keyDown(60, 0.8f);
  CHECK(a.next().ratchet == 3);

  s.ratchetChance = 0.f;
  a.setSettings(s);
  CHECK(a.next().ratchet == 1);

  s.ratchet = 1;
  s.ratchetChance = 1.f;
  a.setSettings(s);
  CHECK(a.next().ratchet == 1);

  s.ratchet = 4;
  s.ratchetChance = 0.5f;
  a.setSettings(s);
  int ratchets = 0, singles = 0;
  for (int i = 0; i < 400; ++i) {
    const int r = a.next().ratchet;
    CHECK(r == 1 || r == 4);
    (r == 4 ? ratchets : singles)++;
  }
  CHECK(ratchets > 120 && singles > 120);
}

TEST(arp_a_rest_has_no_ratchet) {
  arp::Arp a;
  arp::Settings s;
  s.hits = 1;
  s.ratchet = 4;
  a.setSettings(s);
  a.keyDown(60, 0.8f);
  CHECK(a.next().ratchet == 4);
  const arp::Step rest = a.next();
  CHECK(rest.count == 0 && rest.ratchet == 1);
}

// --- Empty chord, chord changes, settings --------------------------------------

TEST(arp_empty_chord_rests) {
  arp::Arp a;
  for (int i = 0; i < 5; ++i) CHECK(a.next().count == 0);
  a.keyDown(60, 0.8f);
  CHECK(a.next().count == 1);
  a.keyUp(60);
  CHECK(a.empty());
  const arp::Step s = a.next();
  CHECK(s.count == 0 && s.ratchet == 1);
}

TEST(arp_never_emits_notes_above_127) {
  for (int p = 0; p < arp::kPatternCount; ++p) {
    arp::Arp a = chordOf(arp::Pattern(p), arp::kMaxOctaves, {100, 120, 127});
    for (int i = 0; i < 200; ++i) {
      const arp::Step s = a.next();
      CHECK_MSG(s.count >= 1, "pattern %d step %d rested", p, i);
      for (int k = 0; k < s.count; ++k) CHECK_MSG(s.notes[size_t(k)] <= 127, "pattern %d note %d", p, s.notes[size_t(k)]);
    }
  }
}

TEST(arp_octave_expansion_skips_notes_past_the_top) {
  // 127 + 12, 110 + 24 and 127 + 24 do not exist: the range ends at 127 instead of clamping.
  arp::Arp up = chordOf(arp::Pattern::Up, 3, {110, 127});
  CHECK((run(up, 6) == V{110, 127, 122, 110, 127, 122}));
  arp::Arp down = chordOf(arp::Pattern::Down, 3, {110, 127});
  CHECK((run(down, 4) == V{122, 127, 110, 122}));
}

TEST(arp_chord_pattern_drops_notes_past_the_top_and_wraps_the_range) {
  arp::Arp a = chordOf(arp::Pattern::Chord, arp::kMaxOctaves, {100, 127});
  const arp::Step s0 = a.next();
  CHECK(s0.count == 2 && s0.notes[0] == 100 && s0.notes[1] == 127);
  const arp::Step s1 = a.next();
  CHECK(s1.count == 1 && s1.notes[0] == 112);
  const arp::Step s2 = a.next();
  CHECK(s2.count == 1 && s2.notes[0] == 124);
  CHECK(a.next().count == 2);  // octave 3 would put 100 at 136: round again
}

TEST(arp_chord_changes_wrap_the_position_safely) {
  arp::Arp a = chordOf(arp::Pattern::Up, 2, {60, 62, 64, 65});
  run(a, 7);  // the position is deep into the two-octave list
  a.keyUp(62);
  a.keyUp(64);
  a.keyUp(65);  // only 60 is left: a list of two
  for (int i = 0; i < 8; ++i) {
    const arp::Step s = a.next();
    CHECK(s.count == 1 && (s.notes[0] == 60 || s.notes[0] == 72));
  }
  // The same through every pattern, shrinking the chord mid-cycle.
  for (int p = 0; p < arp::kPatternCount; ++p) {
    arp::Arp b = chordOf(arp::Pattern(p), 3, {50, 52, 55, 57, 59, 62});
    run(b, 11);
    b.keyUp(62);
    b.keyUp(59);
    b.keyUp(57);
    b.keyUp(55);
    for (int i = 0; i < 20; ++i) {
      const arp::Step s = b.next();
      CHECK_MSG(s.count >= 1, "pattern %d", p);
      for (int k = 0; k < s.count; ++k) {
        const int n = s.notes[size_t(k)];
        CHECK_MSG(n == 50 || n == 52 || n == 62 || n == 64 || n == 74 || n == 76, "pattern %d note %d", p, n);
      }
    }
  }
}

TEST(arp_new_chord_restarts_at_the_first_note_and_rhythm_step) {
  arp::Arp a;
  arp::Settings s;
  s.hits = 3;
  s.length = 8;
  a.setSettings(s);
  a.keyDown(60, 0.8f);
  a.keyDown(64, 0.8f);
  a.keyDown(67, 0.8f);
  run(a, 5);  // part-way through both the notes and the rhythm
  a.keyUp(60);
  a.keyUp(64);
  a.keyUp(67);
  CHECK(a.empty());
  a.keyDown(62, 0.8f);
  a.keyDown(65, 0.8f);
  a.keyDown(69, 0.8f);
  // Step 0 of the rhythm is a hit, and the pattern starts on the lowest note.
  CHECK((run(a, 8) == V{62, -1, -1, 65, -1, -1, 69, -1}));
}

TEST(arp_restart_returns_to_the_first_note_and_rhythm_step) {
  arp::Arp a = chordOf(arp::Pattern::Up, 1, {60, 64, 67});
  run(a, 2);
  a.restart();
  CHECK((run(a, 3) == V{60, 64, 67}));
  CHECK(a.keyCount() == 3);
}

TEST(arp_settings_change_restarts_only_when_the_pattern_or_octaves_change) {
  arp::Arp a = chordOf(arp::Pattern::Up, 1, {60, 64, 67});
  run(a, 2);
  arp::Settings s = a.settings();
  s.chance = 1.f;
  s.accent = 0.25f;
  a.setSettings(s);
  CHECK((run(a, 1) == V{67}));  // position kept

  s.pattern = arp::Pattern::Down;
  a.setSettings(s);
  CHECK((run(a, 3) == V{67, 64, 60}));  // restarted at the pattern's first note
  CHECK(a.keyCount() == 3);             // keys kept

  run(a, 1);
  s.octaves = 2;
  a.setSettings(s);
  CHECK((run(a, 1) == V{79}));
}

TEST(arp_sanitized_clamps_every_field) {
  arp::Settings s;
  s.pattern = arp::Pattern(200);
  s.octaves = 9;
  s.length = 40;
  s.hits = 99;
  s.rotation = 200;
  s.accent = 3.f;
  s.chance = -1.f;
  s.ratchet = 12;
  s.ratchetChance = 2.f;
  const arp::Settings c = arp::sanitized(s);
  CHECK(c.pattern == arp::Pattern::Up);
  CHECK(c.octaves == arp::kMaxOctaves);
  CHECK(c.length == arp::kMaxRhythm);
  CHECK(c.hits <= arp::kMaxRhythm);
  CHECK(c.rotation < c.length);
  CHECK(c.accent == 1.f && c.chance == 0.f && c.ratchetChance == 1.f);
  CHECK(c.ratchet == arp::kMaxRatchet);

  s = arp::Settings{};
  s.octaves = 0;
  s.length = 0;
  s.ratchet = 0;
  const arp::Settings d = arp::sanitized(s);
  CHECK(d.octaves == 1 && d.length == 1 && d.ratchet == 1 && d.rotation == 0);

  // setSettings stores the sanitized copy.
  arp::Arp a;
  s.octaves = 9;
  a.setSettings(s);
  CHECK(a.settings().octaves == arp::kMaxOctaves);
}

TEST(arp_seed_makes_random_patterns_repeatable) {
  arp::Arp a = chordOf(arp::Pattern::Random, 2, {60, 64, 67});
  arp::Arp b = chordOf(arp::Pattern::Random, 2, {60, 64, 67});
  a.seed(42);
  b.seed(42);
  CHECK(run(a, 50) == run(b, 50));
  a.seed(0);  // zero would lock the generator: it is replaced
  const V v = run(a, 20);
  CHECK(std::set<int>(v.begin(), v.end()).size() > 1);
}
