#include "host/presets.h"

#include "host/preset_builder.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <sstream>
#include <utility>

namespace alembic {

namespace presetdetail {
std::vector<std::string>& problemLog() {
  static std::vector<std::string> log;
  return log;
}
}  // namespace presetdetail

using presetdetail::problemLog;

std::vector<std::string> factoryPatchProblems() {
  problemLog().clear();
  factoryPatches();
  return problemLog();
}

std::vector<Patch> factoryPatches() {
  std::vector<Patch> v;
  // 1..3: Funk Clav, Echo Pluck and Tape Memory (presets_library.cpp).
  presetdetail::addLibraryPresets(v);
  // 4..11: the Launchpad pressure pads (presets_pressure.cpp).
  presetdetail::addPressurePresets(v);
  return v;
}

PresetBank::PresetBank() {
  for (auto& p : factoryPatches()) presets_.push_back(Preset{std::move(p), true, {}});
}

namespace {
// UTF-8 <-> path, the same in C++17 and C++20 (where u8path is deprecated
// and u8string() returns std::u8string). path::string() would use the ANSI
// code page on Windows and throw on names it can't represent.
#if defined(__cpp_char8_t)
std::filesystem::path pathFromUtf8(const std::string& s) {
  return std::filesystem::path(std::u8string(s.begin(), s.end()));
}
std::string utf8(const std::filesystem::path& p) {
  const std::u8string u = p.u8string();
  return std::string(u.begin(), u.end());
}
#else
std::filesystem::path pathFromUtf8(const std::string& s) { return std::filesystem::u8path(s); }
std::string utf8(const std::filesystem::path& p) { return p.u8string(); }
#endif

std::string safeFileStem(const std::string& name) {
  std::string s;
  for (char c : name) {
    const auto u = static_cast<unsigned char>(c);
    if (std::isalnum(u) || c == ' ' || c == '-' || c == '_') s += c;
    else if (u >= 0x80) s += c;  // keep UTF-8 letters
    else s += '_';
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
  return s.empty() ? "Untitled" : s;
}
}  // namespace

std::vector<std::string> PresetBank::loadUserFolder(const std::filesystem::path& dir) {
  std::vector<std::string> problems;
  presets_.erase(std::remove_if(presets_.begin(), presets_.end(), [](const Preset& p) { return !p.factory; }), presets_.end());
  userDir_ = dir;
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  std::vector<std::filesystem::path> files;
  for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
    const std::string n = utf8(e.path().filename());
    if (e.is_regular_file() && n.size() > 13 && n.substr(n.size() - 13) == ".alembic.json") files.push_back(e.path());
  }
  std::sort(files.begin(), files.end());
  for (const auto& f : files) {
    std::ifstream in(f, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    std::string err;
    const Json j = Json::parse(ss.str(), &err);
    if (!err.empty()) {
      problems.push_back(utf8(f.filename()) + ": " + err);
      continue;
    }
    std::vector<std::string> pr;
    Patch p = Patch::fromJson(j, &pr);
    for (const auto& s : pr) problems.push_back(utf8(f.filename()) + ": " + s);
    presets_.push_back(Preset{std::move(p), false, f});
  }
  return problems;
}

int PresetBank::saveUser(const Patch& patch, std::string* error) {
  if (userDir_.empty()) {
    if (error) *error = "no user preset folder";
    return -1;
  }
  const auto path = userDir_ / pathFromUtf8(safeFileStem(patch.name) + ".alembic.json");
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
      if (error) *error = "cannot write " + utf8(path);
      return -1;
    }
    out << patch.toJson().dump(true);
  }
  for (int i = 0; i < size(); ++i)
    if (!presets_[size_t(i)].factory && presets_[size_t(i)].file == path) {
      presets_[size_t(i)].patch = patch;
      return i;
    }
  presets_.push_back(Preset{patch, false, path});
  return size() - 1;
}

bool PresetBank::removeUser(int index, std::string* error) {
  if (index < 0 || index >= size() || presets_[size_t(index)].factory) {
    if (error) *error = "not a user preset";
    return false;
  }
  std::error_code ec;
  std::filesystem::remove(presets_[size_t(index)].file, ec);
  presets_.erase(presets_.begin() + index);
  return true;
}

int PresetBank::find(const std::string& name) const {
  for (int i = 0; i < size(); ++i)
    if (presets_[size_t(i)].patch.name == name) return i;
  return -1;
}

}  // namespace alembic
