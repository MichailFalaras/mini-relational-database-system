#ifndef SERIALIZE_UTILS_H_
#define SERIALIZE_UTILS_H_

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "../../include/encoding.h"


#define SERIALIZED_COLUMN_METADATA_SIZE \
    (64 * sizeof(uint8_t)               \
     + sizeof(uint8_t)                  \
     + 5 * sizeof(uint32_t))

#define MIN_SERIALIZED_CONSTRAINT_SIZE \
    (64 * sizeof(uint8_t)              \
     + sizeof(uint8_t)                 \
     + sizeof(uint32_t))

#define MIN_SERIALIZED_EXPRESSION_SIZE \
    (sizeof(uint8_t))

#define MAX_DESERIALIZATION_EXPRESSION_DEPTH 128


// Reader initialization
bool encoding_reader_init(EncodingByteReader *reader, const uint8_t *src, size_t size);

// Reader validation
bool encoding_reader_can_read(const EncodingByteReader *reader, size_t num_bytes);

bool encoding_reader_can_read_array(const EncodingByteReader *reader, size_t count, size_t element_size);

// Generic reading operations
bool encoding_reader_read_bytes(EncodingByteReader *reader, void *destination, size_t num_bytes);

bool encoding_reader_skip(EncodingByteReader *reader, size_t num_bytes);

bool encoding_reader_read_fixed_string(EncodingByteReader *reader, char *destination, size_t size);

// Unsigned integer reading
bool encoding_reader_read_u8(EncodingByteReader *reader, uint8_t *value);

bool encoding_reader_read_u16(EncodingByteReader *reader, uint16_t *value);

bool encoding_reader_read_u32(EncodingByteReader *reader, uint32_t *value);

bool encoding_reader_read_u64(EncodingByteReader *reader, uint64_t *value);

// Signed integer reading
bool encoding_reader_read_i8(EncodingByteReader *reader, int8_t *value);

bool encoding_reader_read_i16(EncodingByteReader *reader, int16_t *value);

bool encoding_reader_read_i32(EncodingByteReader *reader, int32_t *value);

bool encoding_reader_read_i64(EncodingByteReader *reader, int64_t *value);

// Float-point reading
bool encoding_reader_read_float(EncodingByteReader *reader, float *value);

bool encoding_reader_read_double(EncodingByteReader *reader, double *value);


#endif