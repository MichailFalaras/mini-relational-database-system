#ifndef DATA_TYPES_H_
#define DATA_TYPES_H_

#include <stdint.h>
#include <stdbool.h>

#define DATA_TYPE_TEXT_SIZE 512
// TODO: BLOB list of pages in disk, probably something similar for jsonb

/* Codebase-wide value_* return status.
 *
 * NOTE: This is what other value_* interface is going to use for operations
 * like addition, multiplication, etc. */
typedef enum value_status {
    VALUE_STATUS_SUCCESS,
    VALUE_STATUS_UNKNOWN,
    VALUE_STATUS_INVALID_ARGUMENTS,
    VALUE_STATUS_TYPE_ERROR,
    VALUE_STATUS_ERROR
} ValueStatus;

/* All possible data types used in this database. */
typedef enum data_types {
    INTEGER = 0,
    UNSIGNED_INTEGER = 1,
    NUMERIC = 2,
    FLOAT = 3,
    DOUBLE = 4,
    CHAR = 5,
    VARCHAR = 6,
    TEXT = 7,
    DATE = 8,
    TIMESTAMP = 9,
    BLOB = 10,
    BOOL = 11,
    JSONB = 12
} DataType;


// Data type arguments for CHAR(length), VARCHAR(length), NUMERIC(precision, scale)
typedef struct data_type_args {
    uint32_t length;
    uint32_t precision;
    uint32_t scale;
} DataTypeArgs;

/* NUMERIC/DECIMAL Data Type. */
typedef struct numeric {
    int64_t val;
    uint32_t scale; // 10^(-scale)
} numeric_t;

/* CHAR(n) */
typedef struct char_n {
    uint32_t n;
    char *string;
} char_n_t;

/* VARCHAR(n) */
typedef struct varchar_n {
    uint32_t max_n;
    char *string;
} varchar_n_t;

/* DATE, only used for results display */
typedef struct date {
    uint32_t year;
    uint8_t month;
    uint8_t day;
} date_t;

/* TIMESTAMP, only used for results display */
typedef struct timestamp {
    uint32_t year;
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
} timestamp_t;

/* BLOB/JSONB - NOT IN USE */
typedef struct blob {
    uint32_t size;
    uint8_t *buffer;
} blob_t, jsonb_t;

/* Value and corresponding data type both in this struct. */
typedef struct value {
    DataType type;
    bool null_val;
    union {
        int32_t int32_val;
        uint32_t uint32_val;
        numeric_t numeric_val;
        float float_val;
        double double_val;
        char_n_t char_val;
        varchar_n_t varchar_val;
        char *text_val;
        uint64_t date_val;  // seconds from Unix epoch
        uint64_t timestamp_val; // seconds from Unix epoch
        blob_t blob_val;
        bool bool_val;
        jsonb_t jsonb_val;
    } value;
} Value;

/* Allocate a Value struct */
Value *value_alloc(DataType type);

/* Create a Value struct */
Value *value_create(DataType type, const void *value);

/* Create Value struct of type with NULL value. */
Value *value_create_null(DataType type);

/* Copy One Value struct to another Value struct */
Value *value_copy(const Value *value);

/* Assign the contents of one Value struct to another */
bool value_assign(Value *dest, const Value *src);

/* Compare two Value structs */
ValueStatus value_compare(const Value *left, const Value *right, int *result);

/* Check if 2 Data Types are compatible */
bool value_types_compatible(DataType left, DataType right);

/* Converts a Value struct to another data type, if compatible */
bool value_convert_data_type(DataType target, Value *value);

/* Check if a Value can be assigned to a target Data Type */
bool value_can_assign(DataType target, const Value *value);

/* Check whether a source DataType supports assignment to a target DataType. */
bool value_types_assignable(DataType target, DataType source);


/* Deallocate Value struct */
void value_free(Value *value);

#endif