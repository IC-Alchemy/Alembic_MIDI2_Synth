#pragma once
// The front panel pages and the controls shared with focused Patch cards.
//
//   Play        sound, expression, modulation and effects controls for performing
//   Intonation  the tuning, tonic, A4 and scale, shared with a linked Launchpad
//   Launchpad   a Launchpad Pro MIDI 2.0's scale and pad settings over MIDI-CI
//   MIDI-CI     Alembic's responder, other MIDI-CI devices, and the traffic
//   Patch       the module graph (drawn by AppWindow)
//
// Knobs show modulation as a ring: the faint arc is the range the routes can
// reach, the bright arc and dot are where the parameter is right now (the
// focus voice). Right-click any knob to modulate it from a source; or pick a
// source, press Assign and click knobs (drag on one sets the depth).
//
// Control thread only: it reads the engine's live views and edits the patch.

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "core/json.h"
#include "core/module.h"
#include "core/patch.h"
#include "win/ui.h"

namespace alembic {
class Instrument;
class Engine;
struct RemoteView;
}  // namespace alembic

namespace alembic::win {

// A parameter's value as the UI shows it: spec.format(), except a Note In's Voices, Glide and
// Bend range read "Patch" at 0 (they follow the patch-wide setting).
std::wstring paramText(const ModuleDef& d, const ParamSpec& spec, float value);

struct FrontHost {
  std::function<void(std::wstring, double)> say;     // toast
  std::function<void()> deferCommit;                 // commit the edit once the mouse is released
  std::function<void(const std::string&)> select;    // select a module (shown on the Patch page)
  std::function<void()> findDevices;                 // MIDI-CI Discovery on the open endpoints
  std::function<std::wstring(uint16_t)> sourceName;  // endpoint name for a Ump source
  // A Note In's Source selector (its MIDI input), drawn in `r` of its focused controls.
  std::function<void(const PatchModule&, ui::Rect)> noteInSource;
};

class FrontPanel {
 public:
  enum Page { Play, Intonation, Launchpad, Ci, PatchPage, PageCount };

  FrontPanel(ui::Ui& ui, Instrument& inst, FrontHost host);

  int page() const { return page_; }
  void setPage(int p);
  bool setPageFromName(const std::wstring& name);
  bool handlePageShortcut(WPARAM key);

  // Per frame, before any page: runs context-menu picks and samples the scopes.
  void beginFrame();
  void drawPageStrip(ui::Rect r);
  void drawPage(ui::Rect r);  // every page but Patch
  void drawMacros(ui::Rect r);
  float focusedControlsHeight(const ModuleDef& d, float width) const;
  void drawFocusedControls(const PatchModule& m, const ModuleDef& d, ui::Rect view, ui::Rect clip, float& scroll);

  // Esc: disarm Assign. True if it did something.
  bool escape();
  // The source Assign is armed with ("" = none).
  const std::string& armed() const { return armed_; }

 private:
  struct Src {
    std::string key;  // "note:vel", "ctl:mod", "macro:12", "out:lfo1/out"
    std::wstring group, label;
  };

  Engine& engine();
  const Patch& patch();

  // Sources and routes.
  std::vector<Src> sources() const;
  std::string keyOf(const PortRef& from) const;
  // `from` is source `key` as seen from `module`: a note or controller source counts only
  // from module's own part (each part has its own Note In, Last Note and Controls).
  bool sourceIs(const PortRef& from, const std::string& key, const std::string& module) const;
  std::wstring sourceLabel(const std::string& key) const;
  // The output a source key means for a destination module in `part` (Patch::partOf),
  // adding Note In / Last Note / Controls / Macros to the patch if needed (edits
  // engine().edit()). Note and controller sources come from that part.
  PortRef resolve(const std::string& key, bool forGlobal, const std::string& part);
  // The source's live value (0..1-ish), or NaN if it isn't in the patch.
  float sourceValue(const std::string& key) const;
  int addRoute(const std::string& key, const std::string& module, const std::string& param, float depth);
  void removeRoutesFrom(const std::string& key);
  void armAssignment(const std::string& key);
  void showRoutes(const std::string& key);

  // Widgets.
  void paramKnob(const PatchModule& m, const ModuleDef& d, int index, float cx, float cy, float rad);
  void drawKnobCell(const PatchModule& m, const ModuleDef& d, int index, ui::Rect cell, float centerY, float rad,
                    bool focused = false);
  void paramChoice(const PatchModule& m, const ModuleDef& d, int index, ui::Rect r, bool showToggleValue = false);
  void knobMenu(const PatchModule& m, const ModuleDef& d, int index, const ui::Rect& anchor);
  float cardWidth(const ModuleDef& d) const;
  float cardHeight(const PatchModule& m, const ModuleDef& d, bool scope) const;
  void drawCard(const PatchModule& m, const ModuleDef& d, ui::Rect r, bool scope);
  void drawEnvelopeShape(const PatchModule& m, const ModuleDef& d, ui::Rect r);
  void drawScope(const std::string& module, ui::Rect r, ui::Color c);
  void drawOutputs(const PatchModule& m, const ModuleDef& d, ui::Rect r);
  void drawCards(ui::Rect r, const std::function<bool(const PatchModule&, const ModuleDef&)>& want, bool scopes,
                 const wchar_t* empty, float& scroll, std::string_view first = {});

  // Pages.
  void drawPlay(ui::Rect r);
  void drawSound(ui::Rect r);
  void drawRouting(ui::Rect r, bool expressionOnly);
  void drawNoteReadout(ui::Rect r);
  void drawIntonation(ui::Rect r);
  void drawLaunchpad(ui::Rect r);
  void drawCi(ui::Rect r);
  // One member of a remote resource, from its schema. Returns the rect used.
  void memberRow(ui::Rect& body, const RemoteView& v, const std::string& res, const std::string& member,
                 const Json& prop, const Json& value, float labelW);

  void section(ui::Rect& body, std::wstring_view title);

  ui::Ui& ui;
  ui::Gfx& gfx;
  Instrument& inst;
  FrontHost host;

  enum PlaySection { Sound, Expression, Modulation, Effects, PlaySectionCount };
  void openPlaySection(PlaySection section);

  struct RoutePanel {
    std::string source;
    float sourceScroll = 0, destinationScroll = 0;
    bool revealSource = false;
  };

  int page_ = Play;
  PlaySection playSection_ = Sound;
  bool showModRoutes_ = false;
  int macroDisplayPage_ = -1;  // -1 follows the hardware bank
  uint64_t patchRevision_ = 0;
  std::string soundPart_;      // empty shows all parts
  std::array<float, PlaySectionCount> cardScroll_{};
  float masterScroll_ = 0;
  RoutePanel expressionRoutes_{"note:vel"}, modulationRoutes_;
  std::string armed_;           // source key for Assign
  std::string assignDrag_;      // module/param being depth-dragged while armed
  int assignRoute_ = -1;
  bool assignMoved_ = false;
  float assignStartDepth_ = 0;

  // Context menu.
  uint64_t menuOwner_ = 0;
  std::vector<std::function<void()>> menuActions_;

  // Scopes: recent output means of modulators, one sample per frame.
  struct History {
    std::array<float, 160> v{};
    size_t at = 0;
    int seen = 0;
  };
  std::map<std::string, History> history_;

  // Devices.
  uint32_t deviceMuid_ = 0;     // Launchpad page selection (0 = first Launchpad)
  uint32_t ciDevice_ = 0;       // MIDI-CI page selection
  std::string ciResource_;
};

}  // namespace alembic::win
