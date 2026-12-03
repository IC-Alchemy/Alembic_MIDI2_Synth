#include "win/front_panel.h"

#include <algorithm>
#include <cwctype>

#include "host/instrument.h"
#include "win/win_common.h"

namespace alembic::win {

using namespace ui;

namespace {

constexpr float kCatalogHeading = 26.f, kCatalogRow = 28.f, kRouteRow = 34.f;
constexpr float kSummaryLine = 21.f;

struct CatalogGroup {
  std::wstring name;
  std::vector<int> entries;
};

std::vector<CatalogGroup> catalogGroups(const PresetBank& bank) {
  std::map<std::wstring, std::vector<int>> factory, archived;
  CatalogGroup user{L"User presets", {}};
  for (int i = 0; i < bank.size(); ++i) {
    const auto& preset = bank.at(i);
    if (preset.factory) {
      const auto& category = preset.patch.category;
      auto& groups = preset.archived ? archived : factory;
      groups[category.empty() ? L"Other" : widen(category)].push_back(i);
    } else {
      user.entries.push_back(i);
    }
  }
  std::vector<CatalogGroup> groups;
  for (auto& [name, entries] : factory) groups.push_back({name, std::move(entries)});
  // Archived factory presets (shown only when asked for) follow the default ones.
  for (auto& [name, entries] : archived) groups.push_back({L"Archived \u00B7 " + name, std::move(entries)});
  groups.push_back(std::move(user));
  for (auto& group : groups) {
    std::stable_sort(group.entries.begin(), group.entries.end(), [&](int a, int b) {
      return bank.at(a).patch.name < bank.at(b).patch.name;
    });
  }
  return groups;
}

void scrollView(Ui& ui, uint64_t wid, Rect clip, float height, float& offset) {
  if (clip.h <= 0.f) return;
  const float limit = std::max(0.f, height - clip.h);
  offset = std::clamp(offset, 0.f, limit);
  if (limit <= 0.f) return;
  if (clip.contains(ui.in.mx, ui.in.my) && !ui.mouseBlocked() && ui.in.wheel != 0.f) {
    offset = std::clamp(offset - ui.in.wheel * 58.f, 0.f, limit);
    ui.in.wheel = 0.f;
  }

  const Rect track{clip.r() - 9.f, clip.y, 9.f, clip.h};
  const float thumb = std::min(clip.h, std::max(24.f, clip.h * clip.h / height));
  const float travel = clip.h - thumb;
  float y = track.y + travel * offset / limit;
  const bool hot = ui.hit(wid, track);
  if (ui.pressedOn(wid)) {
    ui.dragStartY = ui.in.my >= y && ui.in.my <= y + thumb ? ui.in.my - y : thumb * 0.5f;
  }
  if (travel > 0.f && ui.isActive(wid) && ui.in.down) {
    offset = limit * std::clamp((ui.in.my - track.y - ui.dragStartY) / travel, 0.f, 1.f);
    y = track.y + travel * offset / limit;
  }
  ui.g().fillRound(track.inset(2.f, 0.f), 2.5f, th::inset);
  ui.g().fillRound({track.x + 2.f, y, track.w - 4.f, thumb}, 2.5f,
                   hot || ui.isActive(wid) ? th::dim : th::borderHi);
}

bool visible(Rect row, Rect clip) { return row.b() > clip.y && row.y < clip.b(); }

struct Route {
  std::string id, source;
  std::wstring name, overlaps;
  int lanes = 0, channel = 0, group = 0;
  VoiceMode mode = VoiceMode::Poly;
};

std::wstring routeName(const std::string& id) {
  if (id == "note") return L"Note In";
  auto name = widen(id);
  bool capitalize = true;
  for (auto& c : name) {
    if (c == L'_' || c == L'-' || c == L' ') {
      c = L' ';
      capitalize = true;
    } else if (capitalize) {
      c = wchar_t(std::towupper(c));
      capitalize = false;
    }
  }
  return name;
}

bool overlaps(const Route& a, const Route& b) {
  return (a.source.empty() || b.source.empty() || a.source == b.source) &&
         (a.channel == 0 || b.channel == 0 || a.channel == b.channel) &&
         (a.group == 0 || b.group == 0 || a.group == b.group);
}

std::wstring quantity(int count, const wchar_t* singular, const wchar_t* plural) {
  return std::to_wstring(count) + L" " + (count == 1 ? singular : plural);
}

struct CategorySummary {
  std::string_view category;
  std::vector<std::wstring> lines;
};

using ModuleCounts = std::map<std::string, std::map<std::string, int>>;

ModuleCounts countModules(const Patch& patch) {
  ModuleCounts counts;
  for (const auto& module : patch.modules)
    if (const auto* def = findModule(module.type)) ++counts[def->category][def->name];
  return counts;
}

std::vector<CategorySummary> summarize(Gfx& gfx, const ModuleCounts& counts,
                                       std::initializer_list<std::string_view> categories, float width) {
  std::vector<CategorySummary> result;
  for (const auto category : categories) {
    const auto found = counts.find(std::string(category));
    if (found == counts.end()) continue;
    CategorySummary summary{category, {}};
    std::wstring line;
    for (const auto& [name, count] : found->second) {
      auto label = widen(name);
      if (count > 1) label += L" ×" + std::to_wstring(count);
      if (!line.empty()) {
        const std::wstring combined = line + L"  ·  " + label;
        if (gfx.textWidth(combined, Font::Normal) <= width) {
          line = combined;
          continue;
        }
        summary.lines.push_back(std::move(line));
      }
      line = std::move(label);
    }
    summary.lines.push_back(std::move(line));
    result.push_back(std::move(summary));
  }
  return result;
}

float summaryHeight(const std::vector<CategorySummary>& categories) {
  float height = 0.f;
  for (const auto& category : categories) height += float(category.lines.size()) * kSummaryLine + 2.f;
  return height;
}

void drawSummary(Gfx& gfx, Rect r, const std::vector<CategorySummary>& categories, std::wstring_view title,
                 std::wstring_view empty, Color color) {
  gfx.text(title, cutTop(r, 25), Font::Header, color);
  if (categories.empty()) gfx.text(empty, cutTop(r, kSummaryLine), Font::Normal, th::dim);
  for (const auto& category : categories) {
    for (size_t i = 0; i < category.lines.size(); ++i) {
      Rect row = cutTop(r, kSummaryLine);
      const Rect label = cutLeft(row, 81.f, 7.f);
      if (i == 0) gfx.text(widen(std::string(category.category)), label, Font::Label, th::category(category.category));
      gfx.text(category.lines[i], row, Font::Normal, th::text);
    }
    cutTop(r, 2.f);
  }
}

}  // namespace

void FrontPanel::drawPresets(Rect r) {
  r = r.inset(14.f, 10.f);
  if (r.w < 600.f || r.h < 160.f) return;
  const float catalogWidth = std::clamp(r.w * 0.26f, std::min(270.f, r.w * 0.34f), 360.f);
  const Rect catalog = cutLeft(r, catalogWidth, 12.f);
  const Rect details = r;
  ui.panelBox(catalog, L"PRESET CATALOG", th::copper);
  ui.panelBox(details);

  const auto& bank = inst.presets();

  Rect list = catalog.inset(12.f, 10.f);
  {
    // The header row: the panel's title on the left, the archive switch on the right.
    Rect header = cutTop(list, 22.f);
    const bool on = bank.showArchived();
    const uint64_t archiveId = id("preset-archive");
    if (ui.chip(archiveId, cutRight(header, 112.f).inset(0.f, 1.f), L"Show archived", on, th::copper)) {
      inst.setShowArchivedPresets(!on);
      presetPreview_ = -1;
      presetCategory_ = 0;
      presetsCatalogScroll_ = 0.f;
    }
    if (ui.isHot(archiveId)) ui.tooltip(L"List the older factory presets that are kept out of the default list");
  }
  // Grouped after the switch, so a click there never leaves rows pointing past the bank.
  const auto groups = catalogGroups(bank);
  if (presetPreview_ >= bank.size()) presetPreview_ = -1;
  Rect current = cutTop(list, 43.f, 10.f);
  const uint64_t currentId = id("preset-current");
  const bool currentHot = ui.hit(currentId, current);
  ui.pressedOn(currentId);
  if (ui.clickedOn(currentId)) {
    presetPreview_ = -1;
    presetsDetailScroll_ = 0.f;
  }
  const bool live = presetPreview_ < 0;
  gfx.fillRound(current, 5.f, live ? alpha(th::copper, 0.16f) : currentHot ? th::panelHi : th::inset);
  gfx.strokeRound(current, 5.f, live ? alpha(th::copper, 0.74f) : th::border);
  Rect currentLabel = current.inset(10.f, 3.f);
  gfx.text(L"Current patch", cutTop(currentLabel, 16.f), Font::Label, live ? th::copper : th::dim);
  gfx.text(widen(patch().name), currentLabel, Font::Bold, th::text);
  if (currentHot) ui.cursor = IDC_HAND;

  std::vector<std::wstring> categories{L"All categories"};
  for (const auto& group : groups) categories.push_back(group.name);
  presetCategory_ = std::clamp(presetCategory_, 0, int(groups.size()));
  const int filter = ui.dropdown(id("preset-category"), cutTop(list, 27.f, 7.f), categories[size_t(presetCategory_)],
                                 categories, presetCategory_);
  if (filter >= 0 && filter != presetCategory_) {
    presetCategory_ = filter;
    presetsCatalogScroll_ = 0.f;
  }
  const auto shown = [&](size_t i) { return presetCategory_ == 0 || presetCategory_ == int(i + 1); };
  Rect labels = cutTop(list, 20.f, 2.f).inset(9.f, 0.f);
  cutRight(labels, 11.f);
  gfx.text(L"Inputs", cutRight(labels, 50.f), Font::Small, th::dim, HA::C);
  gfx.text(L"Preset", labels, Font::Small, th::dim);

  float listHeight = 0.f;
  for (size_t i = 0; i < groups.size(); ++i) {
    const auto& group = groups[i];
    if (!shown(i) || (group.entries.empty() && presetCategory_ == 0)) continue;
    listHeight += kCatalogHeading + kCatalogRow * float(std::max<size_t>(1, group.entries.size()));
  }
  scrollView(ui, id("preset-catalog-scroll"), list, listHeight, presetsCatalogScroll_);
  Rect listBody{list.x, list.y - presetsCatalogScroll_, list.w - 11.f, listHeight};
  gfx.pushClip(list);
  ui.setHitClip(list);
  for (size_t i = 0; i < groups.size(); ++i) {
    const auto& group = groups[i];
    if (!shown(i) || (group.entries.empty() && presetCategory_ == 0)) continue;
    Rect head = cutTop(listBody, kCatalogHeading);
    if (visible(head, list)) {
      gfx.fillRound(head.inset(0.f, 2.f), 3.f, th::panelHi);
      gfx.text(group.name, head.inset(9.f, 0.f), Font::Header, th::copper);
    }
    if (group.entries.empty()) {
      gfx.text(L"No saved presets", cutTop(listBody, kCatalogRow).inset(9.f, 0.f), Font::Normal, th::dim);
    }
    for (const int index : group.entries) {
      const Rect row = cutTop(listBody, kCatalogRow);
      if (!visible(row, list)) continue;
      const uint64_t pickId = id("preset-row", uint64_t(index));
      const bool hot = ui.hit(pickId, row);
      ui.pressedOn(pickId);
      if (ui.clickedOn(pickId) && presetPreview_ != index) {
        presetPreview_ = index;
        presetsDetailScroll_ = 0.f;
      }
      if (hot) ui.cursor = IDC_HAND;
      const bool selected = presetPreview_ == index;
      if (selected || hot) gfx.fillRound(row.inset(0.f, 1.f), 3.f, selected ? alpha(th::copper, 0.20f) : th::panelHi);
      const Patch& preset = bank.at(index).patch;
      int inputs = 0;
      for (const auto& part : preset.partLayout()) {
        if (part.noteIn) ++inputs;
      }
      Rect fields = row.inset(9.f, 0.f);
      gfx.text(std::to_wstring(inputs), cutRight(fields, 50.f), Font::MonoSmall, th::dim, HA::C);
      gfx.text(widen(preset.name), fields, selected ? Font::Bold : Font::Normal, th::text);
    }
  }
  ui.clearHitClip();
  gfx.popClip();

  const int previewIndex = presetPreview_;
  const Preset* preview = previewIndex < 0 ? nullptr : &bank.at(previewIndex);
  const Patch& viewed = preview ? preview->patch : patch();
  Rect body = details.inset(15.f, 12.f);
  Rect title = cutTop(body, 55.f, 9.f);
  Rect actions = cutRight(title, preview ? 204.f : 102.f, 12.f).inset(0.f, 13.f);
  bool load = false, add = false, save = false;
  if (preview) {
    load = ui.button(id("preset-page-load"), cutLeft(actions, 81.f, 8.f), L"Load", true);
    add = ui.button(id("preset-page-add"), actions, L"Add to Patch", false, bool(host.addPreset));
    if (ui.isHot(id("preset-page-load"))) ui.tooltip(L"Replace the current patch with this preset");
    if (ui.isHot(id("preset-page-add"))) ui.tooltip(L"Add this preset as more parts in the current patch");
  } else {
    save = ui.button(id("preset-page-save"), actions, L"Save Preset", false, bool(host.savePreset));
  }
  std::wstring viewLabel = preview ? (preview->factory ? L"Factory preset" : L"User preset") : L"Current patch";
  if (!viewed.category.empty()) viewLabel += L"  ·  " + widen(viewed.category);
  gfx.text(viewLabel, cutTop(title, 16.f), Font::Label, th::copper);
  gfx.text(widen(viewed.name), cutTop(title, 35.f), Font::Huge, th::text);

  std::vector<Route> routes;
  int lanes = 0;
  for (const auto& part : viewed.partLayout()) {
    lanes += part.lanes;
    if (part.noteIn) {
      const auto& note = *part.noteIn;
      routes.push_back({note.id, note.source, routeName(note.id), {}, part.lanes, part.channel, part.group, part.mode});
    }
  }
  for (auto& route : routes) {
    for (const auto& other : routes) {
      if (&route == &other || !overlaps(route, other)) continue;
      if (!route.overlaps.empty()) route.overlaps += L", ";
      route.overlaps += other.name;
    }
  }

  Rect stats = cutTop(body, 33.f, 10.f);
  gfx.fillRound(stats, 5.f, th::inset);
  stats = stats.inset(12.f, 0.f);
  gfx.text(quantity(lanes, L"voice", L"voices"), cutLeft(stats, 107.f), Font::Bold, th::text);
  gfx.text(quantity(int(routes.size()), L"MIDI input", L"MIDI inputs"), cutLeft(stats, 128.f), Font::Bold, th::text);
  if (routes.size() <= 1) {
    const VoiceMode mode = routes.empty() ? viewed.voiceMode : routes.front().mode;
    gfx.text(widen(voiceModeName(mode)), stats, Font::Label, th::dim);
  }

  const auto counts = countModules(viewed);
  const float summaryW = body.w - 11.f;
  const float fxW = std::clamp(summaryW * 0.34f, std::min(235.f, summaryW * 0.42f), 340.f);
  const float soundW = summaryW - fxW - 18.f;
  const auto sound = summarize(gfx, counts, {"Sources", "Physical", "Filters", "Shapers", "Envelopes", "Modulation",
                                             "Sequencing"}, soundW - 88.f);
  const auto effects = summarize(gfx, counts, {"Effects", "Dynamics"}, fxW - 88.f);
  const float summaries = std::max({kSummaryLine, summaryHeight(sound), summaryHeight(effects)});
  const float routeHeight = routes.empty() ? 51.f : 47.f + kRouteRow * float(routes.size());
  const float detailHeight = routeHeight + 16.f + 25.f + summaries;
  scrollView(ui, id("preset-detail-scroll"), body, detailHeight, presetsDetailScroll_);
  Rect content{body.x, body.y - presetsDetailScroll_, summaryW, detailHeight};
  gfx.pushClip(body);
  ui.setHitClip(body);
  Rect routingTitle = cutTop(content, 24.f);
  gfx.text(L"MIDI ROUTING", routingTitle, Font::Header, th::ci);
  if (preview && !routes.empty()) gfx.text(L"Load preset to edit routing", routingTitle, Font::Small, th::dim, HA::R);
  if (routes.empty()) gfx.text(L"This patch has no MIDI Note Ins.", cutTop(content, 27.f), Font::Normal, th::dim);

  const float fieldWidth = content.w - 56.f;  // row inset and the five gutters
  const float partW = std::min(210.f, fieldWidth * 0.22f);
  const float voiceW = std::min(84.f, fieldWidth * 0.13f);
  const float channelW = std::min(112.f, fieldWidth * 0.18f);
  const float groupW = std::min(76.f, fieldWidth * 0.11f);
  const float layerW = std::min(76.f, fieldWidth * 0.13f);
  const float deviceW = fieldWidth - partW - voiceW - channelW - groupW - layerW;
  const auto columns = [&](Rect row) {
    row = row.inset(8.f, 0.f);
    std::array<Rect, 6> cells;
    cells[0] = cutLeft(row, partW, 8.f);
    cells[1] = cutLeft(row, voiceW, 8.f);
    cells[2] = cutLeft(row, deviceW, 8.f);
    cells[3] = cutLeft(row, channelW, 8.f);
    cells[4] = cutLeft(row, groupW, 8.f);
    cells[5] = row;
    return cells;
  };
  if (!routes.empty()) {
    const auto header = columns(cutTop(content, 23.f));
    constexpr std::array<std::wstring_view, 5> names{L"Part", L"Voices", L"MIDI device", L"Channel", L"Group"};
    for (size_t i = 0; i < names.size(); ++i) gfx.text(names[i], header[i], Font::Label, th::dim);
  }
  static const auto channels = [] {
    std::vector<std::wstring> values{L"All channels"};
    for (int i = 1; i <= 16; ++i) values.push_back(L"Channel " + std::to_wstring(i));
    return values;
  }();
  for (size_t i = 0; i < routes.size(); ++i) {
    const auto& route = routes[i];
    const Rect row = cutTop(content, kRouteRow);
    if (!visible(row, body)) continue;
    gfx.fillRound(row.inset(0.f, 1.f), 4.f, i % 2 ? th::panelHi : th::inset);
    auto cells = columns(row);
    gfx.text(std::to_wstring(i + 1), cutLeft(cells[0], 20.f, 6.f), Font::MonoSmall, th::dim);
    gfx.text(route.name, cells[0], Font::Bold, th::text);
    gfx.text(std::to_wstring(route.lanes) + L"  ·  " + widen(voiceModeName(route.mode)), cells[1], Font::Small, th::text);
    const Rect device = cells[2].inset(0.f, 4.f);
    const Rect channel = cells[3].inset(0.f, 4.f);
    const std::wstring channelText = route.channel ? std::to_wstring(route.channel) : L"All channels";
    // Source edits can commit the graph. Keep route data by value and look up the Note In just before drawing.
    const auto* note = !preview && host.noteInSource ? patch().find(route.id) : nullptr;
    if (note) host.noteInSource(*note, device);
    else gfx.text(route.source.empty() ? L"Any input" : widen(route.source), device, Font::Normal, th::text);
    if (!preview) {
      const auto wid = id(route.id, id("preset-route-channel"));
      const int value = ui.dropdown(wid, channel, channelText, channels, route.channel);
      if (value >= 0 && value != route.channel) inst.setParam(route.id, "channel", float(value));
    } else {
      gfx.text(channelText, channel, Font::Normal, route.channel ? th::ci : th::text);
    }
    gfx.text(route.group ? std::to_wstring(route.group) : L"Any", cells[4], Font::Normal, th::dim);
    if (!route.overlaps.empty()) {
      const Rect layer = cells[5].inset(0.f, 5.f);
      gfx.fillRound(layer, 4.f, alpha(th::mod, 0.18f));
      gfx.text(L"Layered", layer, Font::Label, th::mod, HA::C);
      const auto layerId = id(route.id, id("preset-route-layer"));
      if (ui.hit(layerId, layer)) ui.tooltip(L"Shares MIDI notes with " + route.overlaps);
    }
  }

  cutTop(content, 12.f);
  gfx.line(content.x, content.y, content.r(), content.y, th::border);
  cutTop(content, 4.f);
  const Rect fx = cutRight(content, fxW, 18.f);
  drawSummary(gfx, content, sound, L"SOUND", L"No synth modules", th::copper);
  drawSummary(gfx, fx, effects, L"EFFECTS", L"No effects", th::glass);
  ui.clearHitClip();
  gfx.popClip();

  if ((load && inst.loadProgram(previewIndex)) || (add && host.addPreset(previewIndex))) {
    presetPreview_ = -1;
    presetsDetailScroll_ = 0.f;
  }
  if (save) host.savePreset();
}

}  // namespace alembic::win
