#pragma once
// The Sequencer page: each part's step sequencer and arpeggiator (core/step_sequencer.h).
//
//   TOP BAR      the part, Off / Sequencer / Arpeggiator, rate, swing, gate, what the keys
//                do, octave, transpose, and the transport
//   STEP LANES   Pico2Seq's polymetric grid: one row per lane (Gate, Note, Velocity,
//                Octave, Filter, Mod A..D), each with its own loop length, start and
//                clock divide. 32 steps show at a time; the step each lane is playing
//                lights up, so lanes of different lengths visibly drift apart.
//   ARPEGGIATOR  pattern, octaves, latch, Euclidean rhythm, accent, chance, ratchets
//   ROUTING      where the Step Lanes module sends the Filter and Mod lanes, and a
//                button that wires the Filter lane into the part's filters
//
// Control thread only. Every edit copies the part's settings, changes the copy and hands
// it to Engine::setSequencer, which stores it in the patch and mails it to the audio
// thread without recompiling. Only the routing button edits the patch's structure.

#include <array>
#include <functional>
#include <string>
#include <vector>

#include "core/step_sequencer.h"
#include "win/ui.h"

namespace alembic {
class Instrument;
class Engine;
struct Patch;
}  // namespace alembic

namespace alembic::win {

class SequencerView {
 public:
  struct Hooks {
    std::function<void(std::wstring, double)> say;  // toast
  };
  SequencerView(ui::Ui& ui, Instrument& inst, Hooks hooks);

  void draw(ui::Rect r);

 private:
  Engine& engine();
  const Patch& patch() const;

  // Settings of the part on show, copied once per frame and written back (once) when
  // anything changed.
  void loadPart();
  void touch() { dirty_ = true; }

  void drawTop(ui::Rect r, const std::vector<std::string>& parts);
  void drawGrid(ui::Rect r);
  void drawLaneHeader(int lane, ui::Rect r, bool enabled, int cursor);
  void drawLaneCells(int lane, ui::Rect strip, bool enabled, int cursor);
  // The side column: each panel is drawn at the top of `r` (its own height) and returns it.
  void drawSide(ui::Rect r);
  float drawArp(ui::Rect r);
  float drawArpOff(ui::Rect r);
  float drawRouting(ui::Rect r);

  // A compact value with arrows: click an arrow, drag sideways, use the wheel, or
  // right-click to reset. True when the value changed.
  bool stepper(uint64_t wid, ui::Rect r, std::wstring_view label, int& value, int lo, int hi, int def,
               bool enabled = true, bool signedValue = false);
  // The nearest of this page's 32 cells to x.
  int cellAt(float x) const;
  void layoutCells(ui::Rect strip);

  std::wstring partLabel(const std::string& part, bool withMode = false) const;
  void setMode(seq::Mode mode);
  void routeFilterLane();

  ui::Ui& ui;
  ui::Gfx& gfx;
  Instrument& inst;
  Hooks hooks_;

  std::string part_;       // the part on show; remembered between visits
  int partIndex_ = -1;     // its engine part index
  uint64_t revision_ = 0;  // the patch load this view last saw
  int page_ = 0;           // 0: steps 1-32, 1: steps 33-64

  // This frame.
  seq::Settings s_;
  bool has_ = false;    // the part has stored settings
  bool dirty_ = false;  // s_ changed: store it at the end of the frame
  std::wstring readout_;
  std::array<float, 32> cellX_{};
  float cellW_ = 0;

  // Painting cells and dragging steppers.
  int dragLane_ = -1, dragLast_ = -1;  // the lane being painted and the cell the pointer was last over
  float dragPaint_ = 0, dragLastValue_ = 0;
  uint64_t stepperId_ = 0;
  bool stepperMoved_ = false;
  float stepperStart_ = 0;

  float gridScroll_ = 0, sideScroll_ = 0;
  uint32_t seed_ = 0x9E3779B9u;
};

}  // namespace alembic::win
