#pragma once
// MIDI logs as CSV (ported from MIDI2Sound's MidiLogger): live recording of
// every incoming UMP on a background writer thread, and a one-shot export of
// packets already held (the Monitor page's buffer).
//
// One row per packet:
//   index,time_us,delta_us,source,mt,group,channel,type,words_hex,description
//
// Threads:
//  - MidiLog::log: any thread (MIDI callbacks, the on-screen keys). Lock-free
//    and allocation-free: one atomic load when not recording, otherwise a push
//    into a bounded MPSC queue (a full queue drops the packet and counts it).
//  - The writer thread formats and writes. Nothing touches the disk on a MIDI
//    or audio thread.
//  - start / stop / path: control thread.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/queue.h"
#include "core/ump.h"

namespace alembic {

namespace csvlog {
// Display name (UTF-8) for a Ump::source. Called on the writer thread for each
// source the first time it appears, so it must be thread-safe.
using SourceNameFn = std::function<std::string(uint16_t)>;

// The comment lines and column header that start every file.
std::string header(const std::string& title, uint64_t timeBaseMicros);
// Appends one row. `timeBaseMicros` is subtracted from the packet time.
void appendRow(std::string& out, uint64_t index, const Ump& p, uint64_t timeBaseMicros, int64_t deltaUs,
               const std::string& source);
// "On-screen keys", "Clip Player", or `fn(source)`, or the number.
std::string sourceLabel(uint16_t source, const SourceNameFn& fn);
// A path as UTF-8 (C++17 and C++20).
std::string pathText(const std::filesystem::path& p);
// Local wall-clock time, "2026-11-30T18:21:07".
std::string localTimestamp();
// Local wall-clock time for file names, "20261130_182107".
std::string fileTimestamp();

struct Row {
  Ump p;
  int64_t deltaUs = 0;
};
// Writes a complete file (header, rows, footer). Control thread.
bool writeFile(const std::filesystem::path& file, const std::vector<Row>& rows, const SourceNameFn& names,
               uint64_t timeBaseMicros, const std::string& title, std::string* error);
}  // namespace csvlog

class MidiLog {
 public:
  MidiLog();
  ~MidiLog();  // stops and flushes
  MidiLog(const MidiLog&) = delete;
  MidiLog& operator=(const MidiLog&) = delete;

  // Control thread. Creates `file` (and its folder) and starts recording.
  // Times in the file count from `timeBaseMicros`. Stops a running log first.
  bool start(const std::filesystem::path& file, csvlog::SourceNameFn names, uint64_t timeBaseMicros,
             std::string* error);
  // Control thread. Writes everything queued, a footer line, and closes the file.
  void stop();
  bool recording() const { return recording_.load(std::memory_order_acquire); }
  std::filesystem::path path() const;
  uint64_t count() const { return queued_.load(std::memory_order_relaxed); }    // packets accepted
  uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }  // lost to a full queue

  // Any thread; see the header comment.
  void log(const Ump& p) {
    if (!recording_.load(std::memory_order_acquire)) return;
    if (queue_->push(p))
      queued_.fetch_add(1, std::memory_order_relaxed);
    else
      dropped_.fetch_add(1, std::memory_order_relaxed);
  }

 private:
  static constexpr size_t kQueue = 65536;
  using Queue = MpscQueue<Ump, kQueue>;
  void writerLoop();
  void drain();

  std::unique_ptr<Queue> queue_;  // allocated on the first start(), kept until destruction
  std::atomic<bool> recording_{false};
  std::atomic<uint64_t> queued_{0}, dropped_{0};

  mutable std::mutex stateMutex_;  // start / stop / path
  std::filesystem::path path_;
  std::thread writer_;
  std::mutex wakeMutex_;
  std::condition_variable wake_;
  bool stopRequested_ = false;

  // Writer-thread state.
  struct Writer;
  std::unique_ptr<Writer> w_;
};

}  // namespace alembic
