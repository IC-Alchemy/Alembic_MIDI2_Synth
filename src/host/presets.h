#pragma once
// Preset bank: the factory patches compiled into the app, then the user's
// patch files (*.alembic.json) from a folder. Program numbers index this list
// in order (bank = index / 128, program = index % 128).

#include <filesystem>
#include <string>
#include <vector>

#include "core/patch.h"
#include "core/patch_layout.h"

namespace alembic {

struct Preset {
  Patch patch;
  bool factory = true;
  std::filesystem::path file;  // user presets only
};

// The factory set: Funk Clav, Echo Pluck and Tape Memory, then the eight
// Launchpad pressure pads.
std::vector<Patch> factoryPatches();
// What sanitize() had to drop from the factory set (should be empty; tests check).
std::vector<std::string> factoryPatchProblems();

// Tidy: columns left to right by signal depth, each column ordered to cut cable
// crossings and lined up so cables run straight where they can. Modules that take
// more modulation than they send lean slightly lower, senders slightly higher.
// Several parts get a band each. Used by the factory set and the editor's Tidy.
// See patch_autolayout.cpp.
void autoLayout(Patch& p);

class PresetBank {
 public:
  PresetBank();
  // Loads the user folder (created if missing). Returns problems found.
  std::vector<std::string> loadUserFolder(const std::filesystem::path& dir);
  // Saves `patch` as a user preset (file name from the patch name). Returns
  // its index, or -1 on failure.
  int saveUser(const Patch& patch, std::string* error = nullptr);
  bool removeUser(int index, std::string* error = nullptr);

  int size() const { return int(presets_.size()); }
  const Preset& at(int i) const { return presets_[size_t(i)]; }
  int find(const std::string& name) const;
  const std::filesystem::path& userFolder() const { return userDir_; }

 private:
  std::vector<Preset> presets_;
  std::filesystem::path userDir_;
};

}  // namespace alembic
