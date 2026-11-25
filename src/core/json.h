#pragma once
// Small JSON value, parser and writer. Used for patches, presets and MIDI-CI
// Property Exchange bodies and headers. Control thread only (allocates).

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace alembic {

class Json {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };

  Json() = default;
  Json(std::nullptr_t) {}
  Json(bool b) : type_(Type::Bool), b_(b) {}
  template <typename T, std::enable_if_t<std::is_arithmetic_v<T> && !std::is_same_v<T, bool>, int> = 0>
  Json(T v) : type_(Type::Number), n_(double(v)) {}
  Json(const char* s) : type_(Type::String), s_(s) {}
  Json(std::string s) : type_(Type::String), s_(std::move(s)) {}
  Json(std::string_view s) : type_(Type::String), s_(s) {}

  static Json array() { Json j; j.type_ = Type::Array; return j; }
  static Json object() { Json j; j.type_ = Type::Object; return j; }

  Type type() const { return type_; }
  bool isNull() const { return type_ == Type::Null; }
  bool isBool() const { return type_ == Type::Bool; }
  bool isNumber() const { return type_ == Type::Number; }
  bool isString() const { return type_ == Type::String; }
  bool isArray() const { return type_ == Type::Array; }
  bool isObject() const { return type_ == Type::Object; }

  bool asBool(bool def = false) const { return type_ == Type::Bool ? b_ : (type_ == Type::Number ? n_ != 0 : def); }
  double asNumber(double def = 0) const { return type_ == Type::Number ? n_ : (type_ == Type::Bool ? (b_ ? 1 : 0) : def); }
  int asInt(int def = 0) const { return type_ == Type::Number ? int(n_) : def; }
  const std::string& asString() const { static const std::string e; return type_ == Type::String ? s_ : e; }
  std::string asString(const std::string& def) const { return type_ == Type::String ? s_ : def; }

  // Arrays
  size_t size() const { return type_ == Type::Array ? a_.size() : (type_ == Type::Object ? o_.size() : 0); }
  const Json& operator[](size_t i) const { static const Json n; return (type_ == Type::Array && i < a_.size()) ? a_[i] : n; }
  Json& push(Json v) { if (type_ != Type::Array) { *this = array(); } a_.push_back(std::move(v)); return a_.back(); }
  const std::vector<Json>& items() const { return a_; }

  // Objects (insertion order preserved)
  const Json& operator[](std::string_view key) const {
    static const Json n;
    if (type_ != Type::Object) return n;
    for (const auto& kv : o_) if (kv.first == key) return kv.second;
    return n;
  }
  const Json& operator[](const char* key) const { return (*this)[std::string_view(key)]; }
  bool has(std::string_view key) const {
    if (type_ != Type::Object) return false;
    for (const auto& kv : o_) if (kv.first == key) return true;
    return false;
  }
  Json& set(std::string key, Json v) {
    if (type_ != Type::Object) *this = object();
    for (auto& kv : o_) if (kv.first == key) { kv.second = std::move(v); return kv.second; }
    o_.emplace_back(std::move(key), std::move(v));
    return o_.back().second;
  }
  const std::vector<std::pair<std::string, Json>>& members() const { return o_; }

  std::string dump(bool pretty = false) const { std::string out; write(out, pretty, 0); return out; }
  static Json parse(std::string_view text, std::string* error = nullptr);

 private:
  void write(std::string& out, bool pretty, int indent) const;

  Type type_ = Type::Null;
  bool b_ = false;
  double n_ = 0;
  std::string s_;
  std::vector<Json> a_;
  std::vector<std::pair<std::string, Json>> o_;
};

// JSON string escaping that keeps the output 7-bit (MIDI-CI PE bodies must be ASCII).
void jsonEscape(std::string& out, std::string_view s);

}  // namespace alembic
