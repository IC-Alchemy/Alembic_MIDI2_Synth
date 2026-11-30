#include "win/front_panel.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>

#include "host/instrument.h"
#include "win/win_common.h"

namespace alembic::win {

using namespace ui;

namespace {

// Leave more fader travel per dB around unity than at the bottom of the throw.
constexpr float kUnity = 0.74f;
constexpr float kMinus12 = 0.48f;
constexpr float kFaderMin = -60.f, kFaderMax = 12.f;
constexpr float kStripMinWidth = 60.f, kStripGap = 4.f;

float faderPosition(float db) {
  db = std::clamp(db, kFaderMin, kFaderMax);
  if (db < -12.f) return kMinus12 * (db - kFaderMin) / (-12.f - kFaderMin);
  if (db < 0.f) return kMinus12 + (kUnity - kMinus12) * (db + 12.f) / 12.f;
  return kUnity + (1.f - kUnity) * db / kFaderMax;
}

float faderDecibels(float position) {
  if (position < kMinus12) return kFaderMin + (-12.f - kFaderMin) * position / kMinus12;
  if (position < kUnity) return -12.f + 12.f * (position - kMinus12) / (kUnity - kMinus12);
  return kFaderMax * (position - kUnity) / (1.f - kUnity);
}

std::wstring levelText(float db) {
  if (db <= kFaderMin) return L"−∞ dB";
  wchar_t text[24];
  std::swprintf(text, std::size(text), L"%+.1f dB", std::fabs(db) < 0.05f ? 0.f : db);
  return text;
}

std::wstring panText(float pan) {
  const int amount = int(std::lround(pan * 100.f));
  if (!amount) return L"C";
  return (amount < 0 ? L"L " : L"R ") + std::to_wstring(std::abs(amount));
}

std::wstring channelName(const PatchMixerChannel& channel) {
  const auto& source = !channel.left.empty() ? channel.left : !channel.right.empty() ? channel.right : channel.module;
  std::wstring name = widen(source);
  if (name == L"out") return L"Output";
  if (name.size() > 4 && name.compare(name.size() - 4, 4, L"_out") == 0) name.resize(name.size() - 4);
  std::replace(name.begin(), name.end(), L'_', L' ');
  if (!name.empty()) name.front() = wchar_t(std::towupper(name.front()));
  return name;
}

void drawMeter(Gfx& gfx, Rect track, float peak) {
  gfx.fillRound(track, 2.f, th::inset);
  const float db = 20.f * std::log10(std::max(peak, 1e-5f));
  const int segments = std::clamp(int(track.h / 9.f), 8, 26);
  const float norm = std::clamp((db + 48.f) / 48.f, 0.f, 1.f);
  const float step = (track.h - 4.f) / float(segments);
  for (int i = 0; i < segments; ++i) {
    const float position = float(i + 1) / float(segments);
    const Color color = position >= 0.99f ? th::bad : position >= 0.83f ? th::warn : th::ok;
    const Rect led{track.x + 1.5f, track.b() - 2.f - step * float(i + 1), track.w - 3.f, step - 1.5f};
    gfx.fill(led, position <= norm ? color : alpha(color, 0.16f));
  }
}

}  // namespace

float FrontPanel::drawMixerLevel(const PatchModule& m, const ModuleDef& d, int index, Rect travel, Color color) {
  const auto& spec = d.params[size_t(index)];
  const PortRef target{m.id, spec.key};
  const uint64_t wid = id(target.module + "/" + spec.key, 57);
  auto links = playLinks(target);
  const bool routing = dragPlayRoute(wid, travel.inset(0.f, -9.f), target, spec, links);
  if (routing || playDetails_ == target)
    gfx.strokeRound(travel.inset(1.f, -9.f), 3.f, alpha(th::mod, 0.7f));

  const float live = engine().paramModulated(target.module, index);
  float level = engine().param(target.module, spec.key);
  float position = faderPosition(level);
  if (ui.fader(wid, travel, position, faderPosition(spec.def), color, !routing,
               std::isfinite(live) ? faderPosition(spec.fromNorm(live)) : -1.f)) {
    level = faderDecibels(position);
    inst.setParam(target.module, spec.key, level);
  }
  if (ui.isHot(wid)) {
    const wchar_t* hint = routing ? L" · Drag for modulation depth" : L" · Double-click to reset";
    ui.tooltip(widen(spec.name) + L" · " + levelText(level) + hint);
    if (!routing && spec.modulatable && ui.rightClickedOn(wid))
      if (const auto* current = patch().find(target.module))
        knobMenu(*current, d, index, {travel.x, ui.in.my, travel.w, 2.f});
  }
  if (playRevealModule_ == target.module && playDetails_ == target) playRevealModule_.clear();
  return level;
}

void FrontPanel::drawMixer(Rect r, const std::vector<PatchMixerChannel>& channels) {
  ui.panelBox(r, L"OUTPUT MIXER", th::copper);
  Rect body = r.inset(9.f, 8.f);
  cutTop(body, 22.f);
  if (body.h < 150.f || body.w <= 0.f) return;

  for (auto it = mixerMeters_.begin(); it != mixerMeters_.end();) {
    if (ui.time - it->second.seen > 2.f) it = mixerMeters_.erase(it);
    else ++it;
  }
  const float masterWidth = channels.empty() ? body.w :
      std::clamp(body.w / float(channels.size() + 1), kStripMinWidth, 84.f);
  Rect master = cutRight(body, std::min(masterWidth, body.w), channels.empty() ? 0.f : 8.f);
  if (!channels.empty() && body.w > 0.f) {
    const float count = float(channels.size());
    const float stripWidth = std::max(kStripMinWidth, (body.w - kStripGap * (count - 1.f)) / count);
    const float contentWidth = (stripWidth + kStripGap) * count - kStripGap;
    const float maxScroll = std::max(0.f, contentWidth - body.w);
    if (body.contains(ui.in.mx, ui.in.my) && maxScroll > 0.f && !ui.in.ctrl && !ui.mouseBlocked() &&
        !ui.anyActive() && ui.in.wheel != 0.f) {
      mixerScroll_ -= ui.in.wheel * (stripWidth + kStripGap);
      ui.in.wheel = 0.f;
    }
    mixerScroll_ = std::clamp(mixerScroll_, 0.f, maxScroll);
    Rect bank = body;
    if (maxScroll > 0.f) {
      const Rect rail = cutBottom(bank, 3.f, 4.f);
      master.h = bank.h;
      const float width = rail.w * rail.w / contentWidth;
      gfx.fillRound(rail, 1.5f, th::inset);
      gfx.fillRound({rail.x + (rail.w - width) * mixerScroll_ / maxScroll, rail.y, width, rail.h}, 1.5f, th::borderHi);
    }
    gfx.pushClip(bank);
    ui.setHitClip(bank);
    float x = bank.x - mixerScroll_;
    for (const auto& channel : channels) {
      const Rect strip{x, bank.y, stripWidth, bank.h};
      if (strip.r() > bank.x && strip.x < bank.r()) drawMixerStrip(strip, &channel);
      x += stripWidth + kStripGap;
    }
    ui.clearHitClip();
    gfx.popClip();
  }
  drawMixerStrip(master, nullptr);
}

void FrontPanel::drawMixerStrip(Rect strip, const PatchMixerChannel* channel) {
  const bool master = channel == nullptr;
  const PatchModule* module = master ? nullptr : patch().find(channel->module);
  const ModuleDef* def = module ? findModule(module->type) : nullptr;
  if (!master && !def) return;
  const bool final = channel && channel->input >= 0;
  const std::string n = final ? std::to_string(channel->input + 1) : "";
  const std::string key = master ? "master" : "output/" + channel->module + "/" + n;
  const Color color = master ? th::copper : th::glass;
  gfx.fillRound(strip, 4.f, master ? rgb(0x241C19) : th::panelHi);
  gfx.strokeRound(strip, 4.f, master ? alpha(th::copper, 0.54f) : th::border);

  Rect body = strip.inset(5.f, 6.f);
  const Rect header = cutTop(body, 21.f, 3.f);
  std::wstring name = master ? L"Master" : channelName(*channel);
  gfx.text(name, header, Font::Bold, master ? th::copper : th::text, HA::C);
  if (ui.hit(id(key + "/title"), header)) {
    if (final) {
      std::wstring feed = L"Input " + widen(n) + L" · " + widen(channel->left.empty() ? channel->right : channel->left);
      if (!channel->left.empty() && !channel->right.empty() && channel->right != channel->left)
        feed += L" / " + widen(channel->right);
      ui.tooltip(feed);
    } else {
      ui.tooltip(master ? L"Stereo output to the audio device" : widen(channel->module));
    }
    if (!master && ui.in.dbl && host.select) {
      host.select(channel->module);
      setPage(PatchPage);
    }
  }

  const std::string panKey = "pan" + n;
  float pan = master ? engine().masterPan() : engine().param(channel->module, panKey);
  float panPosition = (pan + 1.f) * 0.5f;
  const Rect dial = cutTop(body, 37.f);
  const uint64_t panId = id(key + "/balance");
  if (ui.knob(panId, dial.cx(), dial.cy(), 14.f, panPosition, 0.5f, color, false, ui.in.ctrl)) {
    pan = 2.f * panPosition - 1.f;
    if (master) engine().setMasterPan(pan);
    else inst.setParam(channel->module, panKey, pan);
  }
  gfx.text(panText(pan), cutTop(body, 14.f, 4.f), Font::MonoSmall, th::dim, HA::C);
  if (ui.isHot(panId)) ui.tooltip(L"Pan · " + panText(pan) + L" · Double-click to center");

  const std::string muteKey = "mute" + n;
  bool muted = master ? engine().masterMuted() : engine().param(channel->module, muteKey) > 0.5f;
  const Rect mute = cutTop(body, 22.f, 6.f);
  const uint64_t muteId = id(key + "/mute");
  const bool muteHot = ui.hit(muteId, mute);
  ui.pressedOn(muteId);
  if (ui.clickedOn(muteId)) {
    muted = !muted;
    if (master) engine().setMasterMuted(muted);
    else inst.setParam(channel->module, muteKey, muted ? 1.f : 0.f);
  }
  gfx.fillRound(mute, 3.f, muted ? alpha(th::bad, 0.3f) : muteHot ? th::borderHi : th::inset);
  gfx.strokeRound(mute, 3.f, muted ? th::bad : th::borderHi);
  gfx.text(L"MUTE", mute, Font::Label, muted ? th::text : th::dim, HA::C);
  if (muteHot) ui.cursor = IDC_HAND;

  const Rect clip = cutTop(body, 16.f);
  const Rect footer = cutBottom(body, 24.f);
  if (body.h < 25.f) return;
  const Rect meters = cutRight(body, 18.f, 2.f).inset(0.f, 9.f);
  const Rect track = body.inset(0.f, 9.f);
  constexpr float ticks[] = {12.f, 6.f, 0.f, -6.f, -12.f, -24.f, -36.f, kFaderMin};
  for (const float db : ticks) {
    const float y = track.b() - faderPosition(db) * track.h;
    const float width = db == 0.f ? 7.f : 4.f;
    gfx.line(track.x, y, track.x + width, y, db == 0.f ? color : th::borderHi);
    gfx.line(track.r() - width, y, track.r(), y, db == 0.f ? color : th::borderHi);
  }

  float level;
  if (master) {
    level = 20.f * std::log10(std::max(engine().masterGain(), 0.001f));
    float position = faderPosition(level);
    const uint64_t faderId = id(key + "/level");
    if (ui.fader(faderId, track, position, kUnity, color)) {
      level = faderDecibels(position);
      engine().setMasterGain(position == 0.f ? 0.f : std::pow(10.f, level / 20.f));
    }
    if (ui.isHot(faderId)) ui.tooltip(L"Master level · " + levelText(level) + L" · Double-click for unity");
  } else {
    const int index = def->paramIndex(final ? "lvl" + n : "vol");
    level = drawMixerLevel(*module, *def, index, track, color);
  }

  const StereoPeaks peaks = master ? engine().masterPeaks() :
      engine().mixerPeaks(channel->module, final ? channel->input : 0);
  const auto meterId = id(key + "/peak/" + (final ? channel->left + "/" + channel->right : ""));
  auto& state = mixerMeters_[meterId];
  const float decay = std::exp(-float(std::max(0.0, ui.time - state.seen)) / 0.26f);
  state.seen = ui.time;
  state.peak.left = std::max(peaks.left, state.peak.left * decay);
  state.peak.right = std::max(peaks.right, state.peak.right * decay);
  if (peaks.left >= 1.f) state.clipUntil[0] = ui.time + 1.6;
  if (peaks.right >= 1.f) state.clipUntil[1] = ui.time + 1.6;

  const bool clipHot = ui.hit(meterId, clip);
  ui.pressedOn(meterId);
  if (ui.clickedOn(meterId)) state.clipUntil = {};
  if (clipHot) {
    ui.cursor = IDC_HAND;
    ui.tooltip(L"Clip at 0 dBFS · Click to clear");
  }
  const std::array<float, 2> display{state.peak.left, state.peak.right};
  const float meterW = (meters.w - 2.f) * 0.5f;
  gfx.text(L"CLIP", {clip.x, clip.y, meters.x - clip.x - 2.f, clip.h}, Font::Tiny, th::dim, HA::C);
  for (size_t i = 0; i < display.size(); ++i) {
    const Rect rail{meters.x + float(i) * (meterW + 2.f), meters.y, meterW, meters.h};
    const bool clipped = state.clipUntil[i] > ui.time;
    gfx.fillRound({rail.x, clip.cy() - 3.f, rail.w, 6.f}, 2.f, clipped ? th::bad : rgb(0x45282B));
    drawMeter(gfx, rail, display[i]);
    gfx.text(i == 0 ? L"L" : L"R", {rail.x, rail.b() + 8.f, rail.w, 12.f}, Font::Tiny, th::dim, HA::C);
  }
  gfx.text(levelText(level), {footer.x, footer.y + 6.f, footer.w, footer.h - 6.f}, Font::MonoSmall, th::text, HA::C);
}

}  // namespace alembic::win
