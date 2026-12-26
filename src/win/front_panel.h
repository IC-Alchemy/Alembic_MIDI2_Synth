#pragma once
// The front panel pages and the controls shared with focused Patch cards.
//
//   Play        sound, expression, modulation and effects controls for performing
//   Sequencer   each part's step sequencer and arpeggiator (win/sequencer_view.h)
//   Presets    the preset catalog and each part's MIDI routing
//   Intonation  the tuning, tonic, A4 and scale, shared with a linked Launchpad
//   Launchpad   a Launchpad Pro MIDI 2.0's scale and pad settings over MIDI-CI
//   MIDI-CI     Alembic's responder, other MIDI-CI devices, and the traffic
//   Monitor     incoming MIDI 1.0 / 2.0 UMP, live voices and output (win/monitor_view.h)
//   Patch       the module graph (drawn by AppWindow)
//   Clip Player MIDI file transport (drawn by AppWindow)
//
// Knobs show modulation as a ring: the faint arc is the range the routes can
// reach, the bright arc and dot are where the parameter is right now (the
// focus voice). In Play, select a source and touch a knob to assign it.
// Play's ring has one segment per source in that source's colour, with its
// badge under the knob; pointing at a source or knob draws lines between them,
// and each link has a transfer graph that scales it and inverts it.
//
// Control thread only: it reads the engine's live views and edits the patch.

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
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

class MonitorView;
class SequencerView;

// Parameter readouts shared by the front panel and Patch inspector.
std::wstring paramText(const ModuleDef& d, const ParamSpec& spec, float value);

struct FrontHost {
  std::function<void(std::wstring, double)> say;     // toast
  std::function<void()> deferCommit;                 // commit the edit once the mouse is released
  std::function<void(const std::string&)> select;    // select a module (shown on the Patch page)
  std::function<void()> findDevices;                 // MIDI-CI Discovery on the open endpoints
  std::function<std::wstring(uint16_t)> sourceName;  // endpoint name for a Ump source
  // A Note In's Source selector (its MIDI input), drawn in `r` of its focused controls.
  std::function<void(const PatchModule&, ui::Rect)> noteInSource;
  std::function<bool(int)> addPreset;
  std::function<void()> savePreset;
  std::filesystem::path logsDir;  // where the Monitor page's REC writes CSV logs
};

class FrontPanel {
 public:
  enum Page { Play, Sequencer, Presets, Intonation, Launchpad, Ci, Monitor, PatchPage, Clip, PageCount };

  FrontPanel(ui::Ui& ui, Instrument& inst, FrontHost host);
  ~FrontPanel();

  int page() const { return page_; }
  MonitorView& monitorView() { return *monitor_; }
  void setPage(int p);
  bool setPageFromName(const std::wstring& name);
  bool handlePageShortcut(WPARAM key);

  // Per frame, before any page: runs context-menu picks and samples the scopes.
  void beginFrame();
  void drawPageStrip(ui::Rect r);
  void drawPage(ui::Rect r);  // pages drawn by FrontPanel
  void drawMacros(ui::Rect r);
  float focusedControlsHeight(const ModuleDef& d, float width) const;
  void drawFocusedControls(const PatchModule& m, const ModuleDef& d, ui::Rect view, ui::Rect clip, float& scroll);

  // Esc: disarm Assign. True if it did something.
  bool escape();
  // The source Assign is armed with ("" = none).
  const std::string& armed() const { return armed_; }

 private:
  struct Src {
    // "note:vel", "ctl:mod", "macro:12", "out:lfo1/out"; per-note controllers are
    // "pnc:r75" (registered), "pnc:a12" (assignable) and "pnc:bend".
    std::string key;
    std::wstring group, label;
  };
  struct PlayLink {
    PortRef from, to;
    bool cable = false;
    float depth = 0.f, effective = 0.f;
    int via = 0;         // steps through utilities (an attenuverter, a slew) from the source
    bool scales = false; // a cable into an input this control scales (velocity -> Vel Amt)
  };
  // Where a source or destination sits on screen this frame, for the link lines.
  struct Anchor {
    float x = 0, y = 0, r = 0;
    ui::Rect clip;  // the scrolled area it lives in; off-screen anchors pin to its edge
  };

  Engine& engine();
  const Patch& patch() const;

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
  float sourceValue(const std::string& key, const std::string& part) const;
  int addRoute(const std::string& key, const std::string& module, const std::string& param, float depth,
               const std::string* sourcePart = nullptr);
  void removeRoutesFrom(const std::string& key);
  void armAssignment(const std::string& key);
  void showRoutes(const std::string& key);

  // Widgets.
  void paramKnob(const PatchModule& m, const ModuleDef& d, int index, float cx, float cy, float rad);
  void drawFocusedKnobCell(const PatchModule& m, const ModuleDef& d, int index, ui::Rect cell);
  void drawEnvelopeKnobLabel(const ModuleDef& d, const ParamSpec& spec, ui::Rect cell, uint64_t wid, float value);
  void paramChoice(const PatchModule& m, const ModuleDef& d, int index, ui::Rect r, bool showToggleValue = false);
  void knobMenu(const PatchModule& m, const ModuleDef& d, int index, const ui::Rect& anchor);
  void drawEnvelopeShape(const PatchModule& m, const ModuleDef& d, ui::Rect r, bool play);
  void drawScope(const std::string& module, ui::Rect r, ui::Color c);
  void drawOutputs(const PatchModule& m, const ModuleDef& d, ui::Rect r);
  float drawMixerLevel(const PatchModule& m, const ModuleDef& d, int index, ui::Rect travel, ui::Color color);

  // Play. Sources and route edits stay on the same surface as the knobs.
  void drawPlay(ui::Rect r);
  void drawPlayCards(ui::Rect r, bool effects, float& scroll);
  float playCardHeight(const PatchModule& m, const ModuleDef& d, float width);
  void drawPlayCard(const PatchModule& m, const ModuleDef& d, ui::Rect r);
  void drawPlaySources(ui::Rect r);
  void drawSourceTrace(ui::Rect r, float live);
  void drawDestinations(ui::Rect r, const std::vector<PlayLink>& links);
  void drawMixer(ui::Rect r, const std::vector<PatchMixerChannel>& channels);
  void drawMixerStrip(ui::Rect r, const PatchMixerChannel* channel);
  void drawPlayKnobCell(const PatchModule& m, const ModuleDef& d, int index, ui::Rect cell);
  bool dragPlayRoute(uint64_t wid, ui::Rect hit, const PortRef& target, const ParamSpec& spec,
                     std::vector<PlayLink>& links);
  float playRouteDetailsHeight(const PatchModule& m) const;
  void drawPlayRouteDetails(const PatchModule& m, const ModuleDef& d, ui::Rect r);
  bool isPlayModule(const PatchModule& m, const ModuleDef& d, bool effects) const;
  void selectPlayPart(const std::string& part);
  std::wstring playPartLabel(const std::string& part) const;
  std::wstring playTargetScope(const PatchModule& m, std::string_view parameter = {}) const;
  void drawPlayAssignment(ui::Rect r);
  bool playSourceMatches(const PortRef& from, const std::string& key) const;
  std::wstring playSourceLabel(const PortRef& from) const;
  std::vector<PlayLink> playLinks(const PortRef& target) const;
  std::vector<PlayLink> playDestinations(const std::string& key) const;
  // A source's destinations, then what it reaches through utilities it feeds (up to two
  // steps), each right after the link that leads to it.
  std::vector<PlayLink> playReach(const std::string& key) const;
  // The expression source or macro behind a utility's output, or "" (none or several).
  std::string rootSource(const std::string& key, int depth = 0) const;
  // How a link presents itself: its source, or the source behind the utility it comes from.
  std::string displayKey(const PlayLink& link) const;
  void removePlayLink(const PlayLink& link);
  void addPlayLfo();
  // Per-note controllers: lists the named ones, then any number of either kind.
  void perNoteMenu(const ui::Rect& anchor);
  void perNoteNumberMenu(const ui::Rect& anchor, bool registered);
  void addPerNoteSource(const std::string& key);
  bool perNoteReceived(const std::string& key) const;  // by the selected part
  void revealPlayTarget(const PortRef& target);

  // Scale and invert. A link's amount is its effective gain, -1..1: the sign inverts the
  // source, the size scales it. Routes keep it in their depth, cables in the input's amount.
  ui::Color srcColor(const std::string& key) const;
  std::wstring sourceBadge(const std::string& key) const;
  bool sourceBipolar(const std::string& key) const;
  bool linkAdjustable(const PlayLink& link) const;
  // What its amount is multiplied by on the way: the route's port amounts, or a cable's
  // output amount. The graph can reach +/- this much.
  float linkGain(const PlayLink& link) const;
  void setLinkAmount(const PlayLink& link, float effective);
  // The transfer graph: the source (x) against what it adds (y). Drag up/down to scale,
  // through zero to invert. Returns true when `amount` changed.
  bool transferControl(uint64_t wid, ui::Rect r, float& amount, float def, float limit, float live, bool bipolar,
                       ui::Color color, bool enabled);
  // A destination card or compact knob detail. Returns the space for its label.
  // `site` tells apart the places one link is drawn (its source's list, a knob's panel).
  ui::Rect drawLinkControls(const PlayLink& link, ui::Rect row, bool card, uint64_t site);
  std::wstring linkTargetLabel(const PlayLink& link, std::wstring* module = nullptr) const;
  bool linkTargetAnchor(const PlayLink& link, Anchor& out) const;
  void drawPlayLinkOverlay(ui::Rect area);

  // Other views.
  void drawPresets(ui::Rect r);
  void drawIntonation(ui::Rect r);
  void drawLaunchpad(ui::Rect r);
  // The Launchpad page's pads column: the surface (split) and the play options, one list or one per half.
  void drawLaunchpadPads(ui::Rect c, const RemoteView& v);
  void drawCi(ui::Rect r);
  // How memberRow lays a row out. Roomy: a hint line under it. Dense: a shorter row with the hint as a
  // tooltip, a segmented control only where its options fit. Narrow: Dense with a drop-down for every enum.
  enum class RowStyle { Roomy, Dense, Narrow };
  // One member of a remote resource, from its schema.
  void memberRow(ui::Rect& body, const RemoteView& v, const std::string& res, const std::string& member,
                 const Json& prop, const Json& value, float labelW, RowStyle style = RowStyle::Roomy);

  void section(ui::Rect& body, std::wstring_view title);

  ui::Ui& ui;
  ui::Gfx& gfx;
  Instrument& inst;
  FrontHost host;
  std::unique_ptr<MonitorView> monitor_;
  std::unique_ptr<SequencerView> sequencer_;

  int page_ = Play;
  int presetCategory_ = 0;  // 0 is the full catalog
  int presetPreview_ = -1; // -1 shows the current patch and enables routing edits
  float presetsCatalogScroll_ = 0, presetsDetailScroll_ = 0;
  int macroDisplayPage_ = -1;  // -1 follows the hardware bank
  uint64_t patchRevision_ = 0;
  std::string playPart_;
  float playSourcesScroll_ = 0, playSoundScroll_ = 0, playFxScroll_ = 0;
  float mixerScroll_ = 0.f;
  struct MixerMeterView {
    StereoPeaks peak;
    std::array<double, 2> clipUntil{};
    double seen = 0;
  };
  std::map<uint64_t, MixerMeterView> mixerMeters_;
  std::string playSource_;
  std::set<std::string> playAddedPerNote_;  // added from the menu, until another patch loads
  float playRoutesScroll_ = 0;
  std::string playRevealModule_, playRevealSource_;
  PortRef playDetails_, playEditSource_, playDragSource_, playDragTarget_;
  float playDragDepth_ = 0;
  float linkDragStart_ = 0;

  // Hover linking: the source or modulated control under the pointer lights up its links
  // across the page. Set while drawing one frame, shown on the next.
  std::string hiSource_, hiSourceNext_;
  PortRef hiTarget_, hiTargetNext_, hiLinkTo_, hiLinkToNext_;
  bool hiFromStrip_ = false, hiFromStripNext_ = false;
  std::map<std::string, Anchor> sourceAnchors_, macroAnchors_, knobAnchors_, cardAnchors_;
  ui::Rect playClip_;  // the column the cards being drawn scroll in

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
  History inputTrace_;

  struct EnvelopePreview {
    std::array<float, 4> stages;
    double lastDrawn;
  };
  std::map<std::string, EnvelopePreview> envelopePreviews_;

  // Devices.
  uint32_t deviceMuid_ = 0;     // Launchpad page selection (0 = first Launchpad)
  uint32_t ciDevice_ = 0;       // MIDI-CI page selection
  std::string ciResource_;
};

}  // namespace alembic::win
