// Ported from MIDI2Sound's midi/midi_logger.cpp. Changes: portable (no Win32),
// producers push into a lock-free MPSC queue instead of an SPSC queue behind a
// spin lock, and the CSV formatting is shared with the Monitor page's export.
#include "core/midi_log.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <unordered_map>

#include "core/ump_text.h"

namespace alembic {

namespace csvlog {

std::string pathText(const std::filesystem::path& p) {
  const auto s = p.u8string();  // std::u8string in C++20
  return std::string(s.begin(), s.end());
}

namespace {

void appendField(std::string& out, const std::string& f) {
  if (f.find_first_of(",\"\r\n") == std::string::npos) {
    out += f;
    return;
  }
  out += '"';
  for (char c : f) {
    if (c == '"') out += '"';
    out += c;
  }
  out += '"';
}

std::tm localNow() {
  const std::time_t t = std::time(nullptr);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  return tm;
}

}  // namespace

std::string localTimestamp() {
  const std::tm tm = localNow();
  char b[32];
  std::strftime(b, sizeof(b), "%Y-%m-%dT%H:%M:%S", &tm);
  return b;
}

std::string fileTimestamp() {
  const std::tm tm = localNow();
  char b[32];
  std::strftime(b, sizeof(b), "%Y%m%d_%H%M%S", &tm);
  return b;
}

std::string header(const std::string& title, uint64_t timeBaseMicros) {
  std::string s = "# Alembic " + title + "\n# written " + localTimestamp() + "\n";
  char b[160];
  std::snprintf(b, sizeof(b), "# time_us = microseconds since host clock %llu us (as on the Monitor page)\n",
                static_cast<unsigned long long>(timeBaseMicros));
  s += b;
  s += "# mt = UMP message type (hex); group blank for groupless types; channel 1..16, blank if not a channel message\n";
  s += "index,time_us,delta_us,source,mt,group,channel,type,words_hex,description\n";
  return s;
}

void appendRow(std::string& out, uint64_t index, const Ump& p, uint64_t timeBaseMicros, int64_t deltaUs,
               const std::string& source) {
  const uint64_t t = p.timeMicros > timeBaseMicros ? p.timeMicros - timeBaseMicros : 0;
  char tmp[96];
  std::snprintf(tmp, sizeof(tmp), "%llu,%llu,%lld,", static_cast<unsigned long long>(index),
                static_cast<unsigned long long>(t), static_cast<long long>(deltaUs));
  out += tmp;
  appendField(out, source);
  const uint8_t mt = umpMt(p);
  if (mt == 0x2 || mt == 0x4)
    std::snprintf(tmp, sizeof(tmp), ",%X,%u,%u,", unsigned(mt), unsigned(umpGroup(p)), unsigned(umpChannel(p)) + 1u);
  else if (mt == 0x0 || mt == 0xF)  // groupless
    std::snprintf(tmp, sizeof(tmp), ",%X,,,", unsigned(mt));
  else
    std::snprintf(tmp, sizeof(tmp), ",%X,%u,,", unsigned(mt), unsigned(umpGroup(p)));
  out += tmp;
  appendField(out, umpTypeName(p));
  out += ',';
  appendField(out, umpHex(p));
  out += ',';
  appendField(out, umpDescribe(p));
  out += '\n';
}

std::string sourceLabel(uint16_t source, const SourceNameFn& fn) {
  if (source == kSourceUi) return "On-screen keys";
  if (source == kSourceMidiClip) return "Clip Player";
  std::string name = fn ? fn(source) : std::string();
  return name.empty() ? std::to_string(source) : name;
}

bool writeFile(const std::filesystem::path& file, const std::vector<Row>& rows, const SourceNameFn& names,
               uint64_t timeBaseMicros, const std::string& title, std::string* error) {
  std::error_code ec;
  if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
  std::ofstream f(file, std::ios::binary | std::ios::trunc);
  if (!f) {
    if (error) *error = "Couldn't create " + pathText(file.filename());
    return false;
  }
  std::unordered_map<uint16_t, std::string> nameCache;
  std::string buf = header(title, timeBaseMicros);
  uint64_t index = 0;
  for (const Row& r : rows) {
    auto it = nameCache.find(r.p.source);
    if (it == nameCache.end()) it = nameCache.emplace(r.p.source, sourceLabel(r.p.source, names)).first;
    appendRow(buf, ++index, r.p, timeBaseMicros, r.deltaUs, it->second);
    if (buf.size() > (1u << 20)) {
      f.write(buf.data(), std::streamsize(buf.size()));
      buf.clear();
    }
  }
  char tail[64];
  std::snprintf(tail, sizeof(tail), "# end packets=%llu\n", static_cast<unsigned long long>(index));
  buf += tail;
  f.write(buf.data(), std::streamsize(buf.size()));
  f.flush();
  if (!f) {
    if (error) *error = "Couldn't write " + pathText(file.filename());
    return false;
  }
  return true;
}

}  // namespace csvlog

// ---------------------------------------------------------------------------- MidiLog

struct MidiLog::Writer {
  std::ofstream file;
  csvlog::SourceNameFn names;
  uint64_t timeBase = 0;
  uint64_t written = 0;
  uint64_t lastTime = 0;
  bool haveLast = false;
  std::unordered_map<uint16_t, std::string> nameCache;
  std::string buf;

  void row(const Ump& p) {
    const int64_t delta = haveLast ? int64_t(p.timeMicros) - int64_t(lastTime) : 0;
    lastTime = p.timeMicros;
    haveLast = true;
    auto it = nameCache.find(p.source);
    if (it == nameCache.end()) it = nameCache.emplace(p.source, csvlog::sourceLabel(p.source, names)).first;
    csvlog::appendRow(buf, ++written, p, timeBase, delta, it->second);
  }
  void flushBuffer() {
    if (buf.empty()) return;
    file.write(buf.data(), std::streamsize(buf.size()));
    buf.clear();
  }
};

MidiLog::MidiLog() = default;

MidiLog::~MidiLog() { stop(); }

std::filesystem::path MidiLog::path() const {
  std::lock_guard<std::mutex> lock(stateMutex_);
  return path_;
}

bool MidiLog::start(const std::filesystem::path& file, csvlog::SourceNameFn names, uint64_t timeBaseMicros,
                    std::string* error) {
  stop();
  std::lock_guard<std::mutex> lock(stateMutex_);
  std::error_code ec;
  if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
  auto w = std::make_unique<Writer>();
  w->file.open(file, std::ios::binary | std::ios::trunc);
  if (!w->file) {
    if (error) *error = "Couldn't create " + csvlog::pathText(file);
    return false;
  }
  w->names = std::move(names);
  w->timeBase = timeBaseMicros;
  w->buf = csvlog::header("UMP log", timeBaseMicros);
  w->buf.reserve(1u << 20);
  w->flushBuffer();
  w->file.flush();

  if (!queue_) queue_ = std::make_unique<Queue>();
  Ump stale;  // a packet pushed by a producer that raced the last stop()
  while (queue_->pop(stale)) {
  }
  w_ = std::move(w);
  path_ = file;
  queued_.store(0, std::memory_order_relaxed);
  dropped_.store(0, std::memory_order_relaxed);
  stopRequested_ = false;
  writer_ = std::thread([this] { writerLoop(); });
  recording_.store(true, std::memory_order_release);
  return true;
}

void MidiLog::stop() {
  std::lock_guard<std::mutex> lock(stateMutex_);
  if (!writer_.joinable()) return;
  recording_.store(false, std::memory_order_release);
  {
    std::lock_guard<std::mutex> wl(wakeMutex_);
    stopRequested_ = true;
  }
  wake_.notify_all();
  writer_.join();  // the writer drains what is queued before it exits
  char tail[96];
  std::snprintf(tail, sizeof(tail), "# end packets=%llu dropped=%llu\n",
                static_cast<unsigned long long>(w_->written),
                static_cast<unsigned long long>(dropped_.load(std::memory_order_relaxed)));
  w_->buf += tail;
  w_->flushBuffer();
  w_->file.close();
  w_.reset();
}

void MidiLog::drain() {
  Ump p;
  while (queue_->pop(p)) {
    w_->row(p);
    if (w_->buf.size() > (1u << 20)) w_->flushBuffer();
  }
  w_->flushBuffer();
}

void MidiLog::writerLoop() {
  using clock = std::chrono::steady_clock;
  auto lastFlush = clock::now();
  std::unique_lock<std::mutex> lock(wakeMutex_);
  for (;;) {
    wake_.wait_for(lock, std::chrono::milliseconds(20), [this] { return stopRequested_; });
    const bool stopping = stopRequested_;
    lock.unlock();
    drain();
    const auto now = clock::now();
    if (now - lastFlush >= std::chrono::milliseconds(200)) {
      w_->file.flush();  // hand data to the OS so a crash keeps it
      lastFlush = now;
    }
    lock.lock();
    if (stopping) break;
  }
}

}  // namespace alembic
