#!/usr/bin/env python3
# Copyright 2026 Phinomenon Inc.
# Licensed under the Apache License, Version 2.0; see the LICENSE file.
"""Generates the C++ host message codec from the data core's phi_host.proto.

Reads the pinned schema with its own parser (no protoc, standard library
only) and writes, into --out-dir:

  host_v1.h   a struct for every message and an enum class for every enum
              of the schema (namespace phi_datacore::host_v1), with Encode
              and Decode<M> for each message, and kProtoSha256;
  host_v1.cc  their code, on datacore/codec/wire.h, which mirrors the data
              core's crates/phi-runtime/src/host/wire.rs;
  host_v1_corpus.{h,cc}  with --corpus: the data core's reference cases
              (compatibility/host/v1/) as a table of name, message type and
              bytes, for the tests. Only the '# message:' line of each .txt
              and the .bin are read.

Only the proto3 subset the schema uses is accepted, the one the data core's
own generator accepts (scripts/generate_host_schema.py): top-level messages
and enums; bool, uint32, uint64, int64, double, string and bytes, enums and
messages; `optional` scalars and enums; repeated messages, strings, bytes
and (packed) uint32; oneofs. Anything else fails with the file, the line and
what it is. A file is rewritten only when its text changes, and the same
input always gives the same bytes.

Usage:
  gen_host_codec.py --proto P [--out-dir D] [--corpus DIR --corpus-sha256 H]
                    [--counts] [--report-coverage]

--corpus-sha256 is the corpus digest the lock records:
  (cd DIR && env LC_ALL=C bash -c 'sha256sum -- *') | sha256sum
--counts prints the number of messages, enums, oneofs and fields.
--report-coverage decodes every corpus case by the schema and lists the
fields no case sets.
"""

import argparse
import hashlib
import os
import re
import sys

PACKAGE = "phi.host.v1"
NAMESPACE = "phi_datacore::host_v1"
HEADER = "host_v1.h"
SOURCE = "host_v1.cc"
CORPUS_HEADER = "host_v1_corpus.h"
CORPUS_SOURCE = "host_v1_corpus.cc"
INCLUDE_DIR = "datacore/codec"

# proto type: (C++ type, default initializer or None, wire reader, writer
# for implicit presence, writer that always writes).
SCALARS = {
    "bool": ("bool", "false", "ReadBool", "PutBool", "PutBoolAlways"),
    "uint32": ("uint32_t", "0", "ReadU32", "PutU32", "PutU32Always"),
    "uint64": ("uint64_t", "0", "ReadU64", "PutU64", "PutU64Always"),
    "int64": ("int64_t", "0", "ReadI64", "PutI64", "PutI64Always"),
    "double": ("double", "0", "ReadDouble", "PutDouble", "PutDoubleAlways"),
    "string": ("std::string", None, "ReadString", "PutString",
               "PutStringAlways"),
    "bytes": ("std::string", None, "ReadBytes", "PutBytes",
              "PutBytesAlways"),
}
UNSUPPORTED_SCALARS = {"int32", "sint32", "sint64", "fixed32", "fixed64",
                       "sfixed32", "sfixed64", "float"}
REPEATABLE_SCALARS = {"string", "bytes", "uint32"}
CPP_KEYWORDS = set("""
alignas alignof and and_eq asm auto bitand bitor bool break case catch char
char8_t char16_t char32_t class compl concept const consteval constexpr
constinit const_cast continue co_await co_return co_yield decltype default
delete do double dynamic_cast else enum explicit export extern false float for
friend goto if inline int long mutable namespace new noexcept not not_eq
nullptr operator or or_eq private protected public register reinterpret_cast
requires return short signed sizeof static static_assert static_cast struct
switch template this thread_local throw true try typedef typeid typename union
unsigned using virtual void volatile wchar_t while xor xor_eq
""".split())
MAX_FIELD_NUMBER = 0x1fffffff
RESERVED_NUMBERS = range(19000, 20000)
TYPE_NAME = re.compile(r"[A-Z][A-Za-z0-9]*")
FIELD_NAME = re.compile(r"[a-z][a-z0-9_]*")
ENUM_VALUE = re.compile(r"[A-Z][A-Z0-9_]*")
CASE_NAME = re.compile(r"[a-z0-9_]+")
CASE_HEADER = re.compile(r"# message: phi\.host\.v1\.([A-Za-z0-9]+)\n")
TOKEN = re.compile(r'"[^"\n]*"|[A-Za-z_][A-Za-z0-9_.]*|-?\d+|[{}=;\[\]<>(),]')


class SchemaError(Exception):
    pass


# The parser.

class Token:
    def __init__(self, text, line):
        self.text = text
        self.line = line


def tokens(text):
    """The tokens of |text| with their lines; comments are dropped."""
    result = []
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"),
                  text, flags=re.S)
    for number, line in enumerate(text.splitlines(), 1):
        line = re.sub(r"//.*", "", line)
        position = 0
        while position < len(line):
            if line[position].isspace():
                position += 1
                continue
            match = TOKEN.match(line, position)
            if not match:
                raise SchemaError("%d: unexpected character %r" % (
                    number, line[position]))
            result.append(Token(match.group(0), number))
            position = match.end()
    return result


class Parser:
    def __init__(self, text):
        self.tokens = tokens(text)
        self.position = 0
        self.messages = []  # In the file's order.
        self.enums = []

    def fail(self, line, message):
        raise SchemaError("%d: %s" % (line, message))

    def peek(self, offset=0):
        index = self.position + offset
        return self.tokens[index] if index < len(self.tokens) else None

    def next(self):
        token = self.peek()
        if token is None:
            last = self.tokens[-1].line if self.tokens else 1
            self.fail(last, "unexpected end of file")
        self.position += 1
        return token

    def expect(self, text):
        token = self.next()
        if token.text != text:
            self.fail(token.line, "expected %r, found %r" % (text,
                                                              token.text))
        return token

    def name(self):
        token = self.next()
        if not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_.]*", token.text):
            self.fail(token.line, "expected a name, found %r" % token.text)
        return token

    def number(self):
        token = self.next()
        if not re.fullmatch(r"-?\d+", token.text):
            self.fail(token.line, "expected a number, found %r" % token.text)
        return int(token.text)

    def parse(self):
        first = self.peek()
        if not first or first.text != "syntax":
            self.fail(first.line if first else 1, "syntax must be proto3")
        self.next()
        self.expect("=")
        syntax = self.next()
        if syntax.text != '"proto3"':
            self.fail(syntax.line, "syntax must be proto3")
        self.expect(";")
        package = None
        while self.peek():
            token = self.next()
            if token.text == "package":
                name = self.name()
                if name.text != PACKAGE:
                    self.fail(name.line, "package must be " + PACKAGE)
                self.expect(";")
                package = name
            elif token.text == "message":
                self.message(token)
            elif token.text == "enum":
                self.enum(token)
            elif token.text in ("import", "option", "service", "extend"):
                self.fail(token.line, "%s is not supported" % token.text)
            else:
                self.fail(token.line, "unexpected %r" % token.text)
        if not package:
            self.fail(1, "package must be " + PACKAGE)

    def message(self, start):
        name = self.name()
        message = {"name": name.text, "line": start.line, "fields": [],
                   "oneofs": []}
        self.expect("{")
        while True:
            token = self.next()
            if token.text == "}":
                break
            if token.text in ("message", "enum"):
                self.fail(token.line, "nested %s is not supported" %
                          token.text)
            if token.text == "oneof":
                oneof = self.name()
                message["oneofs"].append({"name": oneof.text,
                                          "line": token.line})
                self.expect("{")
                while self.peek() and self.peek().text != "}":
                    first = self.next()
                    if first.text in ("optional", "repeated", "required"):
                        self.fail(first.line, "label in a oneof")
                    self.field(message, first, None, oneof.text)
                self.expect("}")
                continue
            label = None
            if token.text in ("optional", "repeated"):
                label = token.text
                token = self.next()
            self.field(message, token, label, None)
        self.messages.append(message)

    def field(self, message, first, label, oneof):
        if first.text in ("reserved", "extensions", "option", "required",
                          "group"):
            self.fail(first.line, "%s is not supported" % first.text)
        if first.text == "map" and self.peek() and self.peek().text == "<":
            self.fail(first.line, "map is not supported")
        if not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_.]*", first.text):
            self.fail(first.line, "unexpected %r" % first.text)
        name = self.name()
        self.expect("=")
        number = self.number()
        token = self.next()
        if token.text == "[":
            self.fail(token.line, "field options are not supported")
        if token.text != ";":
            self.fail(token.line, "expected ';', found %r" % token.text)
        message["fields"].append({
            "type": first.text, "name": name.text, "number": number,
            "label": label, "oneof": oneof, "line": first.line})

    def enum(self, start):
        name = self.name()
        enum = {"name": name.text, "line": start.line, "values": []}
        self.expect("{")
        while True:
            token = self.next()
            if token.text == "}":
                break
            if token.text in ("option", "reserved"):
                self.fail(token.line, "%s is not supported" % token.text)
            self.expect("=")
            number = self.number()
            end = self.next()
            if end.text == "[":
                self.fail(end.line, "enum value options are not supported")
            if end.text != ";":
                self.fail(end.line, "expected ';', found %r" % end.text)
            enum["values"].append({"name": token.text, "number": number,
                                   "line": token.line})
        self.enums.append(enum)


# The checks and the C++ names.

def pascal(name):
    return "".join(part[:1].upper() + part[1:].lower()
                   for part in name.split("_") if part)


def screaming(name):
    return re.sub(r"(?<!^)(?=[A-Z])", "_", name).upper()


def member_name(name):
    return name + "_" if name in CPP_KEYWORDS else name


class Schema:
    def __init__(self, text):
        parser = Parser(text)
        parser.parse()
        self.messages = parser.messages
        self.enums = parser.enums
        self.by_name = {}
        for item in self.enums + self.messages:
            if not TYPE_NAME.fullmatch(item["name"]):
                raise SchemaError("%d: type name %s is not CamelCase" % (
                    item["line"], item["name"]))
            if item["name"] in self.by_name:
                raise SchemaError("%d: type %s defined twice" % (
                    item["line"], item["name"]))
            self.by_name[item["name"]] = item
        for enum in self.enums:
            self.check_enum(enum)
        for message in self.messages:
            self.check_message(message)
        self.order = self.dependency_order()

    @staticmethod
    def check_enum(enum):
        values = enum["values"]
        if not values or values[0]["number"] != 0:
            raise SchemaError("%d: enum %s must start at 0" % (
                enum["line"], enum["name"]))
        prefix = screaming(enum["name"]) + "_"
        numbers, names = set(), set()
        for value in values:
            line = value["line"]
            if not ENUM_VALUE.fullmatch(value["name"]):
                raise SchemaError("%d: enum value %s is not UPPER_CASE" % (
                    line, value["name"]))
            if not value["name"].startswith(prefix) or \
                    len(value["name"]) == len(prefix):
                raise SchemaError("%d: enum value %s lacks the prefix %s" % (
                    line, value["name"], prefix))
            if value["number"] < 0 or value["number"] > 0xffffffff:
                raise SchemaError("%d: enum value %s is out of range" % (
                    line, value["name"]))
            if value["number"] in numbers:
                raise SchemaError("%d: enum number %d used twice" % (
                    line, value["number"]))
            numbers.add(value["number"])
            value["cpp"] = "k" + pascal(value["name"][len(prefix):])
            if value["cpp"] in names:
                raise SchemaError("%d: enum value %s repeats the C++ name %s"
                                  % (line, value["name"], value["cpp"]))
            names.add(value["cpp"])

    def check_message(self, message):
        numbers, names = set(), set()
        oneof_names = {o["name"] for o in message["oneofs"]}
        for oneof in message["oneofs"]:
            if not FIELD_NAME.fullmatch(oneof["name"]):
                raise SchemaError("%d: oneof name %s is not lower_case" % (
                    oneof["line"], oneof["name"]))
        for field in message["fields"]:
            line, kind, label = field["line"], field["type"], field["label"]
            if not FIELD_NAME.fullmatch(field["name"]):
                raise SchemaError("%d: field name %s is not lower_case" % (
                    line, field["name"]))
            if field["name"] in names or field["name"] in oneof_names:
                raise SchemaError("%d: field name %s used twice" % (
                    line, field["name"]))
            names.add(field["name"])
            number = field["number"]
            if not 1 <= number <= MAX_FIELD_NUMBER or \
                    number in RESERVED_NUMBERS:
                raise SchemaError("%d: field number %d is not allowed" % (
                    line, number))
            if number in numbers:
                raise SchemaError("%d: field number %d used twice" % (
                    line, number))
            numbers.add(number)
            if kind in UNSUPPORTED_SCALARS:
                raise SchemaError("%d: type %s is not supported" % (line,
                                                                    kind))
            if kind in SCALARS:
                field["kind"] = "scalar"
            elif "." in kind:
                raise SchemaError("%d: qualified type %s is not supported" %
                                  (line, kind))
            elif kind in self.by_name:
                field["kind"] = ("enum" if self.by_name[kind] in self.enums
                                 else "message")
            else:
                raise SchemaError("%d: unknown type %s" % (line, kind))
            if label == "repeated":
                if field["kind"] == "enum":
                    raise SchemaError("%d: repeated enum is not supported" %
                                      line)
                if field["kind"] == "scalar" and \
                        kind not in REPEATABLE_SCALARS:
                    raise SchemaError("%d: repeated %s is not supported" % (
                        line, kind))
            if label == "optional" and field["kind"] == "message":
                raise SchemaError("%d: optional message is not supported" %
                                  line)
        message["fields"].sort(key=lambda field: field["number"])

    def dependency_order(self):
        """The messages, each after every message it holds (a DAG: a struct
        holds its members by value)."""
        order, state = [], {}

        def visit(message, line):
            mark = state.get(message["name"])
            if mark == "done":
                return
            if mark == "open":
                raise SchemaError("%d: message cycle through %s" % (
                    message["line"], message["name"]))
            state[message["name"]] = "open"
            for field in message["fields"]:
                if field["kind"] == "message":
                    visit(self.by_name[field["type"]], field["line"])
            state[message["name"]] = "done"
            order.append(message)

        for message in self.messages:
            visit(message, message["line"])
        return order

    def counts(self):
        return [("messages", len(self.messages)), ("enums", len(self.enums)),
                ("oneofs", sum(len(m["oneofs"]) for m in self.messages)),
                ("fields", sum(len(m["fields"]) for m in self.messages))]


# The C++ text.

def cpp_type(schema, field):
    if field["kind"] == "scalar":
        return SCALARS[field["type"]][0]
    return field["type"]


def oneof_members(message, oneof):
    """The fields of |oneof| in the file's order: alternative 1, 2, ..."""
    members = [f for f in message["fields"] if f["oneof"] == oneof["name"]]
    return sorted(members, key=lambda f: f["line"])


def index_constant(field):
    return "k" + pascal(field["name"])


def member_declaration(schema, message, field):
    """The member line of |field|, or None for a oneof member after the
    first (the oneof is one member)."""
    name = member_name(field["name"])
    kind = cpp_type(schema, field)
    if field["oneof"]:
        oneof = next(o for o in message["oneofs"]
                     if o["name"] == field["oneof"])
        members = oneof_members(message, oneof)
        if min(f["number"] for f in members) != field["number"]:
            return None
        types = ", ".join(cpp_type(schema, f) for f in members)
        text = "std::variant<std::monostate, %s> %s;" % (
            types, member_name(oneof["name"]))
        name, field = oneof["name"], dict(field, name=oneof["name"])
    elif field["label"] == "repeated":
        text = "std::vector<%s> %s;" % (kind, name)
    elif field["label"] == "optional" or field["kind"] == "message":
        text = "std::optional<%s> %s;" % (kind, name)
    elif field["kind"] == "enum":
        zero = schema.by_name[field["type"]]["values"][0]["cpp"]
        text = "%s %s = %s::%s;" % (kind, name, kind, zero)
    else:
        default = SCALARS[field["type"]][1]
        text = "%s %s%s;" % (kind, name,
                             " = " + default if default else "")
    if member_name(field["name"]) != field["name"]:
        text += "  // proto: " + field["name"]
    return "  " + text


def header_text(schema, digest):
    out = [
        "// Generated by datacore/tools/gen_host_codec.py from "
        "phi_host.proto. Do not edit.",
        "//",
        "// The data core's host messages (package %s) as plain structs." %
        PACKAGE,
        "// A oneof is one std::variant member: alternative 0 is unset, the",
        "// members follow in the file's order; each member's index is a",
        "// constant of the struct (k<Member>), for std::get_if<I> and",
        "// emplace<I>. Encode never fails; an unset oneof writes nothing, and",
        "// an enum value the enum lacks is written as it is (the data core",
        "// refuses both).",
        "// Decode refuses what the data core's codec refuses (wire.h).",
        "",
        "#ifndef DATACORE_CODEC_HOST_V1_H_",
        "#define DATACORE_CODEC_HOST_V1_H_",
        "",
        "#include <cstddef>",
        "#include <cstdint>",
        "#include <optional>",
        "#include <string>",
        "#include <string_view>",
        "#include <variant>",
        "#include <vector>",
        "",
        '#include "datacore/codec/wire.h"',
        "",
        "namespace %s {" % NAMESPACE,
        "",
        "using DecodeError = wire::DecodeError;",
        "",
        "// The sha256 of the phi_host.proto this file was generated from.",
        "inline constexpr std::string_view kProtoSha256 =",
        '    "%s";' % digest,
        "inline constexpr size_t kMaxMessageBytes = wire::kMaxMessageBytes;",
        "",
    ]
    for enum in schema.enums:
        out.append("// %s.%s (phi_host.proto:%d)" % (PACKAGE, enum["name"],
                                                     enum["line"]))
        out.append("enum class %s : uint32_t {" % enum["name"])
        for value in enum["values"]:
            out.append("  %s = %d," % (value["cpp"], value["number"]))
        out.append("};")
        out.append("")
    for message in schema.order:
        name = message["name"]
        out.append("// %s.%s (phi_host.proto:%d)" % (PACKAGE, name,
                                                     message["line"]))
        out.append("struct %s {" % name)
        for oneof in message["oneofs"]:
            for index, field in enumerate(oneof_members(message, oneof), 1):
                out.append("  static constexpr size_t %s = %d;" % (
                    index_constant(field), index))
        for field in message["fields"]:
            line = member_declaration(schema, message, field)
            if line:
                out.append(line)
        out.append("")
        out.append("  bool operator==(const %s&) const = default;" % name)
        out.append("};")
        out.append("")
    out.append("template <class M>")
    out.append("std::optional<M> Decode(std::string_view bytes,")
    out.append("                        DecodeError* why = nullptr);")
    out.append("")
    for message in schema.order:
        name = message["name"]
        out.append("std::string Encode(const %s& message);" % name)
        out.append("template <>")
        out.append("std::optional<%s> Decode<%s>(std::string_view bytes,"
                   % (name, name))
        out.append("    DecodeError* why);")
    out.append("")
    out.append("}  // namespace %s" % NAMESPACE)
    out.append("")
    out.append("#endif  // DATACORE_CODEC_HOST_V1_H_")
    return "\n".join(out) + "\n"


def encode_lines(schema, message, field):
    """The statements that write |field| of |message| into |out|."""
    number = field["number"]
    name = "message." + member_name(field["name"])
    is_message = field["kind"] == "message"
    if field["kind"] == "scalar":
        _, _, _, put, always = SCALARS[field["type"]]
    else:
        put, always = "PutEnum", "PutEnumAlways"

    def value(expression):
        if field["kind"] == "enum":
            return "static_cast<uint64_t>(%s)" % expression
        return expression

    def write(expression, writer):
        if is_message:
            return "PutMessage(out, %d, %s);" % (number, expression)
        return "wire::%s(out, %d, %s);" % (writer, number, value(expression))

    if field["oneof"]:
        oneof = next(o for o in message["oneofs"]
                     if o["name"] == field["oneof"])
        return [
            "  if (const auto* value =",
            "          std::get_if<%s::%s>(&message.%s)) {" % (
                message["name"], index_constant(field),
                member_name(oneof["name"])),
            "    " + write("*value", always),
            "  }"]
    if field["label"] == "repeated":
        if field["type"] == "uint32":
            return ["  wire::PutPackedU32(out, %d, %s);" % (number, name)]
        return ["  for (const auto& value : %s) {" % name,
                "    " + write("value", always),
                "  }"]
    if field["label"] == "optional" or is_message:
        return ["  if (%s) {" % name,
                "    " + write("*" + name, always),
                "  }"]
    return ["  " + write(name, put)]


def merge_lines(schema, message, field):
    """The case of |field| in Merge()."""
    target = "message->" + member_name(field["name"])
    if field["oneof"]:
        oneof = next(o for o in message["oneofs"]
                     if o["name"] == field["oneof"])
        target = "message->%s.emplace<%s::%s>()" % (
            member_name(oneof["name"]), message["name"],
            index_constant(field))
    elif field["label"] == "repeated":
        if field["type"] == "uint32":
            return ["    case %d:" % field["number"],
                    "      return wire::ReadPackedU32(field, &%s, error);" %
                    target]
        target += ".emplace_back()"
    elif field["label"] == "optional" or field["kind"] == "message":
        target += ".emplace()"
    if field["kind"] == "message":
        call = "ReadMessage(field, depth, &%s, error)" % target
    elif field["kind"] == "enum":
        call = "ReadEnum(field, &%s, error)" % target
    else:
        call = "wire::%s(field, &%s, error)" % (SCALARS[field["type"]][2],
                                                 target)
    return ["    case %d:" % field["number"], "      return %s;" % call]


def source_text(schema):
    out = [
        "// Generated by datacore/tools/gen_host_codec.py from "
        "phi_host.proto. Do not edit.",
        "",
        '#include "datacore/codec/host_v1.h"',
        "",
        "#include <cstddef>",
        "#include <cstdint>",
        "#include <optional>",
        "#include <string>",
        "#include <string_view>",
        "#include <variant>",
        "#include <vector>",
        "",
        '#include "datacore/codec/wire.h"',
        "",
        "namespace %s {" % NAMESPACE,
        "namespace {",
        "",
        "using wire::Field;",
        "",
    ]
    for message in schema.order:
        out.append("void EncodeTo(const %s& message, std::string* out);" %
                   message["name"])
        out.append("bool Merge(%s* message, const Field& field, int depth,"
                   % message["name"])
        out.append("           DecodeError* error);")
    out += [
        "",
        "template <class M>",
        "bool MergeAny(void* message, const Field& field, int depth,",
        "              DecodeError* error) {",
        "  return Merge(static_cast<M*>(message), field, depth, error);",
        "}",
        "",
        "template <class M>",
        "bool DecodeAt(std::string_view bytes, int depth, M* message,",
        "              DecodeError* error) {",
        "  return wire::DecodeFields(bytes, depth, &MergeAny<M>, message, "
        "error);",
        "}",
        "",
        "// A message member is decoded afresh: a second occurrence on the "
        "wire",
        "// replaces the first (wire.rs, Field::message).",
        "template <class M>",
        "bool ReadMessage(const Field& field, int depth, M* message,",
        "                 DecodeError* error) {",
        "  std::string_view body;",
        "  return wire::ReadSlice(field, &body, error) &&",
        "         DecodeAt(body, depth + 1, message, error);",
        "}",
        "",
        "// A message member is written whenever it is set, even when empty.",
        "template <class M>",
        "void PutMessage(std::string* out, uint32_t number, const M& "
        "message) {",
        "  std::string body;",
        "  EncodeTo(message, &body);",
        "  wire::PutDelimited(out, number, body);",
        "}",
        "",
        "template <class M>",
        "std::optional<M> DecodeRoot(std::string_view bytes, DecodeError* "
        "why) {",
        "  DecodeError error = DecodeError::kTooLarge;",
        "  M message;",
        "  if (bytes.size() > wire::kMaxMessageBytes ||",
        "      !DecodeAt(bytes, 0, &message, &error)) {",
        "    if (why) {",
        "      *why = error;",
        "    }",
        "    return std::nullopt;",
        "  }",
        "  return message;",
        "}",
        "",
    ]
    for enum in schema.enums:
        name = enum["name"]
        out += [
            "bool ReadEnum(const Field& field, %s* value, DecodeError* error)"
            " {" % name,
            "  uint64_t number = 0;",
            "  if (!wire::ReadEnum(field, &number, error)) {",
            "    return false;",
            "  }",
            "  switch (number) {",
        ]
        out += ["    case %d:" % value["number"] for value in enum["values"]]
        out += [
            "      *value = static_cast<%s>(number);" % name,
            "      return true;",
            "    default:",
            "      *error = DecodeError::kUnknownEnum;",
            "      return false;",
            "  }",
            "}",
            "",
        ]
    for message in schema.order:
        name, fields = message["name"], message["fields"]
        out.append("void EncodeTo(const %s& %s, std::string* %s) {" % (
            name, "message" if fields else "", "out" if fields else ""))
        for field in fields:
            out += encode_lines(schema, message, field)
        out.append("}")
        out.append("")
        if not fields:
            # A message without members has no known field at all.
            out += ["bool Merge(%s*, const Field&, int, DecodeError* error) {"
                    % name,
                    "  *error = DecodeError::kUnknownField;",
                    "  return false;",
                    "}",
                    ""]
            continue
        depth = "depth" if any(f["kind"] == "message" for f in fields) \
            else ""
        out.append("bool Merge(%s* message, const Field& field, int %s," % (
            name, depth))
        out.append("           DecodeError* error) {")
        out.append("  switch (field.number) {")
        for field in fields:
            out += merge_lines(schema, message, field)
        out += ["    default:",
                "      *error = DecodeError::kUnknownField;",
                "      return false;",
                "  }",
                "}",
                ""]
    out.append("}  // namespace")
    out.append("")
    for message in schema.order:
        name = message["name"]
        out += [
            "std::string Encode(const %s& message) {" % name,
            "  std::string out;",
            "  EncodeTo(message, &out);",
            "  return out;",
            "}",
            "",
            "template <>",
            "std::optional<%s> Decode<%s>(std::string_view bytes," % (name,
                                                                     name),
            "    DecodeError* why) {",
            "  return DecodeRoot<%s>(bytes, why);" % name,
            "}",
            "",
        ]
    out.append("}  // namespace %s" % NAMESPACE)
    return "\n".join(out) + "\n"


# The corpus.

def corpus_digest(directory, names):
    lines = []
    for name in names:
        with open(os.path.join(directory, name), "rb") as f:
            lines.append("%s  %s\n" % (hashlib.sha256(f.read()).hexdigest(),
                                       name))
    return hashlib.sha256("".join(lines).encode()).hexdigest()


def read_corpus(schema, directory, expected_digest):
    """The cases of |directory| as (name, type, bytes), sorted by name,
    after checking the digest of the whole directory."""
    try:
        names = sorted(os.listdir(directory))
    except OSError as error:
        raise SchemaError("cannot read the corpus: %s" % error)
    for name in names:
        stem, extension = os.path.splitext(name)
        if extension not in (".txt", ".bin") or not \
                CASE_NAME.fullmatch(stem):
            raise SchemaError("corpus: unexpected file %s" % name)
    found = corpus_digest(directory, names)
    if found != expected_digest:
        raise SchemaError(
            "the corpus digest of %s is %s, not %s; the corpus changed, or "
            "update the lock deliberately" % (directory, found,
                                              expected_digest))
    cases = []
    for name in names:
        stem, extension = os.path.splitext(name)
        if extension == ".bin":
            if stem + ".txt" not in names:
                raise SchemaError("corpus: %s has no %s.txt" % (name, stem))
            continue
        if stem + ".bin" not in names:
            raise SchemaError("corpus: %s has no %s.bin" % (name, stem))
        with open(os.path.join(directory, name), encoding="utf-8") as f:
            header = CASE_HEADER.match(f.readline())
        if not header:
            raise SchemaError("corpus: %s has no '# message:' header" % name)
        kind = header.group(1)
        if kind not in {m["name"] for m in schema.messages}:
            raise SchemaError("corpus: %s names an unknown message %s" % (
                name, kind))
        with open(os.path.join(directory, stem + ".bin"), "rb") as f:
            cases.append((stem, kind, f.read()))
    if not cases:
        raise SchemaError("corpus: no case in %s" % directory)
    return cases


def octal(data):
    return "".join("\\%03o" % byte for byte in data)


def corpus_header_text():
    return "\n".join([
        "// Generated by datacore/tools/gen_host_codec.py from the data "
        "core's",
        "// reference cases. Do not edit. For the tests only.",
        "",
        "#ifndef DATACORE_CODEC_HOST_V1_CORPUS_H_",
        "#define DATACORE_CODEC_HOST_V1_CORPUS_H_",
        "",
        "#include <cstddef>",
        "#include <string_view>",
        "",
        "namespace %s::corpus {" % NAMESPACE,
        "",
        "// One case: its file name without the extension, the message type "
        "its",
        "// .txt names, and its .bin (protoc's encoding of the .txt).",
        "struct Case {",
        "  std::string_view name;",
        "  std::string_view type;",
        "  std::string_view bytes;",
        "};",
        "",
        "extern const Case kCases[];",
        "extern const size_t kCaseCount;",
        "",
        "}  // namespace %s::corpus" % NAMESPACE,
        "",
        "#endif  // DATACORE_CODEC_HOST_V1_CORPUS_H_",
        ""])


def corpus_source_text(cases):
    out = [
        "// Generated by datacore/tools/gen_host_codec.py. Do not edit.",
        "",
        '#include "datacore/codec/host_v1_corpus.h"',
        "",
        "#include <cstddef>",
        "#include <string_view>",
        "",
        "namespace %s::corpus {" % NAMESPACE,
        "",
        "const Case kCases[] = {",
    ]
    for name, kind, data in cases:
        chunks = [data[i:i + 16] for i in range(0, len(data), 16)] or [b""]
        if len(chunks) == 1:
            out.append('    {"%s", "%s", std::string_view("%s", %d)},' % (
                name, kind, octal(chunks[0]), len(data)))
            continue
        out.append('    {"%s", "%s",' % (name, kind))
        out.append("     std::string_view(")
        out += ['         "%s"' % octal(chunk) for chunk in chunks]
        out[-1] += ","
        out.append("         %d)}," % len(data))
    out += [
        "};",
        "const size_t kCaseCount = %d;" % len(cases),
        "",
        "}  // namespace %s::corpus" % NAMESPACE,
        ""]
    return "\n".join(out)


# Coverage: which fields the corpus sets.

def varint(data, position):
    result, shift = 0, 0
    while True:
        if position >= len(data) or shift > 63:
            raise SchemaError("bad varint")
        byte = data[position]
        position += 1
        result |= (byte & 0x7f) << shift
        shift += 7
        if byte < 0x80:
            return result, position


def walk(schema, message, data, seen):
    fields = {f["number"]: f for f in message["fields"]}
    position = 0
    while position < len(data):
        tag, position = varint(data, position)
        number, wire_type = tag >> 3, tag & 7
        field = fields.get(number)
        if not field:
            raise SchemaError("unknown field %d of %s" % (number,
                                                          message["name"]))
        seen.add((message["name"], field["name"]))
        if wire_type == 0:
            _, position = varint(data, position)
        elif wire_type == 1:
            position += 8
        elif wire_type == 2:
            length, position = varint(data, position)
            body = data[position:position + length]
            position += length
            if field["kind"] == "message":
                walk(schema, schema.by_name[field["type"]], body, seen)
        else:
            raise SchemaError("wire type %d" % wire_type)
        if position > len(data):
            raise SchemaError("truncated %s" % message["name"])


def coverage(schema, cases):
    seen = set()
    for name, kind, data in cases:
        try:
            walk(schema, schema.by_name[kind], data, seen)
        except SchemaError as error:
            raise SchemaError("corpus: %s does not decode: %s" % (name,
                                                                  error))
    lines = []
    total = 0
    for message in schema.messages:
        for field in sorted(message["fields"], key=lambda f: f["line"]):
            total += 1
            if (message["name"], field["name"]) not in seen:
                lines.append("%s.%s" % (message["name"], field["name"]))
    lines.append("# %d of %d fields set by no case" % (len(lines), total))
    return lines


# Writing.

def write_if_changed(path, text):
    try:
        with open(path, encoding="ascii") as f:
            if f.read() == text:
                return
    except (OSError, UnicodeDecodeError):
        pass
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    temporary = path + ".tmp"
    with open(temporary, "w", encoding="ascii") as f:
        f.write(text)
    os.replace(temporary, path)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--proto", required=True)
    parser.add_argument("--out-dir")
    parser.add_argument("--corpus")
    parser.add_argument("--corpus-sha256")
    parser.add_argument("--counts", action="store_true")
    parser.add_argument("--report-coverage", action="store_true")
    args = parser.parse_args()
    if bool(args.corpus) != bool(args.corpus_sha256):
        parser.error("--corpus and --corpus-sha256 go together")
    if args.report_coverage and not args.corpus:
        parser.error("--report-coverage needs --corpus")
    try:
        with open(args.proto, "rb") as f:
            raw = f.read()
    except OSError as error:
        sys.exit("gen_host_codec: cannot read %s: %s" % (args.proto, error))
    where = os.path.basename(args.proto)
    try:
        schema = Schema(raw.decode("utf-8"))
        cases = (read_corpus(schema, args.corpus, args.corpus_sha256)
                 if args.corpus else None)
        report = coverage(schema, cases) if args.report_coverage else []
    except SchemaError as error:
        message = str(error)
        if re.match(r"\d+: ", message):
            message = "%s:%s" % (where, message)
        sys.exit("gen_host_codec: " + message)
    except UnicodeDecodeError as error:
        sys.exit("gen_host_codec: %s is not UTF-8: %s" % (where, error))
    if args.counts:
        for name, count in schema.counts():
            print("%s %d" % (name, count))
    for line in report:
        print(line)
    if args.out_dir:
        digest = hashlib.sha256(raw).hexdigest()
        files = {HEADER: header_text(schema, digest),
                 SOURCE: source_text(schema)}
        if cases is not None:
            files[CORPUS_HEADER] = corpus_header_text()
            files[CORPUS_SOURCE] = corpus_source_text(cases)
        for name, text in files.items():
            write_if_changed(os.path.join(args.out_dir, name), text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
