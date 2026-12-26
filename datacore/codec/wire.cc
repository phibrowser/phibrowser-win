// Copyright 2026 Phinomenon Inc.
// Licensed under the Apache License, Version 2.0; see the LICENSE file.

#include "datacore/codec/wire.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace phi_datacore::wire {
namespace {

// The largest field number protobuf allows (wire.rs decode_at).
constexpr uint64_t kMaxFieldNumber = 0x1fffffff;

bool Fail(DecodeError* error, DecodeError why) {
  *error = why;
  return false;
}

bool Integer(const Field& field, uint64_t* value, DecodeError* error) {
  if (field.payload != Field::Payload::kVarint) {
    return Fail(error, DecodeError::kWrongWireType);
  }
  *value = field.integer;
  return true;
}

void PutTag(std::string* out, uint32_t number, uint32_t wire_type) {
  PutVarint(out, (uint64_t{number} << 3) | wire_type);
}

void PutInteger(std::string* out, uint32_t number, uint64_t value) {
  PutTag(out, number, 0);
  PutVarint(out, value);
}

// Whether |byte| continues a UTF-8 sequence and lies in [low, high].
bool Continues(std::string_view text, size_t at, uint8_t low, uint8_t high) {
  if (at >= text.size()) {
    return false;
  }
  const auto byte = static_cast<uint8_t>(text[at]);
  return byte >= low && byte <= high;
}

}  // namespace

bool ReadVarint(std::string_view bytes,
                size_t* position,
                uint64_t* value,
                DecodeError* error) {
  uint64_t result = 0;
  for (int index = 0; index < 10; ++index) {
    if (*position >= bytes.size()) {
      return Fail(error, DecodeError::kTruncated);
    }
    const auto byte = static_cast<uint8_t>(bytes[*position]);
    ++*position;
    if (index == 9 && byte > 1) {
      return Fail(error, DecodeError::kVarintOverflow);
    }
    result |= uint64_t{byte & 0x7fu} << (index * 7);
    if (byte < 0x80) {
      *value = result;
      return true;
    }
  }
  return Fail(error, DecodeError::kVarintOverflow);
}

bool DecodeFields(std::string_view bytes,
                  int depth,
                  MergeFunction merge,
                  void* message,
                  DecodeError* error) {
  if (depth > kMaxDepth) {
    return Fail(error, DecodeError::kDepth);
  }
  size_t position = 0;
  while (position < bytes.size()) {
    uint64_t tag = 0;
    if (!ReadVarint(bytes, &position, &tag, error)) {
      return false;
    }
    const uint64_t number = tag >> 3;
    if (number == 0 || number > kMaxFieldNumber) {
      return Fail(error, DecodeError::kInvalidTag);
    }
    Field field;
    field.number = static_cast<uint32_t>(number);
    switch (tag & 7) {
      case 0:
        field.payload = Field::Payload::kVarint;
        if (!ReadVarint(bytes, &position, &field.integer, error)) {
          return false;
        }
        break;
      case 2: {
        uint64_t length = 0;
        if (!ReadVarint(bytes, &position, &length, error)) {
          return false;
        }
        if (length > bytes.size() - position) {
          return Fail(error, DecodeError::kTruncated);
        }
        field.payload = Field::Payload::kBytes;
        field.bytes = bytes.substr(position, static_cast<size_t>(length));
        position += static_cast<size_t>(length);
        break;
      }
      // Eight little-endian bytes: the schema's only fixed-width type is
      // double.
      case 1: {
        if (bytes.size() - position < 8) {
          return Fail(error, DecodeError::kTruncated);
        }
        uint64_t bits = 0;
        for (int i = 7; i >= 0; --i) {
          bits = (bits << 8) |
                 static_cast<uint8_t>(bytes[position + static_cast<size_t>(i)]);
        }
        position += 8;
        field.payload = Field::Payload::kFixed64;
        field.integer = bits;
        break;
      }
      // 32-bit fields and groups do not occur in this schema.
      case 3:
      case 4:
      case 5:
        return Fail(error, DecodeError::kWrongWireType);
      default:
        return Fail(error, DecodeError::kInvalidTag);
    }
    if (!merge(message, field, depth, error)) {
      return false;
    }
  }
  return true;
}

bool IsValidUtf8(std::string_view text) {
  size_t at = 0;
  while (at < text.size()) {
    const auto lead = static_cast<uint8_t>(text[at]);
    if (lead < 0x80) {
      at += 1;
      continue;
    }
    // The second byte's range rules out overlong forms, surrogates and
    // values above U+10FFFF (the Unicode standard's table 3-7).
    size_t length = 0;
    uint8_t low = 0x80;
    uint8_t high = 0xbf;
    if (lead >= 0xc2 && lead <= 0xdf) {
      length = 2;
    } else if (lead == 0xe0) {
      length = 3;
      low = 0xa0;
    } else if ((lead >= 0xe1 && lead <= 0xec) || lead == 0xee || lead == 0xef) {
      length = 3;
    } else if (lead == 0xed) {
      length = 3;
      high = 0x9f;
    } else if (lead == 0xf0) {
      length = 4;
      low = 0x90;
    } else if (lead >= 0xf1 && lead <= 0xf3) {
      length = 4;
    } else if (lead == 0xf4) {
      length = 4;
      high = 0x8f;
    } else {
      return false;
    }
    if (!Continues(text, at + 1, low, high)) {
      return false;
    }
    for (size_t i = 2; i < length; ++i) {
      if (!Continues(text, at + i, 0x80, 0xbf)) {
        return false;
      }
    }
    at += length;
  }
  return true;
}

bool ReadBool(const Field& field, bool* value, DecodeError* error) {
  uint64_t integer = 0;
  if (!Integer(field, &integer, error)) {
    return false;
  }
  if (integer > 1) {
    return Fail(error, DecodeError::kInvalidValue);
  }
  *value = integer == 1;
  return true;
}

bool ReadU32(const Field& field, uint32_t* value, DecodeError* error) {
  uint64_t integer = 0;
  if (!Integer(field, &integer, error)) {
    return false;
  }
  if (integer > UINT32_MAX) {
    return Fail(error, DecodeError::kInvalidValue);
  }
  *value = static_cast<uint32_t>(integer);
  return true;
}

bool ReadU64(const Field& field, uint64_t* value, DecodeError* error) {
  return Integer(field, value, error);
}

bool ReadI64(const Field& field, int64_t* value, DecodeError* error) {
  uint64_t integer = 0;
  if (!Integer(field, &integer, error)) {
    return false;
  }
  *value = static_cast<int64_t>(integer);
  return true;
}

bool ReadDouble(const Field& field, double* value, DecodeError* error) {
  if (field.payload != Field::Payload::kFixed64) {
    return Fail(error, DecodeError::kWrongWireType);
  }
  *value = std::bit_cast<double>(field.integer);
  return true;
}

bool ReadEnum(const Field& field, uint64_t* number, DecodeError* error) {
  return Integer(field, number, error);
}

bool ReadSlice(const Field& field,
               std::string_view* value,
               DecodeError* error) {
  if (field.payload != Field::Payload::kBytes) {
    return Fail(error, DecodeError::kWrongWireType);
  }
  *value = field.bytes;
  return true;
}

bool ReadString(const Field& field, std::string* value, DecodeError* error) {
  std::string_view slice;
  if (!ReadSlice(field, &slice, error)) {
    return false;
  }
  if (!IsValidUtf8(slice)) {
    return Fail(error, DecodeError::kInvalidUtf8);
  }
  value->assign(slice);
  return true;
}

bool ReadBytes(const Field& field, std::string* value, DecodeError* error) {
  std::string_view slice;
  if (!ReadSlice(field, &slice, error)) {
    return false;
  }
  value->assign(slice);
  return true;
}

bool ReadPackedU32(const Field& field,
                   std::vector<uint32_t>* values,
                   DecodeError* error) {
  std::string_view slice;
  if (!ReadSlice(field, &slice, error)) {
    return false;
  }
  size_t position = 0;
  while (position < slice.size()) {
    uint64_t value = 0;
    if (!ReadVarint(slice, &position, &value, error)) {
      return false;
    }
    if (value > UINT32_MAX) {
      return Fail(error, DecodeError::kInvalidValue);
    }
    values->push_back(static_cast<uint32_t>(value));
  }
  return true;
}

void PutVarint(std::string* out, uint64_t value) {
  while (value >= 0x80) {
    out->push_back(static_cast<char>((value & 0x7f) | 0x80));
    value >>= 7;
  }
  out->push_back(static_cast<char>(value));
}

void PutBool(std::string* out, uint32_t number, bool value) {
  if (value) {
    PutBoolAlways(out, number, value);
  }
}

void PutBoolAlways(std::string* out, uint32_t number, bool value) {
  PutInteger(out, number, value ? 1 : 0);
}

void PutU32(std::string* out, uint32_t number, uint32_t value) {
  if (value != 0) {
    PutU32Always(out, number, value);
  }
}

void PutU32Always(std::string* out, uint32_t number, uint32_t value) {
  PutInteger(out, number, value);
}

void PutU64(std::string* out, uint32_t number, uint64_t value) {
  if (value != 0) {
    PutU64Always(out, number, value);
  }
}

void PutU64Always(std::string* out, uint32_t number, uint64_t value) {
  PutInteger(out, number, value);
}

void PutI64(std::string* out, uint32_t number, int64_t value) {
  if (value != 0) {
    PutI64Always(out, number, value);
  }
}

void PutI64Always(std::string* out, uint32_t number, int64_t value) {
  PutInteger(out, number, static_cast<uint64_t>(value));
}

void PutDouble(std::string* out, uint32_t number, double value) {
  if (std::bit_cast<uint64_t>(value) != 0) {
    PutDoubleAlways(out, number, value);
  }
}

void PutDoubleAlways(std::string* out, uint32_t number, double value) {
  PutTag(out, number, 1);
  uint64_t bits = std::bit_cast<uint64_t>(value);
  for (int i = 0; i < 8; ++i) {
    out->push_back(static_cast<char>(bits & 0xff));
    bits >>= 8;
  }
}

void PutEnum(std::string* out, uint32_t number, uint64_t value) {
  if (value != 0) {
    PutEnumAlways(out, number, value);
  }
}

void PutEnumAlways(std::string* out, uint32_t number, uint64_t value) {
  PutInteger(out, number, value);
}

void PutString(std::string* out, uint32_t number, std::string_view value) {
  if (!value.empty()) {
    PutStringAlways(out, number, value);
  }
}

void PutStringAlways(std::string* out,
                     uint32_t number,
                     std::string_view value) {
  PutDelimited(out, number, value);
}

void PutBytes(std::string* out, uint32_t number, std::string_view value) {
  if (!value.empty()) {
    PutBytesAlways(out, number, value);
  }
}

void PutBytesAlways(std::string* out, uint32_t number, std::string_view value) {
  PutDelimited(out, number, value);
}

void PutPackedU32(std::string* out,
                  uint32_t number,
                  const std::vector<uint32_t>& values) {
  if (values.empty()) {
    return;
  }
  std::string packed;
  for (uint32_t value : values) {
    PutVarint(&packed, value);
  }
  PutDelimited(out, number, packed);
}

void PutDelimited(std::string* out, uint32_t number, std::string_view value) {
  PutTag(out, number, 2);
  PutVarint(out, value.size());
  out->append(value);
}

}  // namespace phi_datacore::wire
