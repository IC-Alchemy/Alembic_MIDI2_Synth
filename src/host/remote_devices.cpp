#include "host/remote_devices.h"

#include <algorithm>
#include <cstdio>

namespace alembic {

namespace {
std::string hex7(uint32_t v) {
  char b[16];
  std::snprintf(b, sizeof b, "%07X", unsigned(v));
  return b;
}
}  // namespace

const RemoteResource* RemoteView::resource(const std::string& n) const {
  for (const auto& r : resources)
    if (r.name == n) return &r;
  return nullptr;
}

std::vector<std::string> RemoteView::enumOf(const std::string& res, const std::string& member) const {
  std::vector<std::string> out;
  const RemoteResource* r = resource(res);
  if (!r) return out;
  for (const auto& v : r->schema["properties"][member]["enum"].items())
    if (v.isString()) out.push_back(v.asString());
  return out;
}

bool RemoteView::rangeOf(const std::string& res, const std::string& member, int* lo, int* hi) const {
  const RemoteResource* r = resource(res);
  if (!r) return false;
  const Json& p = r->schema["properties"][member];
  if (!p["minimum"].isNumber() || !p["maximum"].isNumber()) return false;
  *lo = p["minimum"].asInt();
  *hi = p["maximum"].asInt();
  return true;
}

RemoteDevices::RemoteDevices(ci::Initiator::SendFn send, std::function<uint32_t()> muid, uint32_t maxSysEx)
    : initiator_(std::move(send), std::move(muid), maxSysEx) {
  initiator_.onDevice([this](const ci::RemoteDevice& d, ci::Initiator::DeviceEvent e) { onDevice(d, e); });
  initiator_.onUpdate([this](uint32_t muid, const std::string& resource, const std::string& command, const std::string& body) {
    if (command == "full") {
      absorb(muid, resource, body);
    } else {
      refresh(muid, resource);  // "notify" (and "partial", which we do not merge): read it again
    }
  });
}

RemoteView* RemoteDevices::find(uint32_t muid) {
  for (auto& v : views_)
    if (v.muid == muid) return &v;
  return nullptr;
}

const RemoteView* RemoteDevices::view(uint32_t muid) const {
  for (const auto& v : views_)
    if (v.muid == muid) return &v;
  return nullptr;
}

const RemoteView* RemoteDevices::firstLaunchpad() const {
  for (const auto& v : views_)
    if (v.resource(kScale) || v.resource(kPlay)) return &v;
  return nullptr;
}

void RemoteDevices::onDevice(const ci::RemoteDevice& d, ci::Initiator::DeviceEvent e) {
  ++revision_;
  if (e == ci::Initiator::DeviceEvent::Gone) {
    views_.erase(std::remove_if(views_.begin(), views_.end(), [&](const RemoteView& v) { return v.muid == d.muid; }),
                 views_.end());
    return;
  }
  RemoteView* v = find(d.muid);
  if (!v) {
    // A device that came back under a new MUID on the same endpoint replaces its old entry.
    views_.erase(std::remove_if(views_.begin(), views_.end(),
                                [&](const RemoteView& o) { return o.source == d.source && o.launchpad && d.isLaunchpadProMidi2(); }),
                 views_.end());
    views_.push_back(RemoteView{});
    v = &views_.back();
    v->muid = d.muid;
  }
  v->source = d.source;
  v->launchpad = d.isLaunchpadProMidi2();
  v->name = v->launchpad ? "Launchpad Pro MIDI 2.0" : "MIDI-CI device " + hex7(d.muid);
  if (e == ci::Initiator::DeviceEvent::Ready) {
    v->status = "reading resources";
    readResourceList(d.muid);
  } else if (!(d.categories & 0x08)) {  // no Property Exchange
    v->status = "no Property Exchange";
  }
}

void RemoteDevices::readResourceList(uint32_t muid) {
  initiator_.get(muid, "ResourceList", [this, muid](const ci::PeResult& r) {
    RemoteView* v = find(muid);
    if (!v) return;
    ++revision_;
    if (r.status != 200) {
      v->status = "ResourceList: " + (r.status ? std::to_string(r.status) : r.header["message"].asString("no reply"));
      return;
    }
    std::string err;
    const Json list = Json::parse(r.body, &err);
    v->lastBody["ResourceList"] = r.body;
    v->resources.clear();
    for (const auto& item : list.items()) {
      RemoteResource rr;
      rr.name = item["resource"].asString("");
      if (rr.name.empty()) continue;
      const std::string cs = item["canSet"].asString("none");
      rr.canSet = cs == "full" || cs == "partial";
      rr.canSetPartial = cs == "partial";
      rr.canSubscribe = item["canSubscribe"].asBool(false);
      rr.schema = item["schema"];
      v->resources.push_back(std::move(rr));
    }
    v->ready = true;
    v->status.clear();
    if (v->resource(kScaleList)) refresh(muid, kScaleList);
    if (v->resource(kTuningList)) refresh(muid, kTuningList);
    for (const char* res : {kScale, kPlay, kSurface}) {
      const RemoteResource* rr = v->resource(res);
      if (!rr) continue;
      refresh(muid, res);
      if (rr->canSubscribe) initiator_.subscribe(muid, res, [this, muid, res](const ci::PeResult& s) {
        RemoteView* w = find(muid);
        if (w && s.status != 200) {
          w->status = std::string(res) + " subscription refused";
          ++revision_;
        }
      });
    }
  });
}

void RemoteDevices::absorb(uint32_t muid, const std::string& resource, const std::string& body) {
  RemoteView* v = find(muid);
  if (!v) return;
  ++revision_;
  v->lastBody[resource] = body;
  std::string err;
  Json j = Json::parse(body, &err);
  if (!err.empty()) return;
  if (resource == kScale && j.isObject()) v->scale = std::move(j);
  else if (resource == kPlay && j.isObject()) v->play = std::move(j);
  else if (resource == kSurface && j.isObject()) v->surface = std::move(j);
  else if (resource == kTuningList && j.isArray()) v->tuningList = std::move(j);
  else if (resource == kScaleList && j.isArray()) {
    v->scaleNames.clear();
    for (const auto& s : j.items()) v->scaleNames.push_back(s.isObject() ? s["name"].asString("?") : s.asString("?"));
  }
}

bool RemoteDevices::refresh(uint32_t muid, const std::string& resource) {
  return initiator_.get(muid, resource, [this, muid, resource](const ci::PeResult& r) {
    if (r.status == 200) {
      absorb(muid, resource, r.body);
    } else if (RemoteView* v = find(muid)) {
      v->status = resource + ": " + (r.status ? std::to_string(r.status) : r.header["message"].asString("no reply"));
      ++revision_;
    }
  });
}

bool RemoteDevices::change(uint32_t muid, const std::string& resource, const std::string& member, const Json& value) {
  Json one = Json::object();
  one.set(member, value);
  return changeMembers(muid, resource, one);
}

bool RemoteDevices::changeMembers(uint32_t muid, const std::string& resource, const Json& members) {
  RemoteView* v = find(muid);
  if (!v || !members.isObject()) return false;
  const RemoteResource* rr = v->resource(resource);
  if (!rr || !rr->canSet) return false;
  Json* cached = resource == kScale     ? &v->scale
                 : resource == kPlay    ? &v->play
                 : resource == kSurface ? &v->surface
                                        : nullptr;
  Json body = Json::object();
  if (cached && cached->isObject()) {
    for (const auto& kv : cached->members()) body.set(kv.first, kv.second);
  }
  std::string member;
  for (const auto& kv : members.members()) {
    body.set(kv.first, kv.second);
    member += (member.empty() ? "" : ", ") + kv.first;
  }
  if (cached) *cached = body;  // show it now
  ++revision_;
  Json payload = Json::object();
  if (rr->canSetPartial) {
    for (const auto& kv : members.members()) {
      std::string path = "/";
      for (char c : kv.first) {
        if (c == '~') path += "~0";
        else if (c == '/') path += "~1";
        else path += c;
      }
      payload.set(std::move(path), kv.second);
    }
  } else {
    payload = std::move(body);
  }
  return initiator_.set(muid, resource, payload.dump(), [this, muid, resource, member](const ci::PeResult& r) {
    RemoteView* w = find(muid);
    if (!w) return;
    ++revision_;
    if (r.status == 200) {
      w->status.clear();
      return;
    }
    w->status = "The device refused " + member + " (" +
                (r.status ? std::to_string(r.status) : r.header["message"].asString("no reply")) + ")";
    refresh(muid, resource);
  }, rr->canSetPartial);
}

}  // namespace alembic
