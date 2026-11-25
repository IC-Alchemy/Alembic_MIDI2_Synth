#include "core/json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace alembic {

void jsonEscape(std::string& out, std::string_view s) {
  out += '"';
  for (size_t i = 0; i < s.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof buf, "\\u%04x", c);
          out += buf;
        } else if (c < 0x80) {
          out += char(c);
        } else {
          // Decode UTF-8 and emit \uXXXX (surrogate pairs above the BMP).
          uint32_t cp = 0;
          int extra = 0;
          if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
          else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
          else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
          else { cp = '?'; }
          for (int k = 0; k < extra && i + 1 < s.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[++i]) & 0x3F);
          char buf[16];
          if (cp >= 0x10000) {
            cp -= 0x10000;
            std::snprintf(buf, sizeof buf, "\\u%04x\\u%04x", 0xD800 + (cp >> 10), 0xDC00 + (cp & 0x3FF));
          } else {
            std::snprintf(buf, sizeof buf, "\\u%04x", cp);
          }
          out += buf;
        }
    }
  }
  out += '"';
}

static void writeNumber(std::string& out, double v) {
  if (!std::isfinite(v)) { out += "0"; return; }
  if (v == std::floor(v) && std::fabs(v) < 1e15) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(v));
    out += buf;
    return;
  }
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.7g", v);
  out += buf;
}

void Json::write(std::string& out, bool pretty, int indent) const {
  auto nl = [&](int ind) {
    if (!pretty) return;
    out += '\n';
    out.append(size_t(ind) * 2, ' ');
  };
  switch (type_) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += b_ ? "true" : "false"; break;
    case Type::Number: writeNumber(out, n_); break;
    case Type::String: jsonEscape(out, s_); break;
    case Type::Array: {
      out += '[';
      bool simple = true;
      for (const auto& v : a_) if (v.isArray() || v.isObject()) simple = false;
      for (size_t i = 0; i < a_.size(); ++i) {
        if (i) out += pretty && simple ? ", " : ",";
        if (!simple) nl(indent + 1);
        a_[i].write(out, pretty, indent + 1);
      }
      if (!simple && !a_.empty()) nl(indent);
      out += ']';
      break;
    }
    case Type::Object: {
      out += '{';
      for (size_t i = 0; i < o_.size(); ++i) {
        if (i) out += ',';
        nl(indent + 1);
        jsonEscape(out, o_[i].first);
        out += pretty ? ": " : ":";
        o_[i].second.write(out, pretty, indent + 1);
      }
      if (!o_.empty()) nl(indent);
      out += '}';
      break;
    }
  }
}

namespace {

struct Parser {
  std::string_view s;
  size_t i = 0;
  std::string err;
  int depth = 0;

  void ws() { while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i; }
  bool fail(const char* m) { if (err.empty()) { err = m; err += " at "; err += std::to_string(i); } return false; }

  static void putUtf8(std::string& o, uint32_t cp) {
    if (cp < 0x80) o += char(cp);
    else if (cp < 0x800) { o += char(0xC0 | (cp >> 6)); o += char(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { o += char(0xE0 | (cp >> 12)); o += char(0x80 | ((cp >> 6) & 0x3F)); o += char(0x80 | (cp & 0x3F)); }
    else { o += char(0xF0 | (cp >> 18)); o += char(0x80 | ((cp >> 12) & 0x3F)); o += char(0x80 | ((cp >> 6) & 0x3F)); o += char(0x80 | (cp & 0x3F)); }
  }

  bool hex4(uint32_t& v) {
    if (i + 4 > s.size()) return fail("short \\u escape");
    v = 0;
    for (int k = 0; k < 4; ++k) {
      const char c = s[i++];
      v <<= 4;
      if (c >= '0' && c <= '9') v |= uint32_t(c - '0');
      else if (c >= 'a' && c <= 'f') v |= uint32_t(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') v |= uint32_t(c - 'A' + 10);
      else return fail("bad \\u escape");
    }
    return true;
  }

  bool str(std::string& o) {
    if (i >= s.size() || s[i] != '"') return fail("expected string");
    ++i;
    while (i < s.size()) {
      const char c = s[i++];
      if (c == '"') return true;
      if (c == '\\') {
        if (i >= s.size()) break;
        const char e = s[i++];
        switch (e) {
          case '"': o += '"'; break;
          case '\\': o += '\\'; break;
          case '/': o += '/'; break;
          case 'b': o += '\b'; break;
          case 'f': o += '\f'; break;
          case 'n': o += '\n'; break;
          case 'r': o += '\r'; break;
          case 't': o += '\t'; break;
          case 'u': {
            uint32_t cp = 0;
            if (!hex4(cp)) return false;
            if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
              i += 2;
              uint32_t lo = 0;
              if (!hex4(lo)) return false;
              cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
            putUtf8(o, cp);
            break;
          }
          default: return fail("bad escape");
        }
      } else {
        o += c;
      }
    }
    return fail("unterminated string");
  }

  bool value(Json& out) {
    if (++depth > 64) return fail("nesting too deep");
    ws();
    if (i >= s.size()) return fail("unexpected end");
    const char c = s[i];
    bool ok = true;
    if (c == '{') {
      ++i;
      out = Json::object();
      ws();
      if (i < s.size() && s[i] == '}') { ++i; }
      else {
        for (;;) {
          ws();
          std::string k;
          if (!str(k)) { ok = false; break; }
          ws();
          if (i >= s.size() || s[i] != ':') { ok = fail("expected ':'"); break; }
          ++i;
          Json v;
          if (!value(v)) { ok = false; break; }
          out.set(std::move(k), std::move(v));
          ws();
          if (i < s.size() && s[i] == ',') { ++i; continue; }
          if (i < s.size() && s[i] == '}') { ++i; break; }
          ok = fail("expected ',' or '}'");
          break;
        }
      }
    } else if (c == '[') {
      ++i;
      out = Json::array();
      ws();
      if (i < s.size() && s[i] == ']') { ++i; }
      else {
        for (;;) {
          Json v;
          if (!value(v)) { ok = false; break; }
          out.push(std::move(v));
          ws();
          if (i < s.size() && s[i] == ',') { ++i; continue; }
          if (i < s.size() && s[i] == ']') { ++i; break; }
          ok = fail("expected ',' or ']'");
          break;
        }
      }
    } else if (c == '"') {
      std::string v;
      ok = str(v);
      if (ok) out = Json(std::move(v));
    } else if (s.substr(i, 4) == "true") { i += 4; out = Json(true); }
    else if (s.substr(i, 5) == "false") { i += 5; out = Json(false); }
    else if (s.substr(i, 4) == "null") { i += 4; out = Json(); }
    else if (c == '-' || (c >= '0' && c <= '9')) {
      const size_t start = i;
      if (s[i] == '-') ++i;
      while (i < s.size() && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.' || s[i] == 'e' || s[i] == 'E' || s[i] == '+' || s[i] == '-')) ++i;
      const std::string num(s.substr(start, i - start));
      char* end = nullptr;
      const double v = std::strtod(num.c_str(), &end);
      if (end == num.c_str()) ok = fail("bad number");
      else out = Json(v);
    } else {
      ok = fail("unexpected character");
    }
    --depth;
    return ok;
  }
};

}  // namespace

Json Json::parse(std::string_view text, std::string* error) {
  Parser p{text, 0, {}};
  Json out;
  if (!p.value(out)) {
    if (error) *error = p.err;
    return Json();
  }
  p.ws();
  if (p.i != text.size()) {
    if (error) *error = "trailing characters at " + std::to_string(p.i);
    return Json();
  }
  if (error) error->clear();
  return out;
}

}  // namespace alembic
