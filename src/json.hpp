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

#pragma once

#include "rtpmidid/formatterhelper.hpp"
#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace rtpmididns {
namespace json {

class exception : public std::exception {
  std::string msg_;

public:
  exception(const std::string &msg) : msg_(msg) {}
  template <typename... Args>
  exception(FMT::format_string<Args...> msg, Args &&...args)
      : msg_(FMT::format(msg, std::forward<Args>(args)...)) {}
  const char *what() const noexcept override { return msg_.c_str(); }
};

/// Dynamic JSON value. This is the untyped escape hatch used for command
/// parameters, arbitrary request bodies and forward-compatible unknown data.
/// Typed structs are serialized/deserialized directly by the generated code.
class value_t {
public:
  using array_t = std::vector<value_t>;
  using object_t = std::vector<std::pair<std::string, value_t>>;
  using storage_t = std::variant<std::nullptr_t, bool, int64_t, uint64_t,
                                 double, std::string, array_t, object_t>;

private:
  storage_t data_ = nullptr;

public:
  value_t() = default;
  value_t(std::nullptr_t) : data_(nullptr) {}
  value_t(bool v) : data_(v) {}
  template <typename T, std::enable_if_t<std::is_integral_v<T> &&
                                             !std::is_same_v<T, bool> &&
                                             std::is_signed_v<T>,
                                         int> = 0>
  value_t(T v) : data_(static_cast<int64_t>(v)) {}
  template <typename T, std::enable_if_t<std::is_integral_v<T> &&
                                             !std::is_same_v<T, bool> &&
                                             std::is_unsigned_v<T>,
                                         int> = 0>
  value_t(T v) : data_(static_cast<uint64_t>(v)) {}
  template <typename T, std::enable_if_t<std::is_floating_point_v<T>, int> = 0>
  value_t(T v) : data_(static_cast<double>(v)) {}
  value_t(const char *v) : data_(std::string(v ? v : "")) {}
  value_t(const std::string &v) : data_(v) {}
  value_t(std::string &&v) : data_(std::move(v)) {}
  value_t(std::string_view v) : data_(std::string(v)) {}
  value_t(const array_t &v) : data_(v) {}
  value_t(array_t &&v) : data_(std::move(v)) {}
  value_t(const object_t &v) : data_(v) {}
  value_t(object_t &&v) : data_(std::move(v)) {}
  value_t(std::initializer_list<value_t> init);

  static value_t object() {
    value_t v;
    v.data_ = object_t{};
    return v;
  }
  static value_t array() {
    value_t v;
    v.data_ = array_t{};
    return v;
  }
  static value_t parse(std::string_view input);

  bool is_null() const { return std::holds_alternative<std::nullptr_t>(data_); }
  bool is_boolean() const { return std::holds_alternative<bool>(data_); }
  bool is_number_integer() const {
    return std::holds_alternative<int64_t>(data_) ||
           std::holds_alternative<uint64_t>(data_);
  }
  bool is_number_unsigned() const {
    return std::holds_alternative<uint64_t>(data_);
  }
  bool is_number_float() const { return std::holds_alternative<double>(data_); }
  bool is_number() const { return is_number_integer() || is_number_float(); }
  bool is_string() const { return std::holds_alternative<std::string>(data_); }
  bool is_array() const { return std::holds_alternative<array_t>(data_); }
  bool is_object() const { return std::holds_alternative<object_t>(data_); }

  size_t size() const {
    if (auto *a = std::get_if<array_t>(&data_))
      return a->size();
    if (auto *o = std::get_if<object_t>(&data_))
      return o->size();
    return 0;
  }
  bool empty() const { return size() == 0; }

  array_t &as_array() {
    if (!is_array())
      throw exception("JSON value is not an array");
    return std::get<array_t>(data_);
  }
  const array_t &as_array() const {
    static const array_t empty;
    if (auto *a = std::get_if<array_t>(&data_))
      return *a;
    return empty;
  }
  object_t &as_object() {
    if (!is_object())
      throw exception("JSON value is not an object");
    return std::get<object_t>(data_);
  }
  const object_t &as_object() const {
    static const object_t empty;
    if (auto *o = std::get_if<object_t>(&data_))
      return *o;
    return empty;
  }

  value_t &operator[](const std::string &key);
  const value_t &operator[](const std::string &key) const;
  value_t &operator[](size_t index);
  const value_t &operator[](size_t index) const;
  value_t &at(const std::string &key);
  const value_t &at(const std::string &key) const;
  value_t &at(size_t index);
  const value_t &at(size_t index) const;

  bool contains(std::string_view key) const;
  value_t *find(std::string_view key);
  const value_t *find(std::string_view key) const;

  void push_back(const value_t &v) { as_array().push_back(v); }
  void push_back(value_t &&v) { as_array().push_back(std::move(v)); }

  template <typename T> T get() const {
    if constexpr (std::is_same_v<T, value_t>) {
      return *this;
    } else if constexpr (std::is_same_v<T, std::string>) {
      if (auto *s = std::get_if<std::string>(&data_))
        return *s;
      throw exception("JSON value is not a string");
    } else if constexpr (std::is_same_v<T, bool>) {
      if (auto *b = std::get_if<bool>(&data_))
        return *b;
      if (auto *i = std::get_if<int64_t>(&data_))
        return *i != 0;
      if (auto *u = std::get_if<uint64_t>(&data_))
        return *u != 0;
      throw exception("JSON value is not a boolean");
    } else if constexpr (std::is_floating_point_v<T>) {
      if (auto *d = std::get_if<double>(&data_))
        return static_cast<T>(*d);
      if (auto *i = std::get_if<int64_t>(&data_))
        return static_cast<T>(*i);
      if (auto *u = std::get_if<uint64_t>(&data_))
        return static_cast<T>(*u);
      throw exception("JSON value is not a number");
    } else if constexpr (std::is_integral_v<T> && std::is_unsigned_v<T>) {
      if (auto *u = std::get_if<uint64_t>(&data_))
        return static_cast<T>(*u);
      if (auto *i = std::get_if<int64_t>(&data_)) {
        if (*i < 0)
          throw exception("JSON value is negative, cannot convert to unsigned");
        return static_cast<T>(*i);
      }
      throw exception("JSON value is not an integer");
    } else if constexpr (std::is_integral_v<T>) {
      if (auto *i = std::get_if<int64_t>(&data_))
        return static_cast<T>(*i);
      if (auto *u = std::get_if<uint64_t>(&data_))
        return static_cast<T>(*u);
      throw exception("JSON value is not an integer");
    } else {
      static_assert(!sizeof(T), "unsupported json::value::get<T>");
    }
  }
  template <typename T> T value_or(const std::string &key, const T &def) const {
    const auto *found = find(key);
    if (!found)
      return def;
    try {
      return found->get<T>();
    } catch (const std::exception &) {
      return def;
    }
  }
  std::string value(const std::string &key, const char *def) const;
  std::string value(const std::string &key, const std::string &def) const;
  template <typename T> T value(const std::string &key, const T &def) const {
    return value_or<T>(key, def);
  }

  array_t::iterator begin() { return as_array().begin(); }
  array_t::iterator end() { return as_array().end(); }
  array_t::const_iterator begin() const { return as_array().begin(); }
  array_t::const_iterator end() const { return as_array().end(); }

  std::string dump(int indent = -1) const;

private:
  const storage_t &storage() const { return data_; }
  storage_t &storage() { return data_; }
  friend class Writer;
  friend class Reader;
  template <typename T, typename Enable> friend struct serializer;
  template <typename T, typename Enable> friend struct deserializer;
};

// ---------------------------------------------------------------------------
// Minimal streaming writer components
// ---------------------------------------------------------------------------

class Writer {
  std::string &out_;

public:
  explicit Writer(std::string &out) : out_(out) {}

  void start_object() { out_ += '{'; }
  void end_object() { out_ += '}'; }
  void start_array() { out_ += '['; }
  void end_array() { out_ += ']'; }
  void comma() { out_ += ','; }
  void colon() { out_ += ':'; }
  void key(std::string_view key);
  void quote_string(std::string_view text);
  void null() { out_ += "null"; }
  void boolean(bool value) { out_ += value ? "true" : "false"; }
  void integer(int64_t value);
  void unsigned_integer(uint64_t value);
  void floating(double value);
  void write_value(const value_t &v);
  std::string &string() { return out_; }
};

/// Append a JSON-quoted/escaped string to @p out.
void quote_string(std::string &out, std::string_view text);

// ---------------------------------------------------------------------------
// Minimal streaming reader components
// ---------------------------------------------------------------------------

class Reader {
  struct frame_t {
    bool is_object = true;
    bool first = true;
    bool closed = false;
  };
  std::string_view input_;
  size_t pos_ = 0;
  std::vector<frame_t> stack_;

public:
  struct mark_t {
    size_t pos = 0;
    size_t stack_size = 0;
  };

  explicit Reader(std::string_view input) : input_(input) {}

  void start_object();
  bool next_object_key(std::string &key);
  void end_object();
  void start_array();
  bool next_array_item();
  void end_array();

  void read_null();
  void read_bool(bool &out);
  void read_string(std::string &out);
  template <typename T> void read_integer(T &out);
  void read_signed_integer(int64_t &out);
  void read_unsigned_integer(uint64_t &out);
  void read_double(double &out);
  void read_value(value_t &out);
  void skip_value();

  void finish();
  mark_t mark() const { return {pos_, stack_.size()}; }
  void reset(mark_t m) {
    pos_ = m.pos;
    stack_.resize(m.stack_size);
  }
  char peek_non_ws();
  [[noreturn]] void fail(std::string_view expected) const;
  size_t position() const { return pos_; }

private:
  void skip_ws();
  char peek();
  char take();
  void expect_literal(std::string_view literal);
  void read_number_text(std::string &out);
  void read_string_raw(std::string &out);
  void skip_number();
};

// ---------------------------------------------------------------------------
// Generic serialization API
// ---------------------------------------------------------------------------

template <typename T, typename Enable = void> struct serializer;
template <typename T, typename Enable = void> struct deserializer;

template <typename T>
struct serializer<T, std::enable_if_t<std::is_same_v<T, bool>>> {
  static void write(Writer &w, const T &v) { w.boolean(v); }
};
template <typename T>
struct serializer<
    T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool> &&
                        std::is_signed_v<T>>> {
  static void write(Writer &w, const T &v) {
    w.integer(static_cast<int64_t>(v));
  }
};
template <typename T>
struct serializer<
    T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool> &&
                        std::is_unsigned_v<T>>> {
  static void write(Writer &w, const T &v) {
    w.unsigned_integer(static_cast<uint64_t>(v));
  }
};
template <typename T>
struct serializer<T, std::enable_if_t<std::is_floating_point_v<T>>> {
  static void write(Writer &w, const T &v) {
    w.floating(static_cast<double>(v));
  }
};
template <> struct serializer<std::string> {
  static void write(Writer &w, const std::string &v) { w.quote_string(v); }
};
template <> struct serializer<const char *> {
  static void write(Writer &w, const char *v) {
    w.quote_string(v ? std::string_view(v) : std::string_view());
  }
};
template <> struct serializer<char *> {
  static void write(Writer &w, const char *v) {
    w.quote_string(v ? std::string_view(v) : std::string_view());
  }
};
template <> struct serializer<std::nullptr_t> {
  static void write(Writer &w, const std::nullptr_t &) { w.null(); }
};
template <> struct serializer<std::monostate> {
  static void write(Writer &w, const std::monostate &) { w.null(); }
};
template <> struct serializer<value_t> {
  static void write(Writer &w, const value_t &v) { w.write_value(v); }
};
template <typename T> struct serializer<std::vector<T>> {
  static void write(Writer &w, const std::vector<T> &v) {
    w.start_array();
    bool first = true;
    for (const auto &item : v) {
      if (!first)
        w.comma();
      first = false;
      serializer<T>::write(w, item);
    }
    w.end_array();
  }
};
template <typename T> struct serializer<std::optional<T>> {
  static void write(Writer &w, const std::optional<T> &v) {
    if (v)
      serializer<T>::write(w, *v);
    else
      w.null();
  }
};
template <typename K, typename V> struct serializer<std::map<K, V>> {
  static void write(Writer &w, const std::map<K, V> &v) {
    w.start_object();
    bool first = true;
    for (const auto &[key, item] : v) {
      if (!first)
        w.comma();
      first = false;
      w.key(key);
      serializer<V>::write(w, item);
    }
    w.end_object();
  }
};
template <typename K, typename V> struct serializer<std::unordered_map<K, V>> {
  static void write(Writer &w, const std::unordered_map<K, V> &v) {
    w.start_object();
    bool first = true;
    for (const auto &[key, item] : v) {
      if (!first)
        w.comma();
      first = false;
      w.key(key);
      serializer<V>::write(w, item);
    }
    w.end_object();
  }
};
template <typename... Ts> struct serializer<std::variant<Ts...>> {
  static void write(Writer &w, const std::variant<Ts...> &v) {
    std::visit(
        [&](const auto &item) {
          using T = std::decay_t<decltype(item)>;
          serializer<T>::write(w, item);
        },
        v);
  }
};

template <typename T>
struct deserializer<T, std::enable_if_t<std::is_same_v<T, bool>>> {
  static void read(Reader &r, T &v) { r.read_bool(v); }
};
template <typename T>
struct deserializer<
    T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool> &&
                        std::is_signed_v<T>>> {
  static void read(Reader &r, T &v) {
    int64_t tmp = 0;
    r.read_signed_integer(tmp);
    v = static_cast<T>(tmp);
  }
};
template <typename T>
struct deserializer<
    T, std::enable_if_t<std::is_integral_v<T> && !std::is_same_v<T, bool> &&
                        std::is_unsigned_v<T>>> {
  static void read(Reader &r, T &v) {
    uint64_t tmp = 0;
    r.read_unsigned_integer(tmp);
    v = static_cast<T>(tmp);
  }
};
template <typename T>
struct deserializer<T, std::enable_if_t<std::is_floating_point_v<T>>> {
  static void read(Reader &r, T &v) {
    double tmp = 0.0;
    r.read_double(tmp);
    v = static_cast<T>(tmp);
  }
};
template <> struct deserializer<std::string> {
  static void read(Reader &r, std::string &v) { r.read_string(v); }
};
template <> struct deserializer<std::nullptr_t> {
  static void read(Reader &r, std::nullptr_t &) { r.read_null(); }
};
template <> struct deserializer<std::monostate> {
  static void read(Reader &r, std::monostate &) { r.read_null(); }
};
template <> struct deserializer<value_t> {
  static void read(Reader &r, value_t &v) { r.read_value(v); }
};
template <typename T> struct deserializer<std::vector<T>> {
  static void read(Reader &r, std::vector<T> &v) {
    v.clear();
    r.start_array();
    while (r.next_array_item()) {
      T item{};
      deserializer<T>::read(r, item);
      v.push_back(std::move(item));
    }
    r.end_array();
  }
};
template <typename T> struct deserializer<std::optional<T>> {
  static void read(Reader &r, std::optional<T> &v) {
    if (r.peek_non_ws() == 'n') {
      r.read_null();
      v.reset();
      return;
    }
    T item{};
    deserializer<T>::read(r, item);
    v.emplace(std::move(item));
  }
};
template <typename K, typename V> struct deserializer<std::map<K, V>> {
  static void read(Reader &r, std::map<K, V> &v) {
    v.clear();
    r.start_object();
    std::string key;
    while (r.next_object_key(key)) {
      V item{};
      deserializer<V>::read(r, item);
      v.emplace(key, std::move(item));
    }
    r.end_object();
  }
};
template <typename K, typename V>
struct deserializer<std::unordered_map<K, V>> {
  static void read(Reader &r, std::unordered_map<K, V> &v) {
    v.clear();
    r.start_object();
    std::string key;
    while (r.next_object_key(key)) {
      V item{};
      deserializer<V>::read(r, item);
      v.emplace(key, std::move(item));
    }
    r.end_object();
  }
};

template <typename Variant, size_t... I>
bool try_variant_alternative(Reader &r, Variant &v, std::index_sequence<I...>,
                             std::string &last_error) {
  bool matched = false;
  auto try_one = [&](auto index) {
    if (matched)
      return;
    using T = std::variant_alternative_t<decltype(index)::value, Variant>;
    auto mark = r.mark();
    try {
      T item{};
      deserializer<T>::read(r, item);
      v = std::move(item);
      matched = true;
    } catch (const std::exception &e) {
      last_error = e.what();
      r.reset(mark);
    }
  };
  (try_one(std::integral_constant<size_t, I>{}), ...);
  return matched;
}

template <typename... Ts> struct deserializer<std::variant<Ts...>> {
  static void read(Reader &r, std::variant<Ts...> &v) {
    std::string last_error;
    if (!try_variant_alternative(r, v, std::index_sequence_for<Ts...>{},
                                 last_error))
      throw exception("Cannot parse JSON variant: {}", last_error);
  }
};

template <typename T> void write(Writer &w, const T &v) {
  serializer<std::decay_t<T>>::write(w, v);
}

template <typename T> void read(Reader &r, T &v) {
  deserializer<std::decay_t<T>>::read(r, v);
}

template <typename T> std::string serialize(const T &v) {
  std::string out;
  Writer w(out);
  write(w, v);
  return out;
}

template <typename T> void serialize(const T &v, std::string &out) {
  Writer w(out);
  write(w, v);
}

template <typename T> T parse(std::string_view input) {
  Reader r(input);
  T v{};
  read(r, v);
  r.finish();
  return v;
}

template <typename T> void parse(std::string_view input, T &out) {
  Reader r(input);
  read(r, out);
  r.finish();
}

/// Convert a typed value into the dynamic JSON value.
template <typename T> value_t to_value(const T &v) {
  return parse<value_t>(serialize(v));
}

} // namespace json
} // namespace rtpmididns
