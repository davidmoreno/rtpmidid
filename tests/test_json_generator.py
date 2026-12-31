#!/usr/bin/env python3
"""Tests for the /// [[json]] code generator."""

import subprocess
import sys
import tempfile
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent.parent / "scripts" / "json_to_cpp.py"


def run_generator(header_text):
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        header = tmp / "models.hpp"
        header.write_text(header_text)
        result = subprocess.run(
            [
                sys.executable,
                str(SCRIPT),
                "--input",
                str(header),
                "--header",
                str(tmp),
                "--source",
                str(tmp),
            ],
            capture_output=True,
            text=True,
        )
        if result.returncode != 0:
            return result, None, None
        gen_hpp = (tmp / "models_json.hpp").read_text()
        gen_cpp = (tmp / "models_json.cpp").read_text()
        return result, gen_hpp, gen_cpp


def test_object_struct_generates_serializer_and_deserializer():
    result, hpp, cpp = run_generator(
        """
namespace demo {
/// [[json]]
struct Thing {
  int id = 0;
  std::string name;
  std::optional<int> count;
  std::vector<Thing> children;
};
}
"""
    )
    assert result.returncode == 0, result.stderr
    assert "serializer<::demo::Thing>" in hpp
    assert "deserializer<::demo::Thing>" in hpp
    assert 'w.key("id")' in cpp
    assert "if (v.count)" in cpp
    assert 'key == "children"' in cpp


def test_generator_ignores_undeclared_structs_and_supports_variants():
    result, hpp, cpp = run_generator(
        """
namespace demo {
struct Ignored { int x; };
/// [[json]]
struct Choice {
  std::variant<int, std::string> value;
};
}
"""
    )
    assert result.returncode == 0, result.stderr
    assert "Ignored" not in hpp
    assert "serializer<::demo::Choice>" in hpp


def test_generator_fails_loudly_on_unsupported_member():
    result, hpp, cpp = run_generator(
        """
namespace demo {
/// [[json]]
struct Bad {
  std::unique_ptr<int> ptr;
};
}
"""
    )
    assert result.returncode != 0
    assert "unsupported type" in result.stderr


def test_generator_fails_loudly_on_unknown_marker():
    result, hpp, cpp = run_generator(
        """
namespace demo {
/// [[json-array]]
struct Bad { int x; };
}
"""
    )
    assert result.returncode != 0
    assert "unknown json marker" in result.stderr


def test_generator_emits_one_pair_per_input_header():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / "first.hpp").write_text(
            "namespace demo {\n/// [[json]]\nstruct One { int x; };\n}\n"
        )
        (tmp / "second.hpp").write_text(
            "namespace demo {\n/// [[json]]\nstruct Two { std::string y; };\n}\n"
        )
        result = subprocess.run(
            [
                sys.executable,
                str(SCRIPT),
                "--input",
                str(tmp / "first.hpp"),
                str(tmp / "second.hpp"),
                "--header",
                str(tmp),
                "--source",
                str(tmp),
            ],
            capture_output=True,
            text=True,
        )
        assert result.returncode == 0, result.stderr
        assert (tmp / "first_json.hpp").exists()
        assert (tmp / "first_json.cpp").exists()
        assert (tmp / "second_json.hpp").exists()
        assert (tmp / "second_json.cpp").exists()
        first_cpp = (tmp / "first_json.cpp").read_text()
        assert '#include "first.hpp"' in first_cpp
        assert "serializer<::demo::One>" in first_cpp
        assert "serializer<::demo::Two>" not in first_cpp


if __name__ == "__main__":
    test_object_struct_generates_serializer_and_deserializer()
    test_generator_ignores_undeclared_structs_and_supports_variants()
    test_generator_fails_loudly_on_unsupported_member()
    test_generator_fails_loudly_on_unknown_marker()
    test_generator_emits_one_pair_per_input_header()
    print("json generator tests passed")
