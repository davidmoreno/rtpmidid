#!/usr/bin/env python3
"""
json-parser code generator.

Scans C++ headers for structs immediately preceded by a `/// [[json/...]]`
comment and emits the required serializer and/or deserializer specializations:
  /// [[json/ro]]  - parse only (deserializer)
  /// [[json/wo]]  - serialize only (serializer)
  /// [[json/rw]]  - both directions
A plain `/// [[json]]` marker defaults to `rw` for backward compatibility.

Output: one generated pair per input header containing decorated structs:
    <header>/<stem>_json.hpp  - serializer/deserializer declarations
    <source>/<stem>_json.cpp  - specialization definitions

The generated code uses the small streaming runtime in src/json.hpp / json.cpp.
Run automatically by CMake; it can also be run manually:

    python3 scripts/json_to_cpp.py --input src/peer_status_models.hpp \
        --header build/generated --source build/generated
"""

import argparse
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

MARKER = "/// [[json]]"


class ParseError(Exception):
    pass


def skip_comment(text, i):
    n = len(text)
    if text[i : i + 2] == "//":
        j = text.find("\n", i)
        return n if j < 0 else j + 1
    if text[i : i + 2] == "/*":
        j = text.find("*/", i + 2)
        if j < 0:
            raise ParseError("unterminated /* comment")
        return j + 2
    return i


def skip_string(text, i):
    n = len(text)
    j = i + 1
    while j < n:
        c = text[j]
        if c == "\\":
            j += 2
            continue
        if c == '"':
            return j + 1
        if c == "\n":
            raise ParseError("unterminated string literal")
        j += 1
    raise ParseError("unterminated string literal")


def skip_char(text, i):
    n = len(text)
    j = i + 1
    while j < n:
        c = text[j]
        if c == "\\":
            j += 2
            continue
        if c == "'":
            return j + 1
        if c == "\n":
            raise ParseError("unterminated char literal")
        j += 1
    raise ParseError("unterminated char literal")


def split_top_level(text, sep):
    parts = []
    cur = []
    depth = 0
    i = 0
    while i < len(text):
        c = text[i]
        j = skip_comment(text, i)
        if j != i:
            cur.append(text[i:j])
            i = j
            continue
        if c == '"':
            j = skip_string(text, i)
            cur.append(text[i:j])
            i = j
            continue
        if c == "'":
            j = skip_char(text, i)
            cur.append(text[i:j])
            i = j
            continue
        if c in "<([{":
            depth += 1
        elif c in ">)]}":
            depth -= 1
        elif c == sep and depth == 0:
            parts.append("".join(cur))
            cur = []
            i += 1
            continue
        cur.append(c)
        i += 1
    parts.append("".join(cur))
    return parts


def find_struct_after(text, marker_end):
    n = len(text)
    i = marker_end
    while i < n:
        j = skip_comment(text, i)
        if j != i:
            i = j
            continue
        line_end = text.find("\n", i)
        if line_end < 0:
            line_end = n
        line = text[i:line_end].strip()
        if line == "":
            i = line_end + 1
            continue
        m = re.match(r"struct\s+(\w+)", line)
        if not m:
            raise ParseError(
                f"expected struct declaration after {MARKER}, found: {line!r}"
            )
        name = m.group(1)
        j = i + m.end()
        while j < n:
            k = skip_comment(text, j)
            if k != j:
                j = k
                continue
            c = text[j]
            if c == "{":
                return name, j
            if c == ";":
                raise ParseError(f"struct {name} has no body")
            if c not in " \t\r\n":
                raise ParseError(
                    f"expected '{{' after struct {name}, found {c!r}"
                )
            j += 1
        raise ParseError(f"struct {name} has no body")
    raise ParseError("marker not followed by a struct")


def struct_body_extent(text, body_open):
    depth = 1
    i = body_open + 1
    while i < len(text) and depth > 0:
        c = text[i]
        j = skip_comment(text, i)
        if j != i:
            i = j
            continue
        if c == '"':
            i = skip_string(text, i)
            continue
        if c == "'":
            i = skip_char(text, i)
            continue
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
        i += 1
    if depth != 0:
        raise ParseError("unbalanced braces in struct body")
    return text[body_open + 1 : i - 1], i


def parse_struct_body(body):
    stmts = []
    cur = []
    depth = 0
    i = 0
    while i < len(body):
        c = body[i]
        j = skip_comment(body, i)
        if j != i:
            cur.append(body[i:j])
            i = j
            continue
        if c == '"':
            j = skip_string(body, i)
            cur.append(body[i:j])
            i = j
            continue
        if c == "'":
            j = skip_char(body, i)
            cur.append(body[i:j])
            i = j
            continue
        if depth == 0:
            first_word = re.match(r"\s*(\w+)", "".join(cur))
            if c == ";" and first_word and first_word.group(1) in (
                "struct",
                "class",
                "enum",
                "union",
            ):
                cur = []
                depth = 0
                i += 1
                continue
            if c == "{":
                depth = 1
                cur.append(c)
            elif c == ";":
                stmts.append("".join(cur))
                cur = []
            else:
                cur.append(c)
        else:
            if c in "{([":
                depth += 1
            elif c in "})]":
                depth -= 1
            cur.append(c)
        i += 1
    return stmts


BUILTIN_RE = re.compile(
    r"^(std::)?(u?int(8|16|32|64)_t|size_t|ssize_t|bool|char|schar|uchar|short|"
    r"ushort|int|uint|long|ulong|llong|ullong|float|double)$"
)

NON_MEMBER_WORDS = {
    "struct",
    "class",
    "enum",
    "union",
    "using",
    "typedef",
    "template",
    "friend",
    "inline",
    "explicit",
}


@dataclass
class Member:
    name: str
    type_text: str
    category: str
    element: object = None
    alternatives: list = field(default_factory=list)
    map_value: object = None


def normalize_type(t):
    t = re.sub(r"\s+", " ", t).strip()
    for a, b in (
        ("unsigned long long int", "ullong"),
        ("unsigned long int", "ulong"),
        ("long long int", "llong"),
        ("long int", "long"),
        ("unsigned long long", "ullong"),
        ("unsigned long", "ulong"),
        ("long long", "llong"),
        ("unsigned short int", "ushort"),
        ("short int", "short"),
        ("unsigned short", "ushort"),
        ("unsigned char", "uchar"),
        ("signed char", "schar"),
        ("unsigned int", "uint"),
        ("unsigned", "uint"),
        ("signed", "int"),
    ):
        t = t.replace(a, b)
    return re.sub(r"\s+", "", t)


def strip_comments(text):
    out = []
    i = 0
    while i < len(text):
        j = skip_comment(text, i)
        if j != i:
            out.append(" " * (j - i))
            i = j
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


def collect_aliases(text):
    clean = strip_comments(text)
    aliases = {}
    for m in re.finditer(r"\busing\s+(\w+)\s*=\s*([^;]+);", clean):
        aliases[m.group(1)] = m.group(2).strip()
    return aliases


def expand_aliases(t, aliases, depth=0):
    if depth > 8:
        raise ParseError(f"alias expansion cycle involving: {t}")
    for name, body in aliases.items():
        pat = re.compile(r"(?<![\w:]){}(?![\w])".format(re.escape(name)))
        if pat.search(t):
            return expand_aliases(pat.sub(lambda _: body, t), aliases, depth + 1)
    return t


def classify_type(t, marked_set, context, aliases=None):
    if aliases:
        t = expand_aliases(t, aliases)
    t = t.strip()
    if t == "":
        raise ParseError("empty member type")
    if BUILTIN_RE.match(t):
        return Member("", t, "primitive")
    if t in ("std::string", "string"):
        return Member("", t, "string")
    if t in ("std::nullptr_t", "nullptr_t", "std::monostate", "monostate"):
        return Member("", t, "null")
    if t in ("json::value_t", "rtpmididns::json::value_t", "::rtpmididns::json::value_t"):
        return Member("", "json::value_t", "value")

    def wrap(kind, inner, **kw):
        return Member("", t, kind, element=inner, **kw)

    for prefix, kind in (
        ("std::vector<", "vector"),
        ("vector<", "vector"),
        ("std::optional<", "optional"),
        ("optional<", "optional"),
    ):
        if t.startswith(prefix) and t.endswith(">"):
            inner = t[len(prefix) : -1]
            return wrap(kind, classify_type(inner, marked_set, context, aliases))
    for prefix in ("std::variant<", "variant<"):
        if t.startswith(prefix) and t.endswith(">"):
            inner = t[len(prefix) : -1]
            alts = split_top_level(inner, ",")
            if not alts:
                raise ParseError(f"empty variant in {context}")
            alts = [
                classify_type(a, marked_set, context, aliases) for a in alts
            ]
            return Member("", t, "variant", alternatives=alts)
    for prefix in (
        "std::map<",
        "map<",
        "std::unordered_map<",
        "unordered_map<",
    ):
        if t.startswith(prefix) and t.endswith(">"):
            inner = t[len(prefix) : -1]
            parts = split_top_level(inner, ",")
            if len(parts) != 2:
                raise ParseError(
                    f"map needs exactly 2 type args in {context}, got {len(parts)}"
                )
            key, value = (p.strip() for p in parts)
            if key not in ("std::string", "string"):
                raise ParseError(
                    f"map key must be std::string in {context}, got {key}"
                )
            return Member(
                "",
                t,
                "map",
                map_value=classify_type(value, marked_set, context, aliases),
            )
    simple = t.split("::")[-1]
    if simple in marked_set:
        return Member("", t, "struct")
    raise ParseError(
        f"member of {context} has unsupported type '{t}': it is neither a "
        "supported builtin nor a /// [[json]] marked struct"
    )


def parse_member_stmt(stmt, marked_set, context, aliases=None):
    s = stmt.strip()
    if s == "":
        return None
    first_word = re.match(r"(\w+)", s)
    if first_word and first_word.group(1) in NON_MEMBER_WORDS:
        return None
    if s.startswith("//") or s.startswith("/*") or s.startswith("#"):
        return None

    cut = -1
    depth = 0
    i = 0
    while i < len(s):
        c = s[i]
        if c == '"':
            i = skip_string(s, i)
            continue
        if c == "'":
            i = skip_char(s, i)
            continue
        if c in "<([{":
            depth += 1
        elif c in ">)]}":
            depth -= 1
        elif c in "= {(" and depth == 0 and c != " ":
            cut = i
            break
        i += 1
    if cut >= 0:
        s = s[:cut].strip()

    depth = 0
    has_asterisk = False
    has_amp = False
    has_bracket = False
    for i, c in enumerate(s):
        if c == "<":
            depth += 1
        elif c == ">":
            depth -= 1
        elif depth == 0:
            if c == "*":
                has_asterisk = True
            elif c == "&":
                has_amp = True
            elif c == "[":
                has_bracket = True
            elif c == "(":
                raise ParseError(
                    f"member '{s}' in {context}: function declarator not supported"
                )
    if has_bracket:
        raise ParseError(f"member '{s}' in {context}: array declarator not supported")
    if has_asterisk or has_amp:
        raise ParseError(f"member '{s}' in {context}: pointer/reference not supported")

    idents = []
    depth = 0
    i = 0
    while i < len(s):
        c = s[i]
        if c.isalpha() or c == "_":
            j = i
            while j < len(s) and (s[j].isalnum() or s[j] == "_"):
                j += 1
            if depth == 0:
                idents.append((i, s[i:j]))
            i = j
            continue
        if c == "<":
            depth += 1
        elif c == ">":
            depth -= 1
        i += 1
    if not idents:
        raise ParseError(f"member '{s}' in {context}: no declarator name found")
    name_pos, name = idents[-1]
    type_text = s[:name_pos].strip()
    if type_text == "":
        raise ParseError(f"member '{s}' in {context}: missing type")

    m = classify_type(normalize_type(type_text), marked_set, context, aliases)
    m.name = name
    if m.category == "null":
        raise ParseError(
            f"member '{name}' in {context}: nullptr_t/monostate is only valid "
            "inside a variant"
        )
    return m


def compute_struct_context(text, marker_starts):
    stack = []
    contexts = {}
    i = 0
    n = len(text)
    prev_ident = None
    prev_prev_ident = None
    marker_set = set(marker_starts)

    def record(mp):
        contexts[mp] = [
            name for kind, name in stack if kind in ("struct", "ns") and name
        ]

    while i < n:
        c = text[i]
        j = skip_comment(text, i)
        if j != i:
            for mp in marker_set:
                if i <= mp < j and mp not in contexts:
                    record(mp)
            i = j
            continue
        if c == '"':
            i = skip_string(text, i)
            continue
        if c == "'":
            i = skip_char(text, i)
            continue
        if c.isalpha() or c == "_":
            j = i
            while j < n and (text[j].isalnum() or text[j] == "_"):
                j += 1
            prev_prev_ident = prev_ident
            prev_ident = text[i:j]
            i = j
            continue
        if c == "{":
            if prev_prev_ident in ("struct", "class") and prev_ident:
                stack.append(("struct", prev_ident))
            elif prev_prev_ident == "namespace":
                stack.append(("ns", prev_ident or ""))
            else:
                stack.append(("other", None))
            prev_ident = None
            prev_prev_ident = None
        elif c == "}":
            if stack:
                stack.pop()
        i += 1
    return contexts


def find_markers(text):
    for m in re.finditer(r"^[ \t]*///[ \t]*(\[\[[^\]]*\]\])[ \t]*$", text, re.M):
        token = m.group(1)
        if token == "[[json]]":
            yield m.start(1), m.end(1), "rw"
        elif token.startswith("[[json/") and token.endswith("]]"):
            direction = token[len("[[json/"):-2]
            if direction in ("ro", "wo", "rw"):
                yield m.start(1), m.end(1), direction
            else:
                raise ParseError(f"unknown json marker: {token!r}")
        elif "json" in token.lower():
            raise ParseError(f"unknown json marker: {token!r}")


@dataclass
class StructInfo:
    simple_name: str
    full_name: str
    source_file: str
    direction: str = "rw"
    marker_end: int = 0
    members: list = field(default_factory=list)


def has_serializer(si):
    return si.direction in ("rw", "wo")


def has_deserializer(si):
    return si.direction in ("rw", "ro")


def emit_serializer(si, indent="    "):
    lines = [f"{indent}w.start_object();"]
    if si.members:
        lines.append(f"{indent}bool first = true;")
    for m in si.members:
        if m.category == "optional":
            lines.append(f"{indent}if (v.{m.name}) {{")
            lines.append(f"{indent}  if (!first) w.comma();")
            lines.append(f"{indent}  first = false;")
            lines.append(f'{indent}  w.key("{m.name}");')
            lines.append(f"{indent}  json::write(w, *v.{m.name});")
            lines.append(f"{indent}}}")
        else:
            lines.append(f"{indent}{{")
            lines.append(f"{indent}  if (!first) w.comma();")
            lines.append(f"{indent}  first = false;")
            lines.append(f'{indent}  w.key("{m.name}");')
            lines.append(f"{indent}  json::write(w, v.{m.name});")
            lines.append(f"{indent}}}")
    lines.append(f"{indent}w.end_object();")
    return "\n".join(lines)


def emit_deserializer(si, indent="    "):
    lines = [f"{indent}r.start_object();"]
    for m in si.members:
        if m.category == "optional":
            lines.append(f"{indent}v.{m.name}.reset();")
    lines.append(f"{indent}std::string key;")
    lines.append(f"{indent}while (r.next_object_key(key)) {{")
    if not si.members:
        lines.append(f"{indent}  r.skip_value();")
    else:
        for k, m in enumerate(si.members):
            op = "if" if k == 0 else "else if"
            lines.append(
                f'{indent}  {op} (key == "{m.name}") {{ json::read(r, v.{m.name}); }}'
            )
        lines.append(f"{indent}  else r.skip_value();")
    lines.append(f"{indent}}}")
    lines.append(f"{indent}r.end_object();")
    return "\n".join(lines)


def generate_header(structs):
    lines = [
        "// Autogenerated by scripts/json_to_cpp.py — do not edit.",
        "#pragma once",
        '#include "json.hpp"',
        "",
        "namespace rtpmididns {",
        "namespace json {",
        "",
    ]
    for s in structs:
        t = f"::{s.full_name}"
        if has_serializer(s):
            lines.append(
                f"template <> struct serializer<{t}> {{\n"
                f"  static void write(Writer &w, const {t} &v);\n"
                f"}};"
            )
        if has_deserializer(s):
            lines.append(
                f"template <> struct deserializer<{t}> {{\n"
                f"  static void read(Reader &r, {t} &v);\n"
                f"}};"
            )
    lines.extend(["", "} // namespace json", "} // namespace rtpmididns", ""])
    return "\n".join(lines)


def generate_source(structs, owner_header, generated_header):
    lines = [
        "// Autogenerated by scripts/json_to_cpp.py — do not edit.",
        f'#include "{owner_header}"',
        f'#include "{generated_header}"',
        "",
        "namespace rtpmididns {",
        "namespace json {",
        "",
    ]
    for s in structs:
        t = f"::{s.full_name}"
        if has_serializer(s):
            lines.append(
                f"void serializer<{t}>::write(Writer &w, const {t} &v) {{\n"
                f"{emit_serializer(s)}\n"
                f"}}"
            )
            lines.append("")
        if has_deserializer(s):
            lines.append(
                f"void deserializer<{t}>::read(Reader &r, {t} &v) {{\n"
                f"{emit_deserializer(s)}\n"
                f"}}"
            )
            lines.append("")
    lines.extend(["} // namespace json", "} // namespace rtpmididns", ""])
    return "\n".join(lines)


def scan_inputs(inputs):
    structs = []
    all_aliases = {}
    namespace_files = {}
    for path in inputs:
        text = Path(path).read_text()
        markers = list(find_markers(text))
        if not markers:
            continue
        all_aliases.update(collect_aliases(text))
        contexts = compute_struct_context(
            text, [start for start, _, _ in markers]
        )
        namespace_files[path] = text

    simple_to_full = {}
    for path, text in namespace_files.items():
        markers = list(find_markers(text))
        contexts = compute_struct_context(
            text, [start for start, _, _ in markers]
        )
        for start, end, direction in markers:
            name, body_open = find_struct_after(text, end)
            prefix = contexts.get(start, [])
            full_name = "::".join(prefix + [name]) if prefix else name
            if name in simple_to_full:
                raise ParseError(
                    f"duplicate json struct name '{name}' (already marked)"
                )
            simple_to_full[name] = full_name
            structs.append(
                StructInfo(
                    simple_name=name,
                    full_name=full_name,
                    source_file=path,
                    direction=direction,
                    marker_end=end,
                )
            )
    return structs, simple_to_full, all_aliases


def parse_members_for(structs, simple_to_full, aliases):
    for si in structs:
        text = Path(si.source_file).read_text()
        _, body_open = find_struct_after(text, si.marker_end)
        body, _ = struct_body_extent(text, body_open)
        for stmt in parse_struct_body(body):
            m = parse_member_stmt(stmt, simple_to_full, si.full_name, aliases)
            if m is not None:
                si.members.append(m)


def member_struct_refs(member):
    refs = []
    if member.category == "struct":
        refs.append(member.type_text.split("::")[-1])
    if member.element is not None:
        refs.extend(member_struct_refs(member.element))
    if member.map_value is not None:
        refs.extend(member_struct_refs(member.map_value))
    for alternative in member.alternatives:
        refs.extend(member_struct_refs(alternative))
    return refs


def validate_directions(structs):
    by_name = {s.simple_name: s for s in structs}
    for si in structs:
        for member in si.members:
            for ref in member_struct_refs(member):
                target = by_name.get(ref)
                if target is None:
                    raise ParseError(
                        f"member '{member.name}' of {si.full_name} references "
                        f"unknown or unmarked json struct '{ref}'"
                    )
                if has_serializer(si) and not has_serializer(target):
                    raise ParseError(
                        f"{si.full_name} needs serializer for member "
                        f"'{member.name}', but {target.full_name} is marked "
                        f"{target.direction}"
                    )
                if has_deserializer(si) and not has_deserializer(target):
                    raise ParseError(
                        f"{si.full_name} needs deserializer for member "
                        f"'{member.name}', but {target.full_name} is marked "
                        f"{target.direction}"
                    )


def main():
    parser = argparse.ArgumentParser(description="json struct code generator")
    parser.add_argument("--input", action="append", nargs="+", required=True,
                        dest="inputs")
    parser.add_argument("--header", required=True)
    parser.add_argument("--source", required=True)
    args = parser.parse_args()

    inputs = [item for group in args.inputs for item in group]
    structs, simple_to_full, aliases = scan_inputs(inputs)
    parse_members_for(structs, simple_to_full, aliases)
    validate_directions(structs)

    by_input = {}
    for s in structs:
        by_input.setdefault(s.source_file, []).append(s)

    header_dir = Path(args.header)
    source_dir = Path(args.source)
    header_dir.mkdir(parents=True, exist_ok=True)
    source_dir.mkdir(parents=True, exist_ok=True)

    if not by_input:
        return

    for path, group in by_input.items():
        input_path = Path(path)
        stem = input_path.stem
        owner_header = input_path.name
        header_name = f"{stem}_json.hpp"
        source_name = f"{stem}_json.cpp"
        (header_dir / header_name).write_text(generate_header(group))
        (source_dir / source_name).write_text(
            generate_source(group, owner_header, header_name)
        )
        print(f"Generated {header_dir / header_name}")
        print(f"Generated {source_dir / source_name}")


if __name__ == "__main__":
    try:
        main()
    except ParseError as e:
        print(f"json-parser generation error: {e}", file=sys.stderr)
        sys.exit(1)
