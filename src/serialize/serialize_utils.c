#include <string.h>
#include "serialize_utils.h"

// Reader initialization
bool encoding_reader_init(EncodingByteReader *reader, const uint8_t *src, size_t size) {
    if (!reader || !src) {
        return false;
    }

    reader->src = src;
    reader->remaining = size;
    return true;
}

// Reader validation
bool encoding_reader_can_read(const EncodingByteReader *reader, size_t num_bytes) {
    if (!reader || !reader->src) {
        return false;
    }

    return num_bytes <= reader->remaining;
}

bool encoding_reader_can_read_array(const EncodingByteReader *reader, size_t count, size_t element_size) {
    if (!reader || !reader->src || !element_size) {
        return false;
    }

    return count <= reader->remaining / element_size;
}

// Generic reading operations
bool encoding_reader_read_bytes(EncodingByteReader *reader, void *destination, size_t num_bytes) {
    if (!destination || !encoding_reader_can_read(reader, num_bytes)) {
        return false;
    }

    memcpy(destination, reader->src, num_bytes);

    reader->src += num_bytes;
    reader->remaining -= num_bytes;
    return true;
}

bool encoding_reader_skip(EncodingByteReader *reader, size_t num_bytes) {
    if (!encoding_reader_can_read(reader, num_bytes)) {
        return false;
    }

    reader->src += num_bytes;
    reader->remaining -= num_bytes;
    return true;
}

bool encoding_reader_read_fixed_string(EncodingByteReader *reader, char *destination, size_t size) {
    if (!destination || size == 0) {
        return false;
    }

    if (!encoding_reader_read_bytes(reader, destination, size)) {
        return false;
    }

    destination[size - 1] = '\0';

    return true;
}

// Unsigned integer reading
bool encoding_reader_read_u8(EncodingByteReader *reader, uint8_t *value) {
    if (!value || !encoding_reader_can_read(reader, sizeof(uint8_t))) {
        return false;
    }

    *value = load_u8_le(reader->src);

    reader->src += sizeof(uint8_t);
    reader->remaining -= sizeof(uint8_t);
    return true;
}

bool encoding_reader_read_u16(EncodingByteReader *reader, uint16_t *value) {
    if (!value || !encoding_reader_can_read(reader, sizeof(uint16_t))) {
        return false;
    }

    *value = load_u16_le(reader->src);

    reader->src += sizeof(uint16_t);
    reader->remaining -= sizeof(uint16_t);
    return true;
}

bool encoding_reader_read_u32(EncodingByteReader *reader, uint32_t *value) {
    if (!value || !encoding_reader_can_read(reader, sizeof(uint32_t))) {
        return false;
    }

    *value = load_u32_le(reader->src);

    reader->src += sizeof(uint32_t);
    reader->remaining -= sizeof(uint32_t);
    return true;
}

bool encoding_reader_read_u64(EncodingByteReader *reader, uint64_t *value) {
    if (!value || !encoding_reader_can_read(reader, sizeof(uint64_t))) {
        return false;
    }

    *value = load_u64_le(reader->src);

    reader->src += sizeof(uint64_t);
    reader->remaining -= sizeof(uint64_t);
    return true;
}

// Signed integer reading
bool encoding_reader_read_i8(EncodingByteReader *reader, int8_t *value) {
    if (!value || !encoding_reader_can_read(reader, sizeof(int8_t))) {
        return false;
    }

    *value = load_i8_le(reader->src);

    reader->src += sizeof(int8_t);
    reader->remaining -= sizeof(int8_t);
    return true;
}

bool encoding_reader_read_i16(EncodingByteReader *reader, int16_t *value) {
    if (!value || !encoding_reader_can_read(reader, sizeof(int16_t))) {
        return false;
    }

    *value = load_i16_le(reader->src);

    reader->src += sizeof(int16_t);
    reader->remaining -= sizeof(int16_t);
    return true;
}

bool encoding_reader_read_i32(EncodingByteReader *reader, int32_t *value) {
    if (!value || !encoding_reader_can_read(reader, sizeof(int32_t))) {
        return false;
    }

    *value = load_i32_le(reader->src);

    reader->src += sizeof(int32_t);
    reader->remaining -= sizeof(int32_t);
    return true;
}

bool encoding_reader_read_i64(EncodingByteReader *reader, int64_t *value) {
    if (!value || !encoding_reader_can_read(reader, sizeof(int64_t))) {
        return false;
    }

    *value = load_i64_le(reader->src);

    reader->src += sizeof(int64_t);
    reader->remaining -= sizeof(int64_t);
    return true;
}

// Float-point reading
bool encoding_reader_read_float(EncodingByteReader *reader, float *value) {
    if (!value || !encoding_reader_can_read(reader, sizeof(uint32_t))) {
        return false;
    }

    *value = load_float_le(reader->src);

    reader->src += sizeof(uint32_t);
    reader->remaining -= sizeof(uint32_t);
    return true;
}

bool encoding_reader_read_double(EncodingByteReader *reader, double *value) {
    if (!value || !encoding_reader_can_read(reader, sizeof(uint64_t))) {
        return false;
    }

    *value = load_double_le(reader->src);

    reader->src += sizeof(uint64_t);
    reader->remaining -= sizeof(uint64_t);
    return true;
}
