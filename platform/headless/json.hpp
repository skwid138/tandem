#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tandem::headless {

// Just enough JSON to write the runner's reports: build a value, then dump()
// it. Objects keep insertion order so output is stable and diffable. There is
// no parser; nothing here reads JSON.
class Json {
 public:
  enum class Type : std::uint8_t { Null, Bool, Number, String, Array, Object };

  Json() = default;  // null
  static Json boolean(bool b);
  static Json number(std::int64_t n);
  static Json string(std::string_view s);
  static Json array();
  static Json object();

  // Object: adds `key`, or replaces its value if it is already there.
  Json& set(std::string_view key, Json value);
  // Array: appends.
  Json& push(Json value);

  Type type() const { return type_; }

  // Pretty-printed with two-space indentation, no trailing newline.
  std::string dump() const;

 private:
  void dumpTo(std::string& out, int indent) const;

  Type type_ = Type::Null;
  bool bool_ = false;
  std::int64_t number_ = 0;
  std::string string_;
  std::vector<std::string> keys_;  // Object only, parallel to items_
  std::vector<Json> items_;        // Array elements or Object values
};

// `s` as a quoted JSON string. Control characters are escaped; valid UTF-8 is
// kept; any byte that is not part of valid UTF-8 becomes U+FFFD, so the output
// is always valid JSON even when content files are not valid UTF-8.
std::string jsonQuote(std::string_view s);

}  // namespace tandem::headless
