#!/usr/bin/env python3
# Copyright 2026 Phinomenon Inc.
# Licensed under the Apache License, Version 2.0; see the LICENSE file.
"""Tests of gen_host_codec.py. Run: python3 datacore/tools/gen_host_codec_test.py

Each test writes a small proto (and corpus) into a temporary directory and
runs the generator as a command; nothing is compiled here (the C++ tests do
that). The real schema is the one of the data core's source the
repository's datacore.lock resolves to, or the file PHI_HOST_PROTO names;
without either that test fails, naming the build that fetches the source.
"""

import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(TOOLS_DIR, "gen_host_codec.py")
REPO_DIR = os.path.dirname(os.path.dirname(TOOLS_DIR))

HEAD = 'syntax = "proto3";\n\npackage phi.host.v1;\n\n'
SMALL = HEAD + """\
// A comment.
message Outer {
  string name = 1;
  Inner inner = 2;
  repeated Inner items = 3;
  optional int64 when = 4;
  Color color = 5;
  oneof kind {
    Empty none = 6;
    Empty other = 7;
    string text = 8;
  }
  repeated uint32 panes = 9;
  bool export = 10;
  bytes class = 11;
  double ratio = 12;
}

message Inner {
  uint64 size = 1;
  repeated string tags = 2;
}

message Empty {}

enum Color {
  COLOR_UNSPECIFIED = 0;
  COLOR_RED = 5;
  COLOR_DEEP_BLUE = 7;
}
"""


def real_proto():
    """PHI_HOST_PROTO, else the schema of the data core's source that
    datacore.lock resolves to (never fetched here); fails naming the build
    that fetches it when there is none."""
    path = os.environ.get("PHI_HOST_PROTO")
    if path:
        return path
    sys.path.insert(0, os.path.join(REPO_DIR, "tools"))
    import datacore_build
    try:
        source = datacore_build.local_source(
            os.path.join(REPO_DIR, "datacore.lock"), REPO_DIR)
    except datacore_build.DataCoreError as error:
        raise AssertionError(str(error))
    return os.path.join(source, "include", "phi_host.proto")


def tree_digest(directory):
    """The corpus digest as the shell computes it:
    (cd DIR && env LC_ALL=C bash -c 'sha256sum -- *') | sha256sum"""
    lines = "".join(
        "%s  %s\n" % (hashlib.sha256(open(os.path.join(directory, name),
                                          "rb").read()).hexdigest(), name)
        for name in sorted(os.listdir(directory)))
    return hashlib.sha256(lines.encode()).hexdigest()


class GenHostCodecTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="gen_host_codec_test.")
        self.addCleanup(shutil.rmtree, self.dir)

    def write(self, name, data):
        path = os.path.join(self.dir, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb" if isinstance(data, bytes) else "w") as f:
            f.write(data)
        return path

    def generate(self, proto_text, *extra, out="out"):
        proto = self.write("phi_host.proto", proto_text)
        return subprocess.run(
            [sys.executable, SCRIPT, "--proto", proto, "--out-dir",
             os.path.join(self.dir, out), *extra],
            capture_output=True, text=True)

    def output(self, name, out="out"):
        with open(os.path.join(self.dir, out, name)) as f:
            return f.read()

    def assert_refused(self, proto_text, message, line):
        result = self.generate(proto_text)
        self.assertNotEqual(0, result.returncode, result.stderr)
        self.assertIn("phi_host.proto:%d: %s" % (line, message),
                      result.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.dir, "out")))

    # The features outside the supported subset, each with its line.

    def test_each_unsupported_feature_is_refused_with_its_line(self):
        cases = [
            ('import "other.proto";\n', "import is not supported"),
            ("option java_package = \"x\";\n", "option is not supported"),
            ("message A { message B {} }\n", "nested message"),
            ("message A { enum B { B_UNSPECIFIED = 0; } }\n", "nested enum"),
            ("message A { map<string, string> m = 1; }\n",
             "map is not supported"),
            ("message A { fixed32 v = 1; }\n", "type fixed32"),
            ("message A { fixed64 v = 1; }\n", "type fixed64"),
            ("message A { sfixed64 v = 1; }\n", "type sfixed64"),
            ("message A { sint32 v = 1; }\n", "type sint32"),
            ("message A { sint64 v = 1; }\n", "type sint64"),
            ("message A { float v = 1; }\n", "type float"),
            ("message A { int32 v = 1; }\n", "type int32"),
            ("message A { reserved 2; }\n", "reserved is not supported"),
            ("message A { extensions 100 to 200; }\n",
             "extensions is not supported"),
            ("message A { option deprecated = true; }\n",
             "option is not supported"),
            ("message A { string v = 1 [deprecated = true]; }\n",
             "field options are not supported"),
            ("message A { repeated E v = 1; }\n"
             "enum E { E_UNSPECIFIED = 0; }\n", "repeated enum"),
            ("message A { repeated int64 v = 1; }\n", "repeated int64"),
            ("message A { repeated bool v = 1; }\n", "repeated bool"),
            ("message A { optional B v = 1; }\nmessage B {}\n",
             "optional message"),
            ("message A { B b = 1; }\nmessage B { A a = 1; }\n",
             "message cycle"),
            ("message A { Missing v = 1; }\n", "unknown type Missing"),
            ("message A { string v = 1; string w = 1; }\n",
             "field number 1 used twice"),
            ("enum E { E_ONE = 1; }\n", "enum E must start at 0"),
            ("enum E { OTHER_ZERO = 0; }\n", "enum value OTHER_ZERO lacks the prefix E_"),
            ("service S {}\n", "service is not supported"),
        ]
        for body, message in cases:
            with self.subTest(message):
                self.assert_refused(HEAD + body, message, 5)

    def test_another_syntax_or_package_is_refused(self):
        self.assert_refused('syntax = "proto2";\n', "syntax must be proto3",
                            1)
        self.assert_refused('syntax = "proto3";\npackage other.v1;\n',
                            "package must be phi.host.v1", 2)

    # The output.

    def test_the_same_input_gives_the_same_bytes(self):
        self.assertEqual(0, self.generate(SMALL, out="a").returncode)
        self.assertEqual(0, self.generate(SMALL, out="b").returncode)
        for name in ("host_v1.h", "host_v1.cc"):
            self.assertEqual(self.output(name, "a"), self.output(name, "b"))

    def test_enum_numbers_are_kept(self):
        self.assertEqual(0, self.generate(SMALL).returncode)
        header = self.output("host_v1.h")
        self.assertIn("enum class Color : uint32_t {", header)
        self.assertIn("  kUnspecified = 0,", header)
        self.assertIn("  kRed = 5,", header)
        self.assertIn("  kDeepBlue = 7,", header)

    def test_keyword_members_get_an_underscore_and_the_proto_name(self):
        self.assertEqual(0, self.generate(SMALL).returncode)
        header = self.output("host_v1.h")
        self.assertRegex(header, r"  bool export_ = false;  // proto: export")
        self.assertRegex(header, r"  std::string class_;  // proto: class")

    def test_members_have_their_cpp_types(self):
        self.assertEqual(0, self.generate(SMALL).returncode)
        header = self.output("host_v1.h")
        for line in ("  std::string name;",
                     "  std::optional<Inner> inner;",
                     "  std::vector<Inner> items;",
                     "  std::optional<int64_t> when;",
                     "  Color color = Color::kUnspecified;",
                     "  std::variant<std::monostate, Empty, Empty, "
                     "std::string> kind;",
                     "  std::vector<uint32_t> panes;",
                     "  double ratio = 0;",
                     "  uint64_t size = 0;",
                     "  std::vector<std::string> tags;"):
            self.assertIn(line + "\n", header)

    def test_oneof_members_have_index_constants(self):
        self.assertEqual(0, self.generate(SMALL).returncode)
        header = self.output("host_v1.h")
        self.assertIn("  static constexpr size_t kNone = 1;", header)
        self.assertIn("  static constexpr size_t kOther = 2;", header)
        self.assertIn("  static constexpr size_t kText = 3;", header)

    def test_a_message_follows_the_messages_it_holds(self):
        self.assertEqual(0, self.generate(SMALL).returncode)
        header = self.output("host_v1.h")
        self.assertLess(header.index("struct Inner {"),
                        header.index("struct Outer {"))
        self.assertLess(header.index("struct Empty {"),
                        header.index("struct Outer {"))

    def test_every_message_has_encode_and_decode(self):
        self.assertEqual(0, self.generate(SMALL).returncode)
        header = self.output("host_v1.h")
        for name in ("Outer", "Inner", "Empty"):
            self.assertIn("std::string Encode(const %s& message);" % name,
                          header)
            self.assertIn("std::optional<%s> Decode<%s>(" % (name, name),
                          header)

    def test_the_proto_digest_is_in_the_header(self):
        self.assertEqual(0, self.generate(SMALL).returncode)
        digest = hashlib.sha256(SMALL.encode()).hexdigest()
        self.assertIn('inline constexpr std::string_view kProtoSha256 =\n'
                      '    "%s";' % digest, self.output("host_v1.h"))

    def test_an_unchanged_file_is_not_rewritten(self):
        self.assertEqual(0, self.generate(SMALL).returncode)
        path = os.path.join(self.dir, "out", "host_v1.cc")
        os.utime(path, (1, 1))
        self.assertEqual(0, self.generate(SMALL).returncode)
        self.assertEqual(1, os.path.getmtime(path))

    def test_a_changed_file_is_rewritten(self):
        self.assertEqual(0, self.generate(SMALL).returncode)
        path = os.path.join(self.dir, "out", "host_v1.cc")
        os.utime(path, (1, 1))
        self.assertEqual(0, self.generate(SMALL.replace(
            "uint64 size = 1;", "uint64 size = 3;")).returncode)
        self.assertNotEqual(1, os.path.getmtime(path))

    def test_the_output_is_ascii(self):
        self.assertEqual(0, self.generate(
            SMALL.replace("// A comment.", "// A comment \u2014 here."))
            .returncode)
        for name in ("host_v1.h", "host_v1.cc"):
            self.output(name).encode("ascii")

    # The corpus table.

    def corpus(self, cases):
        directory = os.path.join(self.dir, "corpus")
        os.makedirs(directory, exist_ok=True)
        for name, data in cases.items():
            self.write(os.path.join("corpus", name), data)
        return directory

    def test_the_corpus_table_holds_name_type_and_bytes(self):
        corpus = self.corpus({
            "inner_tags.txt": "# message: phi.host.v1.Inner\nsize: 1\n",
            "inner_tags.bin": b"\x08\x01\x12\x01\x00",
            "empty.txt": "# message: phi.host.v1.Empty\n",
            "empty.bin": b""})
        result = self.generate(SMALL, "--corpus", corpus, "--corpus-sha256",
                               tree_digest(corpus))
        self.assertEqual(0, result.returncode, result.stderr)
        table = self.output("host_v1_corpus.cc")
        self.assertIn('{"empty", "Empty", std::string_view("", 0)}', table)
        self.assertIn('{"inner_tags", "Inner", std::string_view("\\010\\001'
                      '\\022\\001\\000", 5)}', table)
        self.assertLess(table.index('"empty"'), table.index('"inner_tags"'))
        self.assertIn("extern const size_t kCaseCount;",
                      self.output("host_v1_corpus.h"))
        self.assertIn("const size_t kCaseCount = 2;", table)

    def test_a_corpus_with_another_digest_is_refused(self):
        corpus = self.corpus({"empty.txt": "# message: phi.host.v1.Empty\n",
                              "empty.bin": b""})
        result = self.generate(SMALL, "--corpus", corpus, "--corpus-sha256",
                               "0" * 64)
        self.assertNotEqual(0, result.returncode)
        self.assertIn("corpus digest", result.stderr)

    def test_corpus_faults_are_refused(self):
        for cases, message in (
                ({"a.txt": "size: 1\n", "a.bin": b""},
                 "a.txt has no '# message:' header"),
                ({"a.bin": b""}, "a.bin has no a.txt"),
                ({"a.txt": "# message: phi.host.v1.Empty\n"},
                 "a.txt has no a.bin"),
                ({"a.txt": "# message: phi.host.v1.Nothing\n", "a.bin": b""},
                 "a.txt names an unknown message Nothing"),
                ({".hidden": "x", "a.txt": "# message: phi.host.v1.Empty\n",
                  "a.bin": b""}, "unexpected file .hidden")):
            with self.subTest(message):
                shutil.rmtree(os.path.join(self.dir, "corpus"),
                              ignore_errors=True)
                corpus = self.corpus(cases)
                result = self.generate(SMALL, "--corpus", corpus,
                                       "--corpus-sha256", tree_digest(corpus))
                self.assertNotEqual(0, result.returncode)
                self.assertIn(message, result.stderr)

    def test_coverage_lists_the_fields_no_case_sets(self):
        corpus = self.corpus({
            # Inner.size and Outer.inner (with Inner.tags) are set.
            "a.txt": "# message: phi.host.v1.Outer\n",
            "a.bin": b"\x12\x04\x08\x01\x12\x00",
            "b.txt": "# message: phi.host.v1.Outer\n",
            "b.bin": b"\x32\x00"})  # kind: none {}
        result = self.generate(SMALL, "--corpus", corpus, "--corpus-sha256",
                               tree_digest(corpus), "--report-coverage")
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertEqual(
            ["Outer.name", "Outer.items", "Outer.when", "Outer.color",
             "Outer.other", "Outer.text", "Outer.panes", "Outer.export",
             "Outer.class", "Outer.ratio"],
            [line for line in result.stdout.splitlines()
             if not line.startswith("#")])
        self.assertIn("# 10 of 14 fields set by no case", result.stdout)

    # The real schema.

    def test_the_real_schema_counts_match_an_independent_count(self):
        proto = real_proto()
        with open(proto) as f:
            text = f.read()
        # Counted from the text alone: every message and enum is top level,
        # one statement per line.
        expected = {
            "messages": len(re.findall(r"^message \w+ \{", text, re.M)),
            "enums": len(re.findall(r"^enum \w+ \{", text, re.M)),
            "oneofs": len(re.findall(r"^\s+oneof \w+ \{", text, re.M)),
            "fields": len(re.findall(
                r"^\s+(?:optional |repeated )?[\w.]+ \w+ = \d+;", text,
                re.M)),
        }
        result = subprocess.run(
            [sys.executable, SCRIPT, "--proto", proto, "--counts"],
            capture_output=True, text=True)
        self.assertEqual(0, result.returncode, result.stderr)
        counted = dict(line.split() for line in result.stdout.splitlines())
        self.assertEqual({k: str(v) for k, v in expected.items()}, counted)
        # The numbers of the pinned proto (since a64c90f: one message, two
        # enums and six fields more than 823f8e2, the detail of a refused
        # import and device_key_unavailable).
        if hashlib.sha256(text.encode()).hexdigest().startswith("8b8e17bf"):
            self.assertEqual({"messages": 339, "enums": 81, "oneofs": 47,
                              "fields": 1276}, expected)


if __name__ == "__main__":
    unittest.main()
