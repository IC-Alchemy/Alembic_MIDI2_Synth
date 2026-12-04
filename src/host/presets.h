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
  bool archived = false;       // a factory preset kept out of the default list
  std::filesystem::path file;  // user presets only
};

// The factory set comes in two parts. The default list is what the preset
// menu shows: the Dual presets, the classic Moog mono leads, the dry keys and
// poly synths, the pads, then the sequencer presets. Every one of them sets the
// key and the Launchpad settings it is played with. The archive holds every other factory preset,
// unchanged; the Presets page can show it again.
enum class FactorySet { Default, Archived, All };
std::vector<Patch> factoryPatches(FactorySet set = FactorySet::Default);
// What sanitize() had to drop from the whole factory set (should be empty; tests check).
std::vector<std::string> factoryPatchProblems();

// The scales the default list cycles through, in order (core/intonation.h numbering).
constexpr int kDefaultScales[3] = {3, 2, 26};  // Mixolydian, Dorian, Lydian Dominant

// Tidy: columns left to right by signal depth, each column ordered to cut cable
// crossings and lined up so cables run straight where they can. Modules that take
// more modulation than they send lean slightly lower, senders slightly higher.
// Several parts get a band each. Used by the factory set and the editor's Tidy.
// See patch_autolayout.cpp.
void autoLayout(Patch& p);

class PresetBank {
 public:
  explicit PresetBank(bool showArchived = false);
  // Loads the user folder (created if missing). Returns problems found.
  std::vector<std::string> loadUserFolder(const std::filesystem::path& dir);
  // Saves `patch` as a user preset (file name from the patch name). Returns
  // its index, or -1 on failure.
  int saveUser(const Patch& patch, std::string* error = nullptr);
  bool removeUser(int index, std::string* error = nullptr);

  // The archived factory presets, listed after the default ones (and before
  // the user presets) while shown. Indexes after the default list move.
  bool showArchived() const { return showArchived_; }
  void setShowArchived(bool on);

  int size() const { return int(presets_.size()); }
  const Preset& at(int i) const { return presets_[size_t(i)]; }
  int find(const std::string& name) const;
  const std::filesystem::path& userFolder() const { return userDir_; }

 private:
  std::vector<Preset> presets_;
  std::filesystem::path userDir_;
  bool showArchived_ = false;
};

}  // namespace alembic
