// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#ifndef DATACORE_CODEC_WIRE_H_
#define DATACORE_CODEC_WIRE_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Bounded, strict protobuf primitives for the data core's host schema, after
// the data core's own codec (crates/phi-runtime/src/host/wire.rs), function
// for function and limit for limit.
//
// A client and the core are built from one pinned schema revision, so the
// codec is not forward compatible on purpose: it refuses an unknown field,
// an unknown enum value, a wire type the schema does not use and a value
// outside its declared range, and a failed decode yields nothing. Encoding
// writes fields in field-number order and omits implicit defaults, the byte
// form protoc produces. The generated host_v1.cc calls these.
namespace phi_datacore::wire {

// The largest host message accepted (wire.rs MAX_MESSAGE_BYTES).
inline constexpr size_t kMaxMessageBytes = size_t{16} * 1024 * 1024;
// The schema nests far less; a deeper message is refused (wire.rs
// MAX_DEPTH). The outermost message is at depth 0.
inline constexpr int kMaxDepth = 16;

// wire.rs DecodeError, in its order.
enum class DecodeError {
  kTooLarge,
  kTruncated,
  kVarintOverflow,
  kInvalidTag,
  kWrongWireType,
  kInvalidUtf8,
  kInvalidValue,
  kUnknownField,
  kUnknownEnum,
  kDepth,
};

// One field as read off the wire: its number and its payload. The schema
// uses three wire types: varint (0), 64-bit (1, double only) and
// length-delimited (2).
struct Field {
  enum class Payload { kVarint, kFixed64, kBytes };

  uint32_t number = 0;
  Payload payload = Payload::kVarint;
  uint64_t integer = 0;    // kVarint: the value; kFixed64: the 8 bytes.
  std::string_view bytes;  // kBytes: the payload, inside the input.
};

// Takes one field into |message|; false with |*error| set refuses it.
using MergeFunction = bool (*)(void* message,
                               const Field& field,
                               int depth,
                               DecodeError* error);

// Reads a varint at |*position| of |bytes| and moves past it (wire.rs
// varint): at most ten bytes, the tenth at most 1.
bool ReadVarint(std::string_view bytes,
                size_t* position,
                uint64_t* value,
                DecodeError* error);

// Splits |bytes|, a message at |depth|, into fields and hands each to
// |merge| (wire.rs decode_at). Stops at the first refusal. The size limit
// (kMaxMessageBytes) is the caller's, checked once on the whole message, as
// wire.rs Message::decode does.
bool DecodeFields(std::string_view bytes,
                  int depth,
                  MergeFunction merge,
                  void* message,
                  DecodeError* error);

// Rust's std::str::from_utf8: no overlong form, no surrogate, nothing above
// U+10FFFF, no truncated sequence.
bool IsValidUtf8(std::string_view text);

// The readers of wire.rs Field. Each refuses a wire type its value does
// not use (kWrongWireType) and writes |*value| only when it succeeds.
bool ReadBool(const Field& field, bool* value, DecodeError* error);
bool ReadU32(const Field& field, uint32_t* value, DecodeError* error);
bool ReadU64(const Field& field, uint64_t* value, DecodeError* error);
// The 64-bit two's complement of the varint.
bool ReadI64(const Field& field, int64_t* value, DecodeError* error);
// The exact bits: a signed zero and every NaN payload keep their bytes.
bool ReadDouble(const Field& field, double* value, DecodeError* error);
// The enum's number; the generated code refuses one the enum lacks.
bool ReadEnum(const Field& field, uint64_t* number, DecodeError* error);
bool ReadString(const Field& field, std::string* value, DecodeError* error);
bool ReadBytes(const Field& field, std::string* value, DecodeError* error);
bool ReadSlice(const Field& field, std::string_view* value, DecodeError* error);
// Appends the elements of a packed repeated uint32: one length-delimited
// record of varints. A field written in several records is their
// concatenation; the unpacked form (a varint per element) is refused.
bool ReadPackedU32(const Field& field,
                   std::vector<uint32_t>* values,
                   DecodeError* error);

// The writers. The plain ones serve fields with implicit presence and omit
// the default; the *Always ones serve `optional`, oneof and repeated
// members.
void PutVarint(std::string* out, uint64_t value);
void PutBool(std::string* out, uint32_t number, bool value);
void PutBoolAlways(std::string* out, uint32_t number, bool value);
void PutU32(std::string* out, uint32_t number, uint32_t value);
void PutU32Always(std::string* out, uint32_t number, uint32_t value);
void PutU64(std::string* out, uint32_t number, uint64_t value);
void PutU64Always(std::string* out, uint32_t number, uint64_t value);
void PutI64(std::string* out, uint32_t number, int64_t value);
void PutI64Always(std::string* out, uint32_t number, int64_t value);
// Only positive zero is the default, as protoc has it: a negative zero is
// written.
void PutDouble(std::string* out, uint32_t number, double value);
void PutDoubleAlways(std::string* out, uint32_t number, double value);
void PutEnum(std::string* out, uint32_t number, uint64_t value);
void PutEnumAlways(std::string* out, uint32_t number, uint64_t value);
void PutString(std::string* out, uint32_t number, std::string_view value);
void PutStringAlways(std::string* out, uint32_t number, std::string_view value);
void PutBytes(std::string* out, uint32_t number, std::string_view value);
void PutBytesAlways(std::string* out, uint32_t number, std::string_view value);
// One record of varints, omitted when empty, as protoc writes it.
void PutPackedU32(std::string* out,
                  uint32_t number,
                  const std::vector<uint32_t>& values);
// A length-delimited record: a message member's encoded bytes.
void PutDelimited(std::string* out, uint32_t number, std::string_view value);

}  // namespace phi_datacore::wire

#endif  // DATACORE_CODEC_WIRE_H_
