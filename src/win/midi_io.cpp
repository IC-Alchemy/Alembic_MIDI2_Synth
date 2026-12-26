#include "win/midi_io.h"

#include "win/win_common.h"  // windows.h first

#include <cstdlib>

#include "win/midi_backend.h"

namespace alembic::win {

using namespace midi_detail;

struct MidiIo::Impl {
  std::shared_ptr<Dispatcher> dispatcher;
  std::shared_ptr<SourceRegistry> sources = std::make_shared<SourceRegistry>();
  std::unique_ptr<Backend> backend;
};

MidiIo::MidiIo() : impl_(std::make_unique<Impl>()) {}

MidiIo::~MidiIo() {
  if (impl_->backend) impl_->backend->closeAll();
  impl_->backend.reset();
}

bool MidiIo::initialize(Sink sink, std::wstring* status) {
  if (impl_->backend) impl_->backend->closeAll();
  impl_->backend.reset();
  impl_->dispatcher = std::make_shared<Dispatcher>(std::move(sink));

  const char* force = std::getenv("ALEMBIC_FORCE_WINMM");
  const bool forceWinmm = force && force[0] == '1';
  std::wstring s2, s1;
  if (!forceWinmm) impl_->backend = createWmsBackend(impl_->dispatcher, impl_->sources, &s2);
  else s2 = L"Windows MIDI Services skipped (ALEMBIC_FORCE_WINMM=1)";
  if (!impl_->backend) {
    impl_->backend = createWinmmBackend(impl_->dispatcher, impl_->sources, &s1);
    if (status) *status = s2 + L"; " + s1;
  } else if (status) {
    *status = s2;
  }
  return impl_->backend != nullptr;
}

std::wstring MidiIo::backendName() const { return impl_->backend ? impl_->backend->name() : L"(none)"; }
bool MidiIo::usesUmp() const { return impl_->backend && impl_->backend->usesUmp(); }

std::vector<MidiEndpoint> MidiIo::endpoints() {
  return impl_->backend ? impl_->backend->endpoints() : std::vector<MidiEndpoint>{};
}

bool MidiIo::open(const std::wstring& id, std::wstring* error) {
  if (!impl_->backend) {
    if (error) *error = L"MIDI is not initialised";
    return false;
  }
  return impl_->backend->open(id, error);
}

void MidiIo::closeAll() {
  if (impl_->backend) impl_->backend->closeAll();
}

bool MidiIo::maintain(MidiLinkChange* change) { return impl_->backend && impl_->backend->maintain(change); }
bool MidiIo::serviceRunning() const { return !impl_->backend || impl_->backend->serviceRunning(); }

std::vector<std::pair<std::string, uint16_t>> MidiIo::openSources() {
  std::vector<std::pair<std::string, uint16_t>> out;
  if (!impl_->backend) return out;
  for (const auto& e : impl_->backend->opened()) out.emplace_back(narrow(e.name), e.source);
  return out;
}

std::wstring MidiIo::sourceName(uint16_t source) const {
  if (source == kSourceUi) return L"On-screen keyboard";
  std::wstring n;
  if (impl_->sources->name(source, &n)) return n;
  return L"Source " + std::to_wstring(source);
}

bool MidiIo::sendSysEx(uint16_t source, uint8_t group, const uint8_t* payload, size_t size, std::wstring* error) {
  if (!impl_->backend) {
    if (error) *error = L"MIDI is not initialised";
    return false;
  }
  return impl_->backend->sendSysEx(source, group, payload, size, error);
}

}  // namespace alembic::win
