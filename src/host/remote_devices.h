#pragma once
// MIDI-CI devices Alembic drives as an Initiator: what the UI's Launchpad and
// MIDI-CI pages show and edit.
//
// For each device that answers Discovery with Property Exchange, Alembic reads
// its ResourceList. A device that offers X-ScaleSettings / X-PlayOptions /
// X-SurfaceSettings (the Launchpad Pro MIDI 2.0 firmware; the surface holds the
// split and the second half's palette and channel) gets those read, subscribed
// to and kept current, plus X-ScaleList for the scale names and, on firmware with
// intonation, X-TuningList for the tuning library. Changes from the UI are sent
// as a Set of the whole resource (the cached copy with the one member
// changed) and shown at once; a refused Set re-reads the resource so the
// screen never lies for long.
//
// Control thread only.

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "ci/ci_initiator.h"
#include "core/json.h"

namespace alembic {

namespace ci {
class Responder;
}

struct RemoteResource {
  std::string name;
  bool canSet = false;
  bool canSetPartial = false;
  bool canSubscribe = false;
  Json schema;  // the resource's "schema" from ResourceList, or null
};

struct RemoteView {
  uint32_t muid = 0;
  uint16_t source = 0;
  std::string name;
  bool launchpad = false;
  bool ready = false;  // ResourceList read
  std::vector<RemoteResource> resources;
  Json scale;  // X-ScaleSettings (object) once read
  Json play;   // X-PlayOptions (object) once read
  Json surface;  // X-SurfaceSettings (object) once read: palette, splitMode, upperPalette, upperChannel
  std::vector<std::string> scaleNames;
  Json tuningList;  // X-TuningList (array) once read, from firmware with intonation
  std::map<std::string, std::string> lastBody;  // last body seen per resource (the browser)
  std::string status;                           // the last error or note, for the UI
  const RemoteResource* resource(const std::string& n) const;
  // Enum strings for a member of a resource's schema (e.g. "pressureMode"), from ResourceList.
  std::vector<std::string> enumOf(const std::string& resource, const std::string& member) const;
  // Integer range of a member, from the schema; false if none.
  bool rangeOf(const std::string& resource, const std::string& member, int* lo, int* hi) const;
};

class RemoteDevices {
 public:
  static constexpr const char* kScale = "X-ScaleSettings";
  static constexpr const char* kPlay = "X-PlayOptions";
  static constexpr const char* kSurface = "X-SurfaceSettings";
  static constexpr const char* kScaleList = "X-ScaleList";
  static constexpr const char* kTuningList = "X-TuningList";

  RemoteDevices(ci::Initiator::SendFn send, std::function<uint32_t()> muid, uint32_t maxSysEx);
  ci::Initiator& initiator() { return initiator_; }

  void discover(uint16_t source, uint8_t group) { initiator_.discover(source, group); }
  void forgetSource(uint16_t source) { initiator_.forgetSource(source); }
  void tick() { initiator_.tick(); }

  const std::vector<RemoteView>& views() const { return views_; }
  const RemoteView* view(uint32_t muid) const;
  // First device that offers X-ScaleSettings, or null.
  const RemoteView* firstLaunchpad() const;

  // Sets one member of X-ScaleSettings / X-PlayOptions / X-SurfaceSettings (or any settable object resource).
  bool change(uint32_t muid, const std::string& resource, const std::string& member, const Json& value);
  // Sets several members in one Set (an object of member: value), e.g. a
  // tuning together with a scale the new tuning offers.
  bool changeMembers(uint32_t muid, const std::string& resource, const Json& members);
  // Re-reads a resource (the browser's Get button).
  bool refresh(uint32_t muid, const std::string& resource);
  // Bumps whenever anything shown changes, so the UI knows to repaint.
  uint64_t revision() const { return revision_; }

 private:
  RemoteView* find(uint32_t muid);
  void onDevice(const ci::RemoteDevice& d, ci::Initiator::DeviceEvent e);
  void readResourceList(uint32_t muid);
  void absorb(uint32_t muid, const std::string& resource, const std::string& body);

  ci::Initiator initiator_;
  std::vector<RemoteView> views_;
  uint64_t revision_ = 1;
};

}  // namespace alembic
