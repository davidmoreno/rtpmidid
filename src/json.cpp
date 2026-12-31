/**
 * Real Time Protocol Music Instrument Digital Interface Daemon
 * Copyright (C) 2019-2026 David Moreno Montero <dmoreno@coralbits.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "json.hpp"

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace rtpmididns::json {

namespace {
void append_utf8(std::string &out, uint32_t cp) {
  if (cp < 0x80) {
    out += static_cast<char>(cp);
  } else if (cp < 0x800) {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

int hexval(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

std::string snippet(std::string_view input, size_t pos) {
  const size_t start = pos > 16 ? pos - 16 : 0;
  const size_t end = std::min(input.size(), pos + 24);
  std::string out;
  for (size_t i = start; i < end; i++) {
    char c = input[i];
    if (c == '\n' || c == '\r' || c == '\t')
      out += ' ';
    else
      out += c;
  }
  return out;
}

std::string escape_string(std::string_view text) {
  std::string out;
  out.reserve(text.size() + 2);
  out += '"';
  static const char *hex = "0123456789abcdef";
  for (unsigned char c : text) {
    switch (c) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\b':
      out += "\\b";
      break;
    case '\f':
      out += "\\f";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (c < 0x20) {
        out += "\\u00";
        out += hex[(c >> 4) & 0xF];
        out += hex[c & 0xF];
      } else {
        out += static_cast<char>(c);
      }
      break;
    }
  }
  out += '"';
  return out;
}

void append_escaped(std::string &out, std::string_view text) {
  out += escape_string(text);
}

void dump_value(const value_t &v, std::string &out, int indent, int level) {
  auto newline = [&]() {
    if (indent >= 0) {
      out += '\n';
      out.append(static_cast<size_t>(indent * level), ' ');
    }
  };
  if (v.is_null()) {
    out += "null";
  } else if (v.is_boolean()) {
    out += v.get<bool>() ? "true" : "false";
  } else if (v.is_number_unsigned()) {
    out += std::to_string(v.get<uint64_t>());
  } else if (v.is_number_integer()) {
    out += std::to_string(v.get<int64_t>());
  } else if (v.is_number_float()) {
    Writer w(out);
    w.floating(v.get<double>());
  } else if (v.is_string()) {
    out += escape_string(v.get<std::string>());
  } else if (v.is_array()) {
    const auto &a = v.as_array();
    out += '[';
    bool first = true;
    for (const auto &item : a) {
      if (!first)
        out += ',';
      first = false;
      if (indent >= 0) {
        out += '\n';
        out.append(static_cast<size_t>(indent * (level + 1)), ' ');
      }
      dump_value(item, out, indent, level + 1);
    }
    if (!a.empty())
      newline();
    out += ']';
  } else if (v.is_object()) {
    const auto &o = v.as_object();
    out += '{';
    bool first = true;
    for (const auto &[key, item] : o) {
      if (!first)
        out += ',';
      first = false;
      if (indent >= 0) {
        out += '\n';
        out.append(static_cast<size_t>(indent * (level + 1)), ' ');
      }
      append_escaped(out, key);
      out += ':';
      if (indent >= 0)
        out += ' ';
      dump_value(item, out, indent, level + 1);
    }
    if (!o.empty())
      newline();
    out += '}';
  }
}
} // namespace

value_t::value_t(std::initializer_list<value_t> init) {
  bool is_object = init.size() > 0;
  if (is_object) {
    for (const auto &item : init) {
      if (!item.is_array() || item.as_array().size() != 2 ||
          !item.as_array()[0].is_string()) {
        is_object = false;
        break;
      }
    }
  }
  if (is_object) {
    object_t object;
    object.reserve(init.size());
    for (const auto &item : init) {
      const auto &pair = item.as_array();
      object.emplace_back(pair[0].get<std::string>(), pair[1]);
    }
    data_ = std::move(object);
  } else {
    array_t array(init.begin(), init.end());
    data_ = std::move(array);
  }
}

value_t value_t::parse(std::string_view input) {
  Reader reader(input);
  value_t result;
  reader.read_value(result);
  reader.finish();
  return result;
}

value_t &value_t::operator[](const std::string &key) {
  if (is_null())
    data_ = object_t{};
  if (!is_object())
    throw exception("JSON value is not an object");
  auto &object = std::get<object_t>(data_);
  for (auto &entry : object) {
    if (entry.first == key)
      return entry.second;
  }
  object.emplace_back(key, value_t{});
  return object.back().second;
}

const value_t &value_t::operator[](const std::string &key) const {
  static const value_t null_value;
  if (!is_object())
    return null_value;
  for (const auto &entry : std::get<object_t>(data_)) {
    if (entry.first == key)
      return entry.second;
  }
  return null_value;
}

value_t &value_t::operator[](size_t index) { return at(index); }
const value_t &value_t::operator[](size_t index) const { return at(index); }

value_t &value_t::at(const std::string &key) {
  if (auto *found = find(key))
    return *found;
  throw exception("JSON key not found: {}", key);
}

const value_t &value_t::at(const std::string &key) const {
  if (auto *found = find(key))
    return *found;
  throw exception("JSON key not found: {}", key);
}

value_t &value_t::at(size_t index) {
  auto &array = as_array();
  if (index >= array.size())
    throw exception("JSON array index {} out of range", index);
  return array[index];
}

const value_t &value_t::at(size_t index) const {
  const auto &array = as_array();
  if (index >= array.size())
    throw exception("JSON array index {} out of range", index);
  return array[index];
}

bool value_t::contains(std::string_view key) const {
  return find(key) != nullptr;
}

value_t *value_t::find(std::string_view key) {
  if (!is_object())
    return nullptr;
  for (auto &entry : std::get<object_t>(data_)) {
    if (entry.first == key)
      return &entry.second;
  }
  return nullptr;
}

const value_t *value_t::find(std::string_view key) const {
  if (!is_object())
    return nullptr;
  for (const auto &entry : std::get<object_t>(data_)) {
    if (entry.first == key)
      return &entry.second;
  }
  return nullptr;
}

std::string value_t::value(const std::string &key, const char *def) const {
  const auto *found = find(key);
  if (!found)
    return def;
  try {
    return found->get<std::string>();
  } catch (const std::exception &) {
    try {
      if (found->is_number_integer())
        return std::to_string(found->get<int64_t>());
      if (found->is_number_float())
        return std::to_string(found->get<double>());
    } catch (const std::exception &) {
    }
    return def;
  }
}

std::string value_t::value(const std::string &key,
                           const std::string &def) const {
  return value(key, def.c_str());
}

std::string value_t::dump(int indent) const {
  std::string out;
  dump_value(*this, out, indent, 0);
  return out;
}

// ---------------------------------------------------------------------------
// Writer
// ---------------------------------------------------------------------------

void quote_string(std::string &out, std::string_view text) {
  append_escaped(out, text);
}

void Writer::quote_string(std::string_view text) { append_escaped(out_, text); }

void Writer::key(std::string_view key) {
  quote_string(key);
  out_ += ':';
}

void Writer::integer(int64_t value) {
  char buf[32];
  auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), value);
  if (ec != std::errc{})
    throw exception("Cannot format JSON integer");
  out_.append(buf, static_cast<size_t>(ptr - buf));
}

void Writer::unsigned_integer(uint64_t value) {
  char buf[32];
  auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), value);
  if (ec != std::errc{})
    throw exception("Cannot format JSON integer");
  out_.append(buf, static_cast<size_t>(ptr - buf));
}

void Writer::floating(double value) {
  if (!std::isfinite(value))
    throw exception("Cannot serialize non-finite JSON number");
  char buf[64];
  auto [ptr, ec] =
      std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::general);
  if (ec != std::errc{})
    throw exception("Cannot format JSON number");
  out_.append(buf, static_cast<size_t>(ptr - buf));
}

void Writer::write_value(const value_t &v) {
  if (v.is_null()) {
    null();
  } else if (v.is_boolean()) {
    boolean(v.get<bool>());
  } else if (v.is_number_unsigned()) {
    unsigned_integer(v.get<uint64_t>());
  } else if (v.is_number_integer()) {
    integer(v.get<int64_t>());
  } else if (v.is_number_float()) {
    floating(v.get<double>());
  } else if (v.is_string()) {
    quote_string(v.get<std::string>());
  } else if (v.is_array()) {
    start_array();
    bool first = true;
    for (const auto &item : v.as_array()) {
      if (!first)
        comma();
      first = false;
      write_value(item);
    }
    end_array();
  } else if (v.is_object()) {
    start_object();
    bool first = true;
    for (const auto &[key, item] : v.as_object()) {
      if (!first)
        comma();
      first = false;
      Writer::key(key);
      write_value(item);
    }
    end_object();
  }
}

// ---------------------------------------------------------------------------
// Reader
// ---------------------------------------------------------------------------

void Reader::skip_ws() {
  while (pos_ < input_.size()) {
    char c = input_[pos_];
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
      pos_++;
    else
      break;
  }
}

char Reader::peek() {
  skip_ws();
  if (pos_ >= input_.size())
    fail("more input");
  return input_[pos_];
}

char Reader::take() {
  char c = peek();
  pos_++;
  return c;
}

char Reader::peek_non_ws() {
  skip_ws();
  if (pos_ >= input_.size())
    return '\0';
  return input_[pos_];
}

[[noreturn]] void Reader::fail(std::string_view expected) const {
  const char found = pos_ < input_.size() ? input_[pos_] : '\0';
  if (found == '\0')
    throw exception("JSON parse error at offset {}: expected {}, found end "
                    "of input; near '{}'",
                    pos_, expected, snippet(input_, pos_));
  throw exception("JSON parse error at offset {}: expected {}, found '{}'; "
                  "near '{}'",
                  pos_, expected, found, snippet(input_, pos_));
}

void Reader::expect_literal(std::string_view literal) {
  skip_ws();
  if (input_.substr(pos_, literal.size()) != literal)
    fail(literal);
  pos_ += literal.size();
}

void Reader::start_object() {
  if (take() != '{')
    fail("'{'");
  stack_.push_back({true, true, false});
}

bool Reader::next_object_key(std::string &key) {
  if (stack_.empty() || !stack_.back().is_object)
    throw exception("JSON parse error: not inside an object");
  auto &frame = stack_.back();
  if (frame.closed)
    throw exception("JSON parse error: object already closed");
  skip_ws();
  if (pos_ >= input_.size())
    fail("'}'");
  if (input_[pos_] == '}') {
    pos_++;
    frame.closed = true;
    return false;
  }
  if (!frame.first) {
    if (input_[pos_] != ',')
      fail("',' or '}'");
    pos_++;
    skip_ws();
  } else {
    frame.first = false;
  }
  if (pos_ >= input_.size() || input_[pos_] != '"')
    fail("string key");
  read_string_raw(key);
  if (take() != ':')
    fail("':'");
  return true;
}

void Reader::end_object() {
  if (stack_.empty() || !stack_.back().is_object)
    throw exception("JSON parse error: unmatched object");
  if (!stack_.back().closed)
    throw exception("JSON parse error: object not closed");
  stack_.pop_back();
}

void Reader::start_array() {
  if (take() != '[')
    fail("'['");
  stack_.push_back({false, true, false});
}

bool Reader::next_array_item() {
  if (stack_.empty() || stack_.back().is_object)
    throw exception("JSON parse error: not inside an array");
  auto &frame = stack_.back();
  if (frame.closed)
    throw exception("JSON parse error: array already closed");
  skip_ws();
  if (pos_ >= input_.size())
    fail("']'");
  if (input_[pos_] == ']') {
    pos_++;
    frame.closed = true;
    return false;
  }
  if (!frame.first) {
    if (input_[pos_] != ',')
      fail("',' or ']'");
    pos_++;
    skip_ws();
    if (pos_ >= input_.size() || input_[pos_] == ']')
      fail("array element");
  } else {
    frame.first = false;
  }
  return true;
}

void Reader::end_array() {
  if (stack_.empty() || stack_.back().is_object)
    throw exception("JSON parse error: unmatched array");
  if (!stack_.back().closed)
    throw exception("JSON parse error: array not closed");
  stack_.pop_back();
}

void Reader::read_null() { expect_literal("null"); }

void Reader::read_bool(bool &out) {
  skip_ws();
  if (input_.substr(pos_, 4) == "true") {
    pos_ += 4;
    out = true;
    return;
  }
  if (input_.substr(pos_, 5) == "false") {
    pos_ += 5;
    out = false;
    return;
  }
  fail("boolean");
}

void Reader::read_string_raw(std::string &out) {
  skip_ws();
  if (pos_ >= input_.size() || input_[pos_] != '"')
    fail("string");
  pos_++;
  out.clear();
  while (pos_ < input_.size()) {
    unsigned char c = static_cast<unsigned char>(input_[pos_++]);
    if (c == '"')
      return;
    if (c < 0x20)
      throw exception("JSON parse error at offset {}: unescaped control "
                      "character in string; near '{}'",
                      pos_ - 1, snippet(input_, pos_ - 1));
    if (c != '\\') {
      out += static_cast<char>(c);
      continue;
    }
    if (pos_ >= input_.size())
      fail("string escape");
    char esc = input_[pos_++];
    switch (esc) {
    case '"':
      out += '"';
      break;
    case '\\':
      out += '\\';
      break;
    case '/':
      out += '/';
      break;
    case 'b':
      out += '\b';
      break;
    case 'f':
      out += '\f';
      break;
    case 'n':
      out += '\n';
      break;
    case 'r':
      out += '\r';
      break;
    case 't':
      out += '\t';
      break;
    case 'u': {
      if (pos_ + 4 > input_.size())
        fail("unicode escape");
      uint32_t cp = 0;
      for (int i = 0; i < 4; i++) {
        int digit = hexval(input_[pos_ + static_cast<size_t>(i)]);
        if (digit < 0)
          throw exception("JSON parse error at offset {}: invalid unicode "
                          "escape; near '{}'",
                          pos_, snippet(input_, pos_));
        cp = (cp << 4) | static_cast<uint32_t>(digit);
      }
      pos_ += 4;
      if (cp >= 0xD800 && cp <= 0xDBFF) {
        if (pos_ + 6 <= input_.size() && input_[pos_] == '\\' &&
            input_[pos_ + 1] == 'u') {
          uint32_t low = 0;
          for (int i = 0; i < 4; i++) {
            int digit = hexval(input_[pos_ + 2 + static_cast<size_t>(i)]);
            if (digit < 0)
              throw exception("JSON parse error at offset {}: invalid "
                              "surrogate escape",
                              pos_);
            low = (low << 4) | static_cast<uint32_t>(digit);
          }
          if (low >= 0xDC00 && low <= 0xDFFF) {
            pos_ += 6;
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
          } else {
            throw exception("JSON parse error at offset {}: invalid low "
                            "surrogate",
                            pos_);
          }
        } else {
          throw exception("JSON parse error at offset {}: missing low "
                          "surrogate",
                          pos_);
        }
      } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
        throw exception("JSON parse error at offset {}: unexpected low "
                        "surrogate",
                        pos_);
      }
      append_utf8(out, cp);
      break;
    }
    default:
      throw exception("JSON parse error at offset {}: invalid escape '{}'",
                      pos_ - 1, esc);
    }
  }
  fail("closing quote");
}

void Reader::read_string(std::string &out) { read_string_raw(out); }

void Reader::read_number_text(std::string &out) {
  skip_ws();
  out.clear();
  size_t start = pos_;
  if (pos_ < input_.size() && input_[pos_] == '-')
    pos_++;
  if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9')
    fail("number");
  if (input_[pos_] == '0') {
    pos_++;
  } else {
    while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9')
      pos_++;
  }
  if (pos_ < input_.size() && input_[pos_] == '.') {
    pos_++;
    if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9')
      fail("digit after decimal point");
    while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9')
      pos_++;
  }
  if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
    pos_++;
    if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-'))
      pos_++;
    if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9')
      fail("exponent digits");
    while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9')
      pos_++;
  }
  out.assign(input_.substr(start, pos_ - start));
}

void Reader::read_signed_integer(int64_t &out) {
  std::string text;
  read_number_text(text);
  if (text.find('.') != std::string::npos ||
      text.find('e') != std::string::npos ||
      text.find('E') != std::string::npos)
    throw exception("JSON parse error at offset {}: expected integer, found "
                    "'{}'",
                    pos_, text);
  int64_t result = 0;
  auto [ptr, ec] =
      std::from_chars(text.data(), text.data() + text.size(), result);
  if (ec != std::errc{} || ptr != text.data() + text.size())
    throw exception("JSON parse error at offset {}: integer out of range "
                    "'{}'",
                    pos_, text);
  out = result;
}

void Reader::read_unsigned_integer(uint64_t &out) {
  std::string text;
  read_number_text(text);
  if (text.find('.') != std::string::npos ||
      text.find('e') != std::string::npos ||
      text.find('E') != std::string::npos || (!text.empty() && text[0] == '-'))
    throw exception("JSON parse error at offset {}: expected unsigned "
                    "integer, found '{}'",
                    pos_, text);
  uint64_t result = 0;
  auto [ptr, ec] =
      std::from_chars(text.data(), text.data() + text.size(), result);
  if (ec != std::errc{} || ptr != text.data() + text.size())
    throw exception("JSON parse error at offset {}: integer out of range "
                    "'{}'",
                    pos_, text);
  out = result;
}

template <typename T> void Reader::read_integer(T &out) {
  if constexpr (std::is_signed_v<T>) {
    int64_t tmp = 0;
    read_signed_integer(tmp);
    out = static_cast<T>(tmp);
  } else {
    uint64_t tmp = 0;
    read_unsigned_integer(tmp);
    out = static_cast<T>(tmp);
  }
}

void Reader::read_double(double &out) {
  std::string text;
  read_number_text(text);
  double result = 0.0;
  auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(),
                                   result, std::chars_format::general);
  if (ec != std::errc{} || ptr != text.data() + text.size())
    throw exception("JSON parse error at offset {}: invalid number '{}'", pos_,
                    text);
  out = result;
}

void Reader::read_value(value_t &out) {
  skip_ws();
  char c = peek_non_ws();
  switch (c) {
  case '{': {
    out = value_t::object();
    start_object();
    std::string key;
    while (next_object_key(key)) {
      value_t item;
      read_value(item);
      out.as_object().emplace_back(std::move(key), std::move(item));
    }
    end_object();
    break;
  }
  case '[': {
    out = value_t::array();
    start_array();
    while (next_array_item()) {
      value_t item;
      read_value(item);
      out.as_array().push_back(std::move(item));
    }
    end_array();
    break;
  }
  case '"': {
    std::string s;
    read_string(s);
    out = std::move(s);
    break;
  }
  case 't':
  case 'f': {
    bool b = false;
    read_bool(b);
    out = b;
    break;
  }
  case 'n': {
    read_null();
    out = nullptr;
    break;
  }
  default:
    if (c == '-' || (c >= '0' && c <= '9')) {
      std::string text;
      read_number_text(text);
      const bool floating_point = text.find('.') != std::string::npos ||
                                  text.find('e') != std::string::npos ||
                                  text.find('E') != std::string::npos;
      if (floating_point) {
        double d = 0.0;
        auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(),
                                         d, std::chars_format::general);
        if (ec != std::errc{} || ptr != text.data() + text.size())
          throw exception("JSON parse error at offset {}: invalid number '{}'",
                          pos_, text);
        out = d;
      } else if (text[0] == '-') {
        int64_t i = 0;
        auto [ptr, ec] =
            std::from_chars(text.data(), text.data() + text.size(), i);
        if (ec != std::errc{} || ptr != text.data() + text.size())
          throw exception("JSON parse error at offset {}: invalid integer '{}'",
                          pos_, text);
        out = i;
      } else {
        uint64_t u = 0;
        auto [ptr, ec] =
            std::from_chars(text.data(), text.data() + text.size(), u);
        if (ec != std::errc{} || ptr != text.data() + text.size())
          throw exception("JSON parse error at offset {}: invalid integer '{}'",
                          pos_, text);
        out = u;
      }
    } else {
      fail("JSON value");
    }
    break;
  }
}

void Reader::skip_number() {
  std::string text;
  read_number_text(text);
}

void Reader::skip_value() {
  skip_ws();
  char c = peek_non_ws();
  switch (c) {
  case '{': {
    start_object();
    std::string key;
    while (next_object_key(key))
      skip_value();
    end_object();
    break;
  }
  case '[': {
    start_array();
    while (next_array_item())
      skip_value();
    end_array();
    break;
  }
  case '"': {
    std::string ignored;
    read_string(ignored);
    break;
  }
  case 't':
  case 'f': {
    bool ignored = false;
    read_bool(ignored);
    break;
  }
  case 'n':
    read_null();
    break;
  default:
    if (c == '-' || (c >= '0' && c <= '9'))
      skip_number();
    else
      fail("JSON value");
    break;
  }
}

void Reader::finish() {
  skip_ws();
  if (pos_ != input_.size())
    fail("end of input");
  if (!stack_.empty())
    throw exception("JSON parse error: unclosed container");
}

} // namespace rtpmididns::json
