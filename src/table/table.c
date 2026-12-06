#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../../include/table.h"
#include "./table_utils.h"
#include "../../include/schema.h"
#include "../schema/schema_utils.h"
#include "../../include/constraints.h"
#include "../constraints/constraints_utils.h"
#include "../../include/index.h"
#include "../index/index_utils.h"
#include "../../include/pager.h"
#include "../../include/row.h"
#include "../../include/expressions.h"
#include "../../include/page.h"
#include "../../include/catalog.h"
#include "../../include/database.h"


/* Creation of logical Table struct */
Table *table_metadata_create(const char *table_name, const Schema *schema) {
    // Input validation
    if (!table_name || table_name[0] == '\0') {
        printf("table_metadata_create: Invalid input table name.\n");
        return NULL;
    }

    if (!schema) {
        printf("table_metadata_create: Input schema is NULL.\n");
        return NULL;
    }

    if (schema->num_columns > 0 && !schema->columns) {
        printf("table_metadata_create: Schema column array is NULL.\n");
        return NULL;
    }

    if (schema->num_constraints > 0 && !schema->constraints) {
        printf("table_metadata_create: Schema constraints array is NULL.\n");
        return NULL;
    }

    // Table creation
    Table *new_table = (Table *) calloc(1, sizeof(Table));
    if (!new_table) {
        printf("table_metadata_create: New table could not be allocated.\n");
        return NULL;
    }

    new_table->secondary_indexes = (Index **) calloc(MAX_INDEXES, sizeof(Index *));
    if (!new_table->secondary_indexes) {
        printf("table_metadata_create: Secondary indexes pointer array could not be allocated\n");
        table_free(new_table);
        return NULL;
    }

    // Table fields assignment
    if (strlen(table_name) >= sizeof(new_table->name)) {
        printf("table_metadata_create: Input table name exceeds length limit.\n");
        table_free(new_table);
        return NULL;
    }

    strcpy(new_table->name, table_name);

    new_table->table_schema = schema_copy(schema);
    if (!new_table->table_schema) {
        printf("table_metadata_create: Schema could not be copied.\n");
        table_free(new_table);
        return NULL;
    }
    
    // Already assigned by calloc(), but displayed for display of logical initialization
    new_table->primary_index = NULL;

    for (uint32_t i = 0; i < MAX_INDEXES; i++) {
        new_table->secondary_indexes[i] = NULL;
    }

    new_table->is_materialized = false;
    new_table->is_deleted = false;
    new_table->row_count = 0;
    new_table->total_secondary_indexes = 0;


    // Create indexes that correspond to the PRIMARY KEY and any UNIQUE constraints
    for (uint32_t i = 0; i < new_table->table_schema->num_constraints; i++) {
        
        const Constraint *constraint = new_table->table_schema->constraints[i];
        if (!constraint) {
            printf("table_metadata_create: Schema contains NULL constraint.\n");
            table_free(new_table);
            return NULL;
        }

        switch (constraint->type) {
            case PRIMARY_KEY: {
                if (new_table->primary_index) {
                    printf("table_metadata_create: Schema contains multiple primary key constraints.\n");
                    table_free(new_table);
                    return NULL;
                }

                const PrimaryKeyConstraint *primary_key = &constraint->constraint_data.primary_key;

                // Primary Index key 
                IndexKey *key = index_key_create(primary_key->primary_key_columns, primary_key->amount_columns);
                if (!key) {
                    printf("table_metadata_create: Primary Index key could not be created.\n");
                    table_free(new_table);
                    return NULL;
                }

                // Primary Index at a placeholder page for now
                new_table->primary_index = index_metadata_create(
                    constraint->constraint_name,
                    PRIMARY_INDEX,
                    key,
                    INVALID_ROOT_PAGE,
                    true
                );

                // Index key is deep-copied. Free the old copy 
                index_key_free(key);

                if (!new_table->primary_index) {
                    printf("table_metadata_create: Primary index metadata could not be created.\n");
                    table_free(new_table);
                    return NULL;
                }

                break;
            }

            case UNIQUE: {
                // Checking if we're exceeding the maximum number of allowed secondary indexes
                if (new_table->total_secondary_indexes >= MAX_INDEXES) {
                    printf("table_metadata_create: Maximum number of secondary indexes exceeded.\n");
                    table_free(new_table);
                    return NULL;
                }

                const UniqueConstraint *unique = &constraint->constraint_data.unique_cols;

                // Unique Secondary Index key
                IndexKey *key = index_key_create(unique->column_refs, unique->amount_columns);
                if (!key) {
                    printf("table_metadata_create: Unique Index key could not be created.\n");
                    table_free(new_table);
                    return NULL;
                }

                // Unique Secondary Index at a placeholder page for now
                Index *unique_index = index_metadata_create(
                    constraint->constraint_name,
                    SECONDARY_INDEX,
                    key,
                    INVALID_ROOT_PAGE,
                    true
                );

                // Index key is deep-copied. Free the old copy 
                index_key_free(key);

                if (!unique_index) {
                    printf("table_metadata_create: Unique index metadata could not be created.\n");
                    table_free(new_table);
                    return NULL;
                }

                new_table->secondary_indexes[new_table->total_secondary_indexes] = unique_index;
                new_table->total_secondary_indexes++;
                
                break;
            }

            // These constraints don't correspond to a secondary index
            case FOREIGN_KEY:
            case CHECK:
            case NOT_NULL:
            case DEFAULT:
                break;

            default:
                printf("table_metadata_create: Invalid constraint type.\n");
                table_free(new_table);
                return NULL;
        }
    }


    return new_table;
}


/* Deallocation of logical Table struct */
void table_free(Table *table) {
    if (!table) {
        printf("table_free: Table struct is NULL.\n");
        return;
    }

    // Free primary key index
    if (table->primary_index) {
        index_free(table->primary_index);
        table->primary_index = NULL;
    }

    // Free any secondary indexes
    if (table->secondary_indexes) {

        for (uint32_t i = 0; i < MAX_INDEXES; i++) {
            if (table->secondary_indexes[i]) {
                index_free(table->secondary_indexes[i]);
                table->secondary_indexes[i] = NULL;
            }
        }
        
        free(table->secondary_indexes);
        table->secondary_indexes = NULL;
    }

    // Free schema
    if (table->table_schema) {
        schema_free(table->table_schema);
        table->table_schema = NULL;
    }

    free(table);
}


/* Check if a table has a particular column */
bool table_has_column(const Table *table, const char *col_name) {
    if (!table || !table->table_schema) {
        printf("table_has_column: Invalid input table.\n");
        return false;
    }

    if (!col_name || col_name[0] == '\0') {
        printf("table_has_column: Invalid input column name.\n");
        return false;
    }

    // As long as there's a valid index for the searched column, the column exists
    if (schema_find_column_index(table->table_schema, col_name) >= 0) {
        return true;
    }

    return false;
}


/* Returns a pointer to a table's column */
Column *table_find_column(const Table *table, const char *col_name) {
    if (!table || !table->table_schema) {
        printf("table_find_column: Invalid input table.\n");
        return NULL;
    }

    if (!col_name || col_name[0] == '\0') {
        printf("table_find_column: Invalid input column name.\n");
        return NULL;
    }

    return schema_find_column(table->table_schema, col_name);
}


/* Returns a pointer to a table's index */
Index *table_find_index(const Table *table, const char *index_name) {
    if (!table) {
        printf("table_find_index: Input table is NULL.\n");
        return NULL;
    }

    if (!index_name || index_name[0] == '\0') {
        printf("table_find_index: Invalid input index name.\n");
        return NULL;
    }

    // Checking for a primary index match
    if(table->primary_index && strcasecmp(table->primary_index->name, index_name) == 0) {
        return table->primary_index;
    }

    if (table->total_secondary_indexes > 0 && !table->secondary_indexes) {
        printf("table_find_index: Invalid secondary indexes array.\n");
        return NULL;
    }

    // And then for any secondary index match
    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        if (!table->secondary_indexes[i]) {
            printf("table_find_index: Table has NULL secondary index.\n");
            return NULL;
        }

        if (strcasecmp(table->secondary_indexes[i]->name, index_name) == 0) {
            return table->secondary_indexes[i];
        }
    }

    return NULL;
}


/* Rename Table */
bool table_alter_rename(Table *table, const char *new_name) {
    if (!table) {
        printf("table_alter_rename: Input table is NULL.\n");
        return false;
    }

    if (!new_name || new_name[0] == '\0') {
        printf("table_alter_rename: Invalid input name.\n");
        return false;
    }

    if (strlen(new_name) >= sizeof(table->name)) {
        printf("table_alter_rename: New name exceeds table name length limit.\n");
        return false;
    }

    strcpy(table->name, new_name);
    return true;
}


/* Add Column to the Table */
bool table_alter_add_col(Table *table, Column *new_col) {
    if (!table || !table->table_schema) {
        printf("table_alter_add_col: Invalid input Table.\n");
        return false;
    }

    if (!new_col) {
        printf("table_alter_add_col: Input Column is NULL.\n");
        return false;
    }

    if (!schema_add_column(table->table_schema, new_col)) {
        printf("table_alter_add_col: Input Column could not be added to the table.\n");
        return false;
    }

    return true;
}


/* Drop Column from the Table */
bool table_alter_drop_col(Table *table, Database *db, const char *col_name) {
    // Validating input data
    if (!table || !table->table_schema) {
        printf("table_alter_drop_col: Invalid input Table.\n");
        return false;
    }

    if (!db) {
        printf("table_alter_drop_col: Input database is NULL.\n");
        return false;
    }

    if (!col_name || col_name[0] == '\0') {
        printf("table_alter_drop_col: Invalid input Column name.\n");
        return false;
    }

    // Checking if the column exists in the table
    int32_t col_pos = schema_find_column_index(table->table_schema, col_name);
    if (col_pos < 0) {
        printf("table_alter_drop_col: Input Column doesn't exist on the table.\n");
        return false;
    }

    // Checking if the column belongs in the primary index, in order to reject the drop operation
    if (table->primary_index && index_key_has_column(table->primary_index, (uint32_t) col_pos)) {
        printf("table_alter_drop_col: Column belongs to the primary index.\n");
        return false;
    }

    if (table->total_secondary_indexes > 0 && !table->secondary_indexes) {
        printf("table_alter_drop_col: Secondary-index array is NULL.\n");
        return false;
    }

    // Also checking if the column belongs in a secondary index, in order to reject the drop operation
    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        if (!table->secondary_indexes[i]) {
            printf("table_alter_drop_col: Table has invalid secondary index.\n");
            return false;
        }

        if (index_key_has_column(table->secondary_indexes[i], (uint32_t) col_pos)) {
            printf("table_alter_drop_col: Column belongs to secondary index.\n");
            return false;
        }
    }

    // Only if the secondary indexes are dropped, does the schema get updated
    if (!schema_drop_column(table->table_schema, db, col_name)) {
        printf("table_alter_add_col: Input Column could not be removed from the table.\n");
        return false;
    }

    // Decrement the indexes of subsequent columns that are present in any remaining index
    if (table->primary_index &&
        !index_key_shift_after_column_drop(table->primary_index, (uint32_t) col_pos)) {
        
        printf("table_alter_drop_col: Primary index metadata could not be shifted.\n");
        return false;
    }

    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        if (table->secondary_indexes[i] &&
            !index_key_shift_after_column_drop(table->secondary_indexes[i], (uint32_t) col_pos)) { 

            printf("table_alter_drop_col: Secondary index metadata could not be shifted.\n");
            return false;
        }

    }

    return true;
}


/* Rename column in a Table */
bool table_alter_rename_col(Table *table, const char *old_col_name, const char *new_col_name) {
    // Vaidating inputs
    if (!table || !table->table_schema) {
        printf("table_alter_rename_col: Invalid input table.\n");
        return false;
    }

    if (!old_col_name || old_col_name[0] == '\0') {
        printf("table_alter_rename_col: Invalid current column name.\n");
        return false;
    }

    if (!new_col_name || new_col_name[0] == '\0') {
        printf("table_alter_rename_col: Invalid new column name.\n");
        return false;
    }

    if (strlen(new_col_name) >= sizeof(((Column *) 0)->name)) {
        printf("table_alter_rename_col: New column name exceeds length limit.\n");
        return false;
    }

    if (!schema_rename_column(table->table_schema, old_col_name, new_col_name)) {
        printf("table_alter_rename_col: Column could not be renamed.\n");
        return false;
    }

    return true;
}


/* Modify column in a Table */
bool table_alter_modify_col(Table *table, const Database *db, const char *old_col_name, const Column *new_column_def) {
    // Vaidating inputs
    if (!table || !table->table_schema) {
        printf("table_alter_modify_col: Invalid input table.\n");
        return false;
    }

    if (!db) {
        printf("table_alter_modify_col: Input database is NULL.\n");
        return false;
    }

    if (!old_col_name || old_col_name[0] == '\0') {
        printf("table_alter_modify_col: Invalid current column name.\n");
        return false;
    }

    if (!new_column_def) {
        printf("table_alter_modify_col: New Column is NULL.\n");
        return false;
    }

    if (!schema_modify_column(table->table_schema, db, old_col_name, new_column_def)) {
        printf("table_alter_modify_col: Target column could not be modified.\n");
        return false;
    }

    return true;
}

/* Create Index for a Table */
bool table_create_index(Table *table, const char *index_name, IndexType type, const IndexKey *key, 
    Pager *pager, bool is_unique) {
    // Validate inputs
    if (!table || !table->table_schema) {
        printf("table_create_index: Input table is NULL.\n");
        return false;
    }

    if (!table->secondary_indexes) {
        printf("table_create_index: Secondary index array is NULL.\n");
        return false;
    }

    if (!index_name || index_name[0] == '\0') {
        printf("table_create_index: Invalid input index name.\n");
        return false;
    }

    if (type != PRIMARY_INDEX && type != SECONDARY_INDEX) {
        printf("table_create_index: Invalid index type.\n");
        return false;
    }

    if (!key || !key->column_index_array || key->num_columns == 0) {
        printf("table_create_index: Invalid input index key.\n");
        return false;
    }

    if (!pager || !pager->num_pages) {
        printf("table_create_index: Invalid or uninitialized Pager.\n");
        return false;
    }

    // Validate that the key contains valid and unique table column positions
    for (uint32_t i = 0; i < key->num_columns; i++) {
        uint32_t column_position = key->column_index_array[i];

        if (column_position >= table->table_schema->num_columns) {
            printf("table_create_index: Indexed column position %u is invalid.\n", column_position);
            return false;
        }

        for (uint32_t j = i+1; j < key->num_columns; j++) {
            if (column_position == key->column_index_array[j]) {
                printf("table_create_index: Index key contains duplicate columns.\n");
                return false;
            }
        }
    }

    if (table_find_index(table, index_name)) {
        printf("table_create_index: Index name already exists.\n");
        return false;
    }

    // Checking if the table already has a primary key
    if (type == PRIMARY_INDEX && table->primary_index) {
        printf("table_create_index: Table already has PRIMARY KEY index.\n");
        return false;
    }

    if (type == PRIMARY_INDEX && !is_unique) {
        printf("table_create_index: Primary index must be unique.\n");
        return false;
    }

    // Checking if the table is at full capacity of secondary indexes
    if (type == SECONDARY_INDEX && table->total_secondary_indexes >= MAX_INDEXES) {
        printf("table_create_index: Full capacity of secondary Indexes.\n");
        return false;
    }

    // Checking if any Secondary index matches the current index key
    if (type == SECONDARY_INDEX) {
        for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
            Index *curr_index = table->secondary_indexes[i];
            if (!curr_index) {
                printf("table_create_index: Secondary index at position %u is NULL.\n", i);
                return false;
            }
            
            // Check if Secondary index key matches the new index key (duplicate)
            if (index_key_matches_key(curr_index, key->column_index_array, key->num_columns)) {
                printf("table_create_index: Secondaty index %u has key that matches the new index key.\n", i);
                return false;
            }
        }
    }


    Index *index = index_create(index_name, type, key, pager, is_unique);
    if (!index) {
        printf("table_create_index: The table's index could not be created.\n");
        return false;
    }

    // Attach PRIMARY/SECONDARY index to Table after successful index creation
    if (type == PRIMARY_INDEX) {
        table->primary_index = index;
    }

    if (type == SECONDARY_INDEX) {
        table->secondary_indexes[table->total_secondary_indexes] = index;
        table->total_secondary_indexes++;
    }

    return true;
}

/* Append already initialized Index to Table's Index ptrs. */
bool table_append_index(Table *table, Index *index) {
    if (!table || 
        !table->table_schema ||
        !table->secondary_indexes || 
        table->is_deleted ||
        !table->is_materialized) {
        return false;
    }

    if (!index || !index->key ||
        !index->key->column_index_array ||
        !index->key->num_columns) {
        return false;
    }

    // Check if Index already exists
    if (table_find_index(table, index->name)) {
        return false;
    }

    switch (index->type) {
        case PRIMARY_INDEX:
            // If primary Index already exists or
            // Index is primary and it isn't unque
            if (table->primary_index || !index->is_unique) {
                return false;
            }

            table->primary_index = index;
            break;
        case SECONDARY_INDEX:
            // Check if there's space to store another secondary Index
            if (table->total_secondary_indexes >= MAX_INDEXES) {
                return false;
            }

            table->secondary_indexes[table->total_secondary_indexes] = index;
            table->total_secondary_indexes++;
            break;
        default:
            fprintf(stderr, "reconstruct_system_catalog: Index Type does not match.\n");
            return false;
    }

    return true;
}

/*
 * Drop one physical index from a table.
 *
 * Failure behavior:
 *
 * Validation or traversal failure causes no table metadata changes.
 *
 * If index_drop() fails after page release begins, rollback is
 * unavailable. The index pointer remains attached to the table, but
 * the physical index may be partially released and must not be used
 * until repaired or rebuilt.
 *
 * The table pointer is removed only after index_drop() succeeds.
 */
bool table_drop_index(Table *table, const char *index_name, Pager *pager) {
    // Validate inputs
    if (!table || !table->table_schema) {
        printf("table_drop_index: Input table is NULL.\n");
        return false;
    }

    if (!table->secondary_indexes) {
        printf("table_drop_index: Secondary index array is NULL.\n");
        return false;
    }

    if (!index_name || index_name[0] == '\0') {
        printf("table_drop_index: Invalid input index name.\n");
        return false;
    }

    if (!pager || !pager->num_pages) {
        printf("table_drop_index: Invalid or uninitialized Pager.\n");
        return false;
    }

    // Find target index to be dropped
    Index *index = table_find_index(table, index_name);
    if (!index) {
        printf("table_drop_index: Target index doesn't exist.\n");
        return false;
    }

    // Handle a PRIMARY INDEX
    if (index == table->primary_index) {
        if(!index_drop(index, pager)) {
            printf("table_drop_index: Primary index could not be dropped.\n");
            return false;
        }
        
        table->primary_index = NULL;
        return true;
    } 

    // Handle a SECONDARY INDEX

    // Firstly, find the index pointer's position in the secondary index array
    uint32_t target_index_position = MAX_INDEXES;

    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        if (table->secondary_indexes[i] == index) {
            target_index_position = i;
            break;
        }
    }

    if (target_index_position == MAX_INDEXES) {
        printf("table_drop_index: Target Index is not attached to the table.\n");
        return false;
    }

    if(!index_drop(index, pager)) {
        printf("table_drop_index: Secondary index could not be dropped.\n");
        return false;
    }

    // Shift secondary index pointers to cover the freed up index pointer
    for (uint32_t i = target_index_position; i + 1 < table->total_secondary_indexes; i++) {
        table->secondary_indexes[i] = table->secondary_indexes[i+1];
    }    

    table->secondary_indexes[table->total_secondary_indexes - 1] = NULL;
    table->total_secondary_indexes--;

    return true;
}


/*
 * Truncate all physical indexes of a table.
 *
 * Failure behavior:
 *
 * Validation failure causes no modifications.
 *
 * Indexes are truncated sequentially. If one truncation fails after
 * earlier indexes have succeeded, rollback is unavailable and the table
 * may contain indexes in different states. row_count is left unchanged.
 *
 * Therefore, a false result after truncation has begun means the table
 * must not be used until its indexes are repaired or rebuilt.
 *
 * row_count is reset to zero only after every index truncation succeeds.
 */
bool table_truncate(Table *table, Pager *pager) {
    // Validate inputs
    if (!table || !table->table_schema ||
        (table->table_schema->num_columns > 0 && !table->table_schema->columns)) {
        printf("table_truncate: Input Table is NULL.\n");
        return false;
    }

    for (uint32_t i = 0; i < table->table_schema->num_columns; i++) {
        if (!table->table_schema->columns[i]) {
            printf("table_truncate: Invalid schema column.\n");
            return false;
        }
    }

    if (!table->secondary_indexes) {
        printf("table_truncate: Secondary Index array is NULL.\n");
        return false;
    }

    if (table->total_secondary_indexes > MAX_INDEXES) {
        printf("table_truncate: Invalid secondary-index count.\n");
        return false;
    }

    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        if (!table->secondary_indexes[i]) {
            printf("table_truncate: Secondary Index at position %u is NULL.\n", i);
            return false;
        }
    }

    if (!pager || !pager->num_pages) {
        printf("table_truncate: Invalid or uninitialized Pager.\n");
        return false;
    }

    // Truncate PRIMARY INDEX
    if (table->primary_index) {
        if (!index_truncate(table->primary_index, pager)) {
            printf("table_truncate: Primary Index could not be truncated.\n");
            return false;
        }
    }

    // Truncate all SECONDARY INDEXES
    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        if (!index_truncate(table->secondary_indexes[i], pager)) {
            printf("table_truncate: Secondary index at position %u could not be "
                    "truncated; earlier indexes may already be empty and rollback "
                    "is unavailable.\n", i);
            return false;
        }
    }

    // Reset all column null/non-null counts 
    for (uint32_t i = 0; i < table->table_schema->num_columns; i++) {
        Column *column = table->table_schema->columns[i];

        column->null_rows = 0;
        column->non_null_rows = 0;
    }

    table->row_count = 0;
    return true;
}


/* Create Table */
Table *table_create(const char *table_name, const Schema *schema, Pager *pager) {
    // Validate inputs
    if (!table_name || table_name[0] == '\0') {
        printf("table_create: Invalid input name.\n");
        return NULL;
    }

    if (!schema) {
        printf("table_create: Input schema is NULL.\n");
        return NULL;
    }

    if (!pager || !pager->num_pages) {
        printf("table_create: Invalid or uninitialized Pager.\n");
        return NULL;
    }

    // Create table logical metadata
    Table *table = table_metadata_create(table_name, schema);
    if (!table) {
        printf("table_create: Logical table metadata could not be created.\n");
        return NULL;
    }

    // Create physical table
    if (!table_materialize(table, pager)) {
        printf("table_create: Physical table materialization failed.\n");
        table_free(table);
        return NULL;
    }
    
    return table;
}


/*
 * Physically materialize all predefined indexes of a logical table.
 *
 * Failure behavior:
 *
 * Validation failure causes no modifications.
 *
 * Physical indexes are first created as temporary Index objects.
 * Root page numbers are copied into the table's existing logical
 * index metadata only after every required creation succeeds.
 *
 * If creation fails, previously created temporary indexes are dropped
 * as best-effort rollback. If rollback itself fails, pages may remain
 * allocated and database recovery may be required.
 */
bool table_materialize(Table *table, Pager *pager) {
    // Validate inputs
    if (!table || !table->table_schema || !table->secondary_indexes) {
        printf("table_materialize: Invalid input Table.\n");
        return false;
    }

    if (table->total_secondary_indexes > MAX_INDEXES) {
        printf("table_materialize: Secondary Index count exceeds limit.\n");
        return false;
    }

    if (!pager || !pager->num_pages) {
        printf("table_materialize: Invalid or uninitialized Pager.\n");
        return false;
    }

    // Checking if table is already materialized
    if (table->is_materialized) {
        printf("table_materialize: Table is already materialized.\n");
        return false;
    }

    // Veryfying Primary Index metadata
    if (table->primary_index && 
        !table_validate_logical_index(table, table->primary_index, PRIMARY_INDEX)) {
        printf("table_materialize: Invalid Primary Index metadata.\n");
        return false;
    }

    // Verifying all existing secondary indexes
    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
       
        if (!table_validate_logical_index(table, table->secondary_indexes[i], SECONDARY_INDEX)) {
            printf("table_materialize: Invalid Secondary Index metadata at position %u.\n", i);
            return false;
        }
    }
    
    // Verifying that the secondary index pointer array is compact,
    // meaning it doesn't have any indexes outside of the recorded occupied range in the array
    for (uint32_t i = table->total_secondary_indexes; i < MAX_INDEXES; i++) {
        
        if (table->secondary_indexes[i]) {
            printf("table_materialize: Unexpected secondary index outside the occupied range.\n");
            return false;
        }
    }


    Index *created_primary_index = NULL;
    Index *created_secondary_indexes[MAX_INDEXES] = {0};

    // Attempting to create the physical Primary Index
    if (table->primary_index) {
        created_primary_index = index_create(
            table->primary_index->name, 
            table->primary_index->type, 
            table->primary_index->key, 
            pager,
            table->primary_index->is_unique
        );

        if (!created_primary_index) {
            printf("table_materialize: Physical Primary Index could not be created.\n");
            goto rollback;
        }
    }

    // Attempting to create any physical Secondary Indexes
    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        Index *index_metadata = table->secondary_indexes[i];

        created_secondary_indexes[i] = index_create(
            index_metadata->name,
            index_metadata->type,
            index_metadata->key,
            pager,
            index_metadata->is_unique
        );

        if (!created_secondary_indexes[i]) {
            printf("table_materialize: Physical Secondary Index at position %u could not be created.\n", i);
            goto rollback;
        }
    }

    // Assign physical root page numbers once all indexes have been successfully created
    if (table->primary_index) {
        table->primary_index->root_page_num = created_primary_index->root_page_num;
    }

    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        table->secondary_indexes[i]->root_page_num = created_secondary_indexes[i]->root_page_num;
    }

    // Deallocating temporary metadata, 
    // as index_create() deep copies metadata, and returns duplicates of metadata structures 
    if (created_primary_index) {
        index_free(created_primary_index);
        created_primary_index = NULL;
    }

    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        index_free(created_secondary_indexes[i]);
        created_secondary_indexes[i] = NULL;
    }

    table->is_materialized = true;
    return true;

rollback:
    bool rollback_failed = false;

    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        if (!created_secondary_indexes[i]) {
            continue;
        }

        if (!index_drop(created_secondary_indexes[i], pager)) {
            printf("table_materialize: Rollback failed for secondary index at position %u; its metadata is retained for recovery.\n", i);

            rollback_failed = true;
            continue;
        }

        created_secondary_indexes[i] = NULL;
    }

    if (created_primary_index) {
        if (!index_drop(created_primary_index, pager)) {
            printf("table_materialize: Rollback failed for the primary index. its metadata is retained for recovery.\n");

            rollback_failed = true;
        } else {
            created_primary_index = NULL;
        }
    }

    table->is_materialized = false;

    if (rollback_failed) {
        printf("table_materialize: Rollback was incomplete. Database recovery is required.\n");
    }

    return false;
}


/*
 * Drop a table and all physical storage owned by its indexes.
 *
 * Failure behavior:
 *
 * Validation failure causes no modifications.
 *
 * Secondary indexes are dropped from the end of the occupied array.
 * Successfully dropped index pointers are immediately cleared, preventing
 * dangling pointers and double-free.
 *
 * If an index drop fails, the operation stops. Earlier successful drops
 * cannot be rolled back. The table remains allocated and may be partially
 * dropped. Its schema is preserved so recovery or another deletion attempt
 * remains possible.
 *
 * Table metadata is freed only after all index drops succeed.
 */
bool table_drop(Table *table, Pager *pager) {
    // Validate inputs
    if (!table || !table->table_schema) {
        printf("table_drop: Invalid input Table.\n");
        return false;
    }

    if (!table->secondary_indexes) {
        printf("table_drop: Secondary-index array is NULL.\n");
        return false;
    }

    if (table->total_secondary_indexes > MAX_INDEXES) {
        printf("table_drop: Invalid secondary-index count.\n");
        return false;
    }
    
    if (!table->is_materialized) {
        printf("table_drop: Table is not physically materialized.\n");
        return false;
    }

    if (!pager || !pager->num_pages) {
        printf("table_drop: Invalid or uninitialized Pager.\n");
        return false;
    }

    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        if (!table->secondary_indexes[i]) {
            printf("table_drop: Secondary Index at position %u is NULL.\n", (unsigned) i);
            return false;
        }
    }

    // Attempting to release the secondary indexes in reverse order in the pointer array
    // to keep the array compact at any time
    while (table->total_secondary_indexes > 0) {
        uint32_t index_position = table->total_secondary_indexes - 1;

        if (!index_drop(table->secondary_indexes[index_position], pager)) {
            printf("table_drop: Secondary Index at position %u could not be dropped. \
                    The table may be partially deleted and recovery may be required.\n", index_position);

            return false;
        }

        table->secondary_indexes[index_position] = NULL;
        table->total_secondary_indexes--;
    }
    
    // Attempting to release the primary index after
    if (table->primary_index) {
        if (!index_drop(table->primary_index, pager)) {
            printf("table_drop: Primary Index could not be freed.\
                    Secondary Indexes have already been removed and rollback is currently unavailable.\n");

            return false;
        }

        table->primary_index = NULL;
    }

    // If all index deletions were successful, only then do we free the table metadata structures
    table_free(table);

    return true;
}


// Exact key search
TableLookupStatus table_find_exact(const Table *table, Pager *pager, Value **key_values,
    const uint32_t *column_ids, uint32_t num_columns, TableRowResult *result) {

    // Validate inputs
    if (!table || 
        !table->table_schema ||
        !table->secondary_indexes || 
        table->is_deleted || 
        !table->is_materialized) {
        printf("table_find_exact: Invalid input Table.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (table->total_secondary_indexes > MAX_INDEXES) {
        printf("table_find_exact: Invalid secondary-index count.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (!pager || !pager->num_pages) {
        printf("table_find_exact: Invalid input Pager.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }
    
    if (!key_values || !column_ids || num_columns == 0) {
        printf("table_find_exact: Invalid search key inputs.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (!result || result->rows || result->count != 0 || result->capacity != 0) {
        printf("table_find_exact: Invalid results structure.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    Index *target_index = NULL;

    // Find the target index that's going to be used by the exact search.
    // Firstly, check if the search key matches the primary key
    if (table->primary_index) {
        Index *primary_index = table->primary_index;

        if (!primary_index->key ||
            !primary_index->key->column_index_array ||
            primary_index->key->num_columns == 0) {

            printf("table_find_exact: Invalid primary index.\n");
            return TABLE_LOOKUP_INVALID_ARGUMENTS;
        }


        if (index_key_matches_key(primary_index, column_ids, num_columns)) {
            target_index = primary_index;
        }
    }

    // If the primary key doesn't match, check if any secondary keys match
    if (!target_index && table->total_secondary_indexes > 0) {

        for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
            Index *current_index = table->secondary_indexes[i];

            if (!current_index ||
                !current_index->key ||
                !current_index->key->column_index_array ||
                current_index->key->num_columns == 0) {

                printf("table_find_exact: Invalid secondary index at position %u.\n", i);
                return TABLE_LOOKUP_INVALID_ARGUMENTS;
            }

            if (index_key_matches_key(current_index, column_ids, num_columns)) {
                target_index = current_index;
                break;
            }
        }
    }

    if (!target_index) {
        printf("table_find_exact: No usable indexes were found for the input search key.\n");
        return TABLE_LOOKUP_NO_USABLE_INDEX;
    }
    
    IndexRangeResult lookup_result = {0};

    IndexLookupStatus status = index_find_exact(
        target_index, pager, table->table_schema,
        key_values, column_ids, num_columns,
        &lookup_result
    );

    // Verifying lookup status
    switch (status) {
        case INDEX_LOOKUP_SUCCESS:
            break;

        case INDEX_LOOKUP_NOT_FOUND:
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_NOT_FOUND;
        
        case INDEX_LOOKUP_INVALID_ARGUMENTS:
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_INVALID_ARGUMENTS;
        
        case INDEX_LOOKUP_ERROR:
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_ERROR;
        
        default: 
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_ERROR;
    }

    if (lookup_result.count == 0) {
        index_range_result_free(&lookup_result);
        return TABLE_LOOKUP_NOT_FOUND;
    }

    // Initializing TableRowResult structure
    if (!table_row_result_init(result)) {
        index_range_result_free(&lookup_result);
        return TABLE_LOOKUP_ERROR;
    }

    // Transfer result rows to TableRowResult, excluding deleted rows
    for (uint32_t i = 0; i < lookup_result.count; i++) {
        Row *current_row = lookup_result.entries[i].row;
        
        if (!current_row) {
            printf("table_find_exact: Current row is NULL.\n");

            index_range_result_free(&lookup_result);
            table_row_result_free(result);
            return TABLE_LOOKUP_ERROR;
        }
        
        // Skip deleted row
        if (current_row->is_deleted) {
            continue;
        }
        
        // Append current row to the results structure
        if (!table_row_result_append(result, current_row)) {
            printf("table_find_exact: Row couldn't be appended to TableRowResult structure.\n");

            index_range_result_free(&lookup_result);
            table_row_result_free(result);
            return TABLE_LOOKUP_ERROR;
        }

        // Ownership moved to TableRowResult
        lookup_result.entries[i].row = NULL;
    }

    index_range_result_free(&lookup_result);

    // Case where all the matching results rows are tombstoned
    if (result->count == 0) {
        table_row_result_free(result);
        return TABLE_LOOKUP_NOT_FOUND;
    }

    return TABLE_LOOKUP_SUCCESS;
}


// Prefix key search
TableLookupStatus table_find_prefix(const Table *table, Pager *pager, Value **key_values,
    const uint32_t *column_ids, uint32_t num_columns, TableRowResult *result) {

    // Validate inputs
    if (!table || 
        !table->table_schema ||
        !table->secondary_indexes || 
        table->is_deleted || 
        !table->is_materialized) {
        printf("table_find_prefix: Invalid input Table.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (table->total_secondary_indexes > MAX_INDEXES) {
        printf("table_find_prefix: Invalid secondary-index count.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (!pager || !pager->num_pages) {
        printf("table_find_prefix: Invalid input Pager.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }
    
    if (!key_values || !column_ids || num_columns == 0) {
        printf("table_find_prefix: Invalid search key inputs.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (!result || result->rows || result->count != 0 || result->capacity != 0) {
        printf("table_find_prefix: Invalid results structure.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    Index *target_index = NULL;

    // Find the target index that's going to be used by the exact search.
    // Firstly, check if the search key matches the primary key
    if (table->primary_index) {
        Index *primary_index = table->primary_index;

        if (!primary_index->key ||
            !primary_index->key->column_index_array ||
            primary_index->key->num_columns == 0) {

            printf("table_find_prefix: Invalid primary index.\n");
            return TABLE_LOOKUP_INVALID_ARGUMENTS;
        }


        if (index_key_matches_prefix(primary_index, column_ids, num_columns)) {
            target_index = primary_index;
        }
    }

    // If the primary key doesn't match, check if any secondary keys match
    if (!target_index && table->total_secondary_indexes > 0) {

        for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
            Index *current_index = table->secondary_indexes[i];

            if (!current_index ||
                !current_index->key ||
                !current_index->key->column_index_array ||
                current_index->key->num_columns == 0) {

                printf("table_find_prefix: Invalid secondary index at position %u.\n", i);
                return TABLE_LOOKUP_INVALID_ARGUMENTS;
            }

            if (index_key_matches_prefix(current_index, column_ids, num_columns)) {
                target_index = current_index;
                break;
            }
        }
    }

    if (!target_index) {
        printf("table_find_prefix: No usable indexes were found for the input search key.\n");
        return TABLE_LOOKUP_NO_USABLE_INDEX;
    }
    
    IndexRangeResult lookup_result = {0};

    IndexLookupStatus status = index_find_prefix(
        target_index, pager, table->table_schema,
        key_values, column_ids, num_columns,
        &lookup_result
    );

    // Verifying lookup status
    switch (status) {
        case INDEX_LOOKUP_SUCCESS:
            break;

        case INDEX_LOOKUP_NOT_FOUND:
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_NOT_FOUND;
        
        case INDEX_LOOKUP_INVALID_ARGUMENTS:
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_INVALID_ARGUMENTS;
        
        case INDEX_LOOKUP_ERROR:
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_ERROR;
        
        default: 
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_ERROR;
    }

    if (lookup_result.count == 0) {
        index_range_result_free(&lookup_result);
        return TABLE_LOOKUP_NOT_FOUND;
    }

    // Initializing TableRowResult structure
    if (!table_row_result_init(result)) {
        index_range_result_free(&lookup_result);
        return TABLE_LOOKUP_ERROR;
    }

    // Transfer result rows to TableRowResult, excluding deleted rows
    for (uint32_t i = 0; i < lookup_result.count; i++) {
        Row *current_row = lookup_result.entries[i].row;
        
        if (!current_row) {
            printf("table_find_prefix: Current row is NULL.\n");

            index_range_result_free(&lookup_result);
            table_row_result_free(result);
            return TABLE_LOOKUP_ERROR;
        }
        
        // Skip deleted row
        if (current_row->is_deleted) {
            continue;
        }
        
        // Append current row to the results structure
        if (!table_row_result_append(result, current_row)) {
            printf("table_find_prefix: Row couldn't be appended to TableRowResult structure.\n");

            index_range_result_free(&lookup_result);
            table_row_result_free(result);
            return TABLE_LOOKUP_ERROR;
        }

        // Ownership moved to TableRowResult
        lookup_result.entries[i].row = NULL;
    }

    index_range_result_free(&lookup_result);

    // Case where all the matching results rows are tombstoned
    if (result->count == 0) {
        table_row_result_free(result);
        return TABLE_LOOKUP_NOT_FOUND;
    }

    return TABLE_LOOKUP_SUCCESS;   
}


// Range key search
TableLookupStatus table_find_range(const Table *table, Pager *pager, 
    Value **start_key_values, const uint32_t *start_column_ids, uint32_t start_num_columns, 
    bool include_start, Value **end_key_values, const uint32_t *end_column_ids, uint32_t end_num_columns, 
    bool include_end, TableRowResult *result) {
    
    // Validate inputs
    if (!table || 
        !table->table_schema ||
        !table->secondary_indexes || 
        table->is_deleted || 
        !table->is_materialized) {
        printf("table_find_range: Invalid input Table.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (table->total_secondary_indexes > MAX_INDEXES) {
        printf("table_find_range: Invalid secondary-index count.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (!pager || !pager->num_pages) {
        printf("table_find_range: Invalid input Pager.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }
    
    bool has_start = start_key_values != NULL || start_column_ids != NULL || start_num_columns != 0;
    bool has_end = end_key_values != NULL || end_column_ids != NULL || end_num_columns != 0;

    if (!has_start && !has_end) {
        printf("table_find_range: At least one range bound is required.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (has_start && (!start_key_values || !start_column_ids || start_num_columns == 0)) {
        printf("table_find_range: Invalid start search key inputs.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }
    
    if (has_end && (!end_key_values || !end_column_ids || end_num_columns == 0)) {
        printf("table_find_range: Invalid end search key inputs.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (has_start && has_end) {
        if (start_num_columns != end_num_columns) {
            printf("table_find_range: Start and end search keys have different number of columns.\n");
            return TABLE_LOOKUP_INVALID_ARGUMENTS;
        }

        for (uint32_t i = 0; i < start_num_columns; i++) {
            if (start_column_ids[i] != end_column_ids[i]) {
                printf("table_find_range: Start and end search keys have column mismatch.\n");
                return TABLE_LOOKUP_INVALID_ARGUMENTS;
            }
        }

    }
    if (!result || result->rows || result->count != 0 || result->capacity != 0) {
        printf("table_find_range: Invalid results structure.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    Index *target_index = NULL;
    
    // Choosing the existing bound key for comparison
    const uint32_t *search_column_ids = has_start ? start_column_ids : end_column_ids;
    uint32_t num_columns = has_start ? start_num_columns : end_num_columns;

    // Find the target index that's going to be used by the exact search.
    // Firstly, check if the search key matches the primary key
    if (table->primary_index) {
        Index *primary_index = table->primary_index;

        if (!primary_index->key ||
            !primary_index->key->column_index_array ||
            primary_index->key->num_columns == 0) {

            printf("table_find_range: Invalid primary index.\n");
            return TABLE_LOOKUP_INVALID_ARGUMENTS;
        }

        // Using prefix key check for range scan, since it also covers the exact key match
        if (index_key_matches_prefix(primary_index, search_column_ids, num_columns)) {
            target_index = primary_index;
        }
    }

    // If the primary key doesn't match, check if any secondary keys match
    if (!target_index && table->total_secondary_indexes > 0) {

        for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
            Index *current_index = table->secondary_indexes[i];

            if (!current_index ||
                !current_index->key ||
                !current_index->key->column_index_array ||
                current_index->key->num_columns == 0) {

                printf("table_find_range: Invalid secondary index at position %u.\n", i);
                return TABLE_LOOKUP_INVALID_ARGUMENTS;
            }

            // Using prefix key check for range scan, since it also covers the exact key match
            if (index_key_matches_prefix(current_index, search_column_ids, num_columns)) {
                target_index = current_index;
                break;
            }
        }
    }

    if (!target_index) {
        printf("table_find_range: No usable indexes were found for the input search key.\n");
        return TABLE_LOOKUP_NO_USABLE_INDEX;
    }
    
    IndexRangeResult lookup_result = {0};

    IndexLookupStatus status = index_find_range(
        target_index, pager, table->table_schema,
        start_key_values, start_column_ids, start_num_columns, include_start,
        end_key_values, end_column_ids, end_num_columns, include_end,
        &lookup_result
    );

    // Verifying lookup status
    switch (status) {
        case INDEX_LOOKUP_SUCCESS:
            break;

        case INDEX_LOOKUP_NOT_FOUND:
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_SUCCESS;
        
        case INDEX_LOOKUP_INVALID_ARGUMENTS:
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_INVALID_ARGUMENTS;
        
        case INDEX_LOOKUP_ERROR:
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_ERROR;
        
        default: 
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_ERROR;
    }

    // An empty range scan is considered successful
    if (lookup_result.count == 0) {
        index_range_result_free(&lookup_result);

        result->rows = NULL;
        result->count = 0;
        result->capacity = 0;

        return TABLE_LOOKUP_SUCCESS;
    }

    // Initializing TableRowResult structure
    if (!table_row_result_init(result)) {
        index_range_result_free(&lookup_result);
        return TABLE_LOOKUP_ERROR;
    }

    // Transfer result rows to TableRowResult, excluding deleted rows
    for (uint32_t i = 0; i < lookup_result.count; i++) {
        Row *current_row = lookup_result.entries[i].row;
        
        if (!current_row) {
            printf("table_find_range: Current row is NULL.\n");

            index_range_result_free(&lookup_result);
            table_row_result_free(result);
            return TABLE_LOOKUP_ERROR;
        }
        
        // Skip deleted row
        if (current_row->is_deleted) {
            continue;
        }
        
        // Append current row to the results structure
        if (!table_row_result_append(result, current_row)) {
            printf("table_find_range: Row couldn't be appended to TableRowResult structure.\n");

            index_range_result_free(&lookup_result);
            table_row_result_free(result);
            return TABLE_LOOKUP_ERROR;
        }

        // Ownership moved to TableRowResult
        lookup_result.entries[i].row = NULL;
    }

    index_range_result_free(&lookup_result);

    // Case where all the matching results rows are tombstoned
    if (result->count == 0) {
        table_row_result_free(result);
        return TABLE_LOOKUP_SUCCESS;
    }

    return TABLE_LOOKUP_SUCCESS; 
}


// Full table scan
TableLookupStatus table_scan(const Table *table, Pager *pager, TableRowResult *result) {

    // Validate inputs
    if (!table || 
        !table->table_schema ||
        !table->secondary_indexes || 
        table->is_deleted || 
        !table->is_materialized) {
        printf("table_scan: Invalid input Table.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (table->total_secondary_indexes > MAX_INDEXES) {
        printf("table_scan: Invalid secondary-index count.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (!pager || !pager->num_pages) {
        printf("table_scan: Invalid input Pager.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (!result || result->rows || result->count != 0 || result->capacity != 0) {
        printf("table_scan: Invalid result structure.\n");
        return TABLE_LOOKUP_INVALID_ARGUMENTS;
    }

    if (!table->primary_index) {
        printf("table_scan: Table has no canonical primary index.\n");
        return TABLE_LOOKUP_ERROR;
    }

    IndexRangeResult lookup_result = {0};

    IndexLookupStatus status = index_scan(
        table->primary_index,
        pager,
        table->table_schema,
        &lookup_result
    );

    // Verifying lookup status
    switch (status) {
        case INDEX_LOOKUP_SUCCESS:
            break;

        case INDEX_LOOKUP_NOT_FOUND:
            index_range_result_free(&lookup_result);

            result->rows = NULL;
            result->count = 0;
            result->capacity = 0;

            return TABLE_LOOKUP_SUCCESS;
        
        case INDEX_LOOKUP_INVALID_ARGUMENTS:
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_INVALID_ARGUMENTS;
        
        case INDEX_LOOKUP_ERROR:
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_ERROR;
        
        default: 
            index_range_result_free(&lookup_result);
            return TABLE_LOOKUP_ERROR;
    }

    // An empty range scan is considered successful
    if (lookup_result.count == 0) {
        index_range_result_free(&lookup_result);

        result->rows = NULL;
        result->count = 0;
        result->capacity = 0;

        return TABLE_LOOKUP_SUCCESS;
    }

    // Initializing TableRowResult structure
    if (!table_row_result_init(result)) {
        index_range_result_free(&lookup_result);
        return TABLE_LOOKUP_ERROR;
    }

    // Transfer result rows to TableRowResult, excluding deleted rows
    for (uint32_t i = 0; i < lookup_result.count; i++) {
        Row *current_row = lookup_result.entries[i].row;
        
        if (!current_row) {
            printf("table_scan: Current row is NULL.\n");

            index_range_result_free(&lookup_result);
            table_row_result_free(result);
            return TABLE_LOOKUP_ERROR;
        }
        
        // Skip deleted row
        if (current_row->is_deleted) {
            continue;
        }
        
        // Append current row to the results structure
        if (!table_row_result_append(result, current_row)) {
            printf("table_scan: Row couldn't be appended to TableRowResult structure.\n");

            index_range_result_free(&lookup_result);
            table_row_result_free(result);
            return TABLE_LOOKUP_ERROR;
        }

        // Ownership moved to TableRowResult
        lookup_result.entries[i].row = NULL;
    }

    index_range_result_free(&lookup_result);

    // Case where all the matching results rows are tombstoned
    if (result->count == 0) {
        table_row_result_free(result);
        return TABLE_LOOKUP_SUCCESS;
    }

    return TABLE_LOOKUP_SUCCESS; 
}


/*
 * Table entry insert
 *
 * Table-level insertion is not currently atomic across indexes.
 *
 * If the primary index or an earlier secondary index accepts the row
 * and a later index mutation or catalog synchronization fails, the
 * already-applied changes cannot currently be rolled back.
 *
 * TODO(transaction):
 * A future transaction/WAL layer must restore previously modified
 * indexes and catalog records to a consistent state.
 */
TableMutationStatus table_insert_entry(Table *table, Pager *pager, Row *row, const EvaluationContext *context) {
    // Validate inputs
    if (!pager || !pager->num_pages) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    if (!table || 
        !table->table_schema ||
        table->name[0] == '\0' ||
        table->is_deleted || 
        !table->is_materialized) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    if (!table->primary_index ||
        !table->primary_index->key ||
        !table->primary_index->key->column_index_array ||
        table->primary_index->key->num_columns == 0) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }
     
    if (table->primary_index->type != PRIMARY_INDEX ||
        table->primary_index->root_page_num == SUPERBLOCK_PAGE_NUM ||
        table->primary_index->root_page_num >= pager->num_pages || 
        table->primary_index->root_page_num >= MAX_PAGES) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;    
    }

    if (!table->secondary_indexes || table->total_secondary_indexes > MAX_INDEXES) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        Index *index = table->secondary_indexes[i];

        if (!index ||
            !index->key ||
            !index->key->column_index_array ||
            index->key->num_columns == 0 ||
            index->type != SECONDARY_INDEX || 
            index->root_page_num == SUPERBLOCK_PAGE_NUM ||
            index->root_page_num >= pager->num_pages ||
            index->root_page_num >= MAX_PAGES) {
            return TABLE_MUTATION_INVALID_ARGUMENTS;
        }
    }


    if (!row || !row->values || row->n_columns == 0 || row->is_deleted) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    if (table->table_schema->num_columns > 0 && !table->table_schema->columns) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    if (row->n_columns != table->table_schema->num_columns) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    for (uint32_t i = 0; i < table->table_schema->num_columns; i++) {

        if (!table->table_schema->columns[i] ||
            !row->values[i]) {
            return TABLE_MUTATION_INVALID_ARGUMENTS;
        }
    }

    if (!context || !context->db || !context->db->catalog) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    const Catalog *catalog = context->db->catalog;

    if (!schema_validate_row(table->table_schema, row, context)) {
        return TABLE_MUTATION_CONSTRAINT_ERROR;
    }


    uint32_t old_primary_root = table->primary_index->root_page_num;
  
    // Firstly, (attempt to) insert new Row in the primary index
    IndexMutationStatus index_status = index_insert_entry(
        table->primary_index, 
        pager, 
        table->table_schema, 
        row
    );

    TableMutationStatus table_status = index_mutation_to_table_mutation_status(index_status);
    
    if (table_status != TABLE_MUTATION_SUCCESS) {
        return table_status;
    }

    // Update both the primary index's and table's catalog metadata 
    // if the primary index's root page number changed
    if (table->primary_index->root_page_num != old_primary_root) {
        
        table_status = table_sync_index_catalog_root(
            table, 
            table->primary_index,
            (Catalog *) catalog,  
            old_primary_root
        );

        if (table_status != TABLE_MUTATION_SUCCESS) {
            return table_status;
        }

        table_status = table_sync_table_catalog_root(table, (Catalog *) catalog, old_primary_root);

        if (table_status != TABLE_MUTATION_SUCCESS) {
            return table_status;
        }
    }

    // Then, (attempt to) insert new Row in all existing secondary indexes
    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        Index *sec_index = table->secondary_indexes[i];

        uint32_t old_secondary_root = sec_index->root_page_num;

        index_status = index_insert_entry(sec_index, pager, table->table_schema, row);

        table_status = index_mutation_to_table_mutation_status(index_status);

        if (table_status != TABLE_MUTATION_SUCCESS) {
            return table_status;
        }
        
        // A secondary root change only affects that index's catalog record
        if (sec_index->root_page_num != old_secondary_root) {
            table_status = table_sync_index_catalog_root(table, sec_index, (Catalog *) catalog, old_secondary_root);

            if (table_status != TABLE_MUTATION_SUCCESS) {
                return table_status;
            }
        }
    }

    // Record table statistics after new row has been successfully inserted in all indexes
    for (uint32_t i = 0; i < table->table_schema->num_columns; i++) {
        Column *column = table->table_schema->columns[i];

        if (row->values[i]->null_val) {
            column->null_rows++;
        } 
        else {
            column->non_null_rows++;
        }
    }

    table->row_count++;

    // row_count and column statistics remain in memory during the
    // database session and are serialized during clean database close.

    return TABLE_MUTATION_SUCCESS;
}


/*
 * Delete table entry
 *
 * Deletion policy:
 * Rows are currently removed physically from every table index rather
 * than being tombstoned. Secondary-index entries are removed first and
 * the canonical primary-index entry is removed last.
 *
 * TODO(transaction):
 * Table-level deletion is not currently atomic. If deletion from one
 * index fails after earlier secondary-index entries have already been
 * removed, those earlier deletions cannot currently be restored.
 *
 * A future transaction/WAL layer must restore previously removed index
 * entries or otherwise recover the table to a consistent state.
 */
TableMutationStatus table_delete_entry(Table *table, Pager *pager, Row *row, 
    const EvaluationContext *context) {
    
    // Validate inputs
    if (!pager || !pager->num_pages) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    if (!table || 
        !table->table_schema ||
        table->name[0] == '\0' ||
        table->is_deleted || 
        !table->is_materialized) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    if (!table->primary_index ||
        !table->primary_index->key ||
        !table->primary_index->key->column_index_array ||
        table->primary_index->key->num_columns == 0) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }
     
    if (table->primary_index->type != PRIMARY_INDEX ||
        table->primary_index->root_page_num == SUPERBLOCK_PAGE_NUM ||
        table->primary_index->root_page_num >= pager->num_pages || 
        table->primary_index->root_page_num >= MAX_PAGES) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;    
    }

    if (!table->secondary_indexes || table->total_secondary_indexes > MAX_INDEXES) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        Index *index = table->secondary_indexes[i];

        if (!index ||
            !index->key ||
            !index->key->column_index_array ||
            index->key->num_columns == 0 ||
            index->type != SECONDARY_INDEX || 
            index->root_page_num == SUPERBLOCK_PAGE_NUM ||
            index->root_page_num >= pager->num_pages ||
            index->root_page_num >= MAX_PAGES) {
            return TABLE_MUTATION_INVALID_ARGUMENTS;
        }
    }


    if (!row || !row->values || row->n_columns == 0 || row->is_deleted) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    if (table->table_schema->num_columns > 0 && !table->table_schema->columns) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    if (row->n_columns != table->table_schema->num_columns) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    for (uint32_t i = 0; i < table->table_schema->num_columns; i++) {

        if (!table->table_schema->columns[i] || !row->values[i]) {
            return TABLE_MUTATION_INVALID_ARGUMENTS;
        }
    }

    if (!context || !context->db || !context->db->catalog) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    const Catalog *catalog = context->db->catalog;


    // Firstly, (attempt to) delete the input Row from all existing secondary indexes
    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        Index *sec_index = table->secondary_indexes[i];

        uint32_t old_secondary_root = sec_index->root_page_num;

        IndexMutationStatus index_status = index_delete_entry(sec_index, pager, table->table_schema, row);

        TableMutationStatus table_status = index_mutation_to_table_mutation_status(index_status);

        if (table_status != TABLE_MUTATION_SUCCESS) {
            return table_status;
        }

        // A secondary root change only affects that index's catalog record
        if (sec_index->root_page_num != old_secondary_root) {
            table_status = table_sync_index_catalog_root(table, sec_index, (Catalog *) catalog, old_secondary_root);

            if (table_status != TABLE_MUTATION_SUCCESS) {
                return table_status;
            }
        }
    }

    uint32_t old_primary_root = table->primary_index->root_page_num;

    // Then, (attempt to) to delete the input Row from the primary index
    IndexMutationStatus index_status = index_delete_entry(
        table->primary_index, 
        pager, 
        table->table_schema,
        row
    );

    TableMutationStatus table_status = index_mutation_to_table_mutation_status(index_status);

    if (table_status != TABLE_MUTATION_SUCCESS) {
        return table_status;
    }

    // Update both the primary index's and table's catalog metadata 
    // if the primary index's root page number changed
    if (table->primary_index->root_page_num != old_primary_root) {
        
        table_status = table_sync_index_catalog_root(
            table,
            table->primary_index,
            (Catalog *) catalog,
            old_primary_root
        );

        if (table_status != TABLE_MUTATION_SUCCESS) {
            return table_status;
        }

        table_status = table_sync_table_catalog_root(table, (Catalog *) catalog, old_primary_root);

        if (table_status != TABLE_MUTATION_SUCCESS) {
            return table_status;
        }
    }

    // Record table statistics after input row has been successfully deleted from all indexes
    for (uint32_t i = 0; i < table->table_schema->num_columns; i++) {
        Column *column = table->table_schema->columns[i];

        if (row->values[i]->null_val) {
            column->null_rows--;
        } 
        else {
            column->non_null_rows--;
        }
    }

    table->row_count--;

    // row_count and column statistics remain in memory during the
    // database session and are serialized during clean database close.

    return TABLE_MUTATION_SUCCESS;
}


/* Table update entry
 *
 * Table-level updates are not currently atomic across indexes.
 *
 * If the primary index or an earlier secondary index is updated
 * successfully and a later index update fails, the already-applied
 * updates cannot currently be restored to old_row.
 *
 * A future transaction/WAL layer must roll back previously updated
 * indexes in reverse order and restore the table to a consistent state.
 *
 * Note that index_update_entry() itself also has a non-atomic
 * delete-then-insert failure window until transaction/recovery support
 * is implemented.
 */
TableMutationStatus table_update_entry(Table *table, Pager *pager, Row *old_row, Row *new_row, 
    const EvaluationContext *context) {

    // Validate inputs
    if (!pager || !pager->num_pages) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    if (!table || 
        !table->table_schema ||
        table->name[0] == '\0' ||
        table->is_deleted || 
        !table->is_materialized) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    if (!table->primary_index ||
        !table->primary_index->key ||
        !table->primary_index->key->column_index_array ||
        table->primary_index->key->num_columns == 0) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }
     
    if (table->primary_index->type != PRIMARY_INDEX ||
        table->primary_index->root_page_num == SUPERBLOCK_PAGE_NUM ||
        table->primary_index->root_page_num >= pager->num_pages || 
        table->primary_index->root_page_num >= MAX_PAGES) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;    
    }

    if (!table->secondary_indexes || table->total_secondary_indexes > MAX_INDEXES) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        Index *index = table->secondary_indexes[i];

        if (!index ||
            !index->key ||
            !index->key->column_index_array ||
            index->key->num_columns == 0 ||
            index->type != SECONDARY_INDEX || 
            index->root_page_num == SUPERBLOCK_PAGE_NUM ||
            index->root_page_num >= pager->num_pages ||
            index->root_page_num >= MAX_PAGES) {
            return TABLE_MUTATION_INVALID_ARGUMENTS;
        }
    }


    if (!old_row || !old_row->values || old_row->n_columns == 0 || old_row->is_deleted) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    if (!new_row || !new_row->values || new_row->n_columns == 0 || new_row->is_deleted) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    if (table->table_schema->num_columns > 0 && !table->table_schema->columns) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    if (old_row->n_columns != table->table_schema->num_columns ||
        new_row->n_columns != table->table_schema->num_columns) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    for (uint32_t i = 0; i < table->table_schema->num_columns; i++) {

        if (!table->table_schema->columns[i] || !old_row->values[i] || !new_row->values[i]) {
            return TABLE_MUTATION_INVALID_ARGUMENTS;
        }
    }

    if (!context || !context->db || !context->db->catalog) {
        return TABLE_MUTATION_INVALID_ARGUMENTS;
    }

    const Catalog *catalog = context->db->catalog;

    if (!schema_validate_row(table->table_schema, new_row, context)) {
        return TABLE_MUTATION_CONSTRAINT_ERROR;
    }


    uint32_t old_primary_root = table->primary_index->root_page_num;

    // Firstly, (attempt to) update Row in the primary index
    IndexMutationStatus index_status = index_update_entry(
        table->primary_index, 
        pager, 
        table->table_schema, 
        old_row,
        new_row
    );

    TableMutationStatus table_status = index_mutation_to_table_mutation_status(index_status);
    
    if (table_status != TABLE_MUTATION_SUCCESS) {
        return table_status;
    }
    
    // Update both the primary index's and table's catalog metadata 
    // if the primary index's root page number changed
    if (table->primary_index->root_page_num != old_primary_root) {
        table_status = table_sync_index_catalog_root(
            table,
            table->primary_index,
            (Catalog *) catalog,
            old_primary_root
        );

        if (table_status != TABLE_MUTATION_SUCCESS) {
            return table_status;
        }

        table_status = table_sync_table_catalog_root(table, (Catalog *) catalog, old_primary_root);

        if (table_status != TABLE_MUTATION_SUCCESS) {
            return table_status;
        }
    }

    // Then, (attempt to) update the Row in all existing secondary indexes
    for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
        Index *sec_index = table->secondary_indexes[i];

        uint32_t old_secondary_root = sec_index->root_page_num;

        index_status = index_update_entry(sec_index, pager, table->table_schema, old_row, new_row);

        table_status = index_mutation_to_table_mutation_status(index_status);

        if (table_status != TABLE_MUTATION_SUCCESS) {
            return table_status;
        }
        
        // A secondary root change only affects that index's catalog record
        if (sec_index->root_page_num != old_secondary_root) {
            table_status = table_sync_index_catalog_root(table, sec_index, (Catalog *) catalog, old_secondary_root);

            if (table_status != TABLE_MUTATION_SUCCESS) {
                return table_status;
            }
        }
    }

    // Update table statistics after input row has been successfully deleted from all indexes
    for (uint32_t i = 0; i < table->table_schema->num_columns; i++) {
        Column *column = table->table_schema->columns[i];

        if (old_row->values[i]->null_val && !new_row->values[i]->null_val) {
            column->null_rows--;
            column->non_null_rows++;
        } 
        else if (!old_row->values[i]->null_val && new_row->values[i]->null_val) {
            column->non_null_rows--;
            column->null_rows++;
        }
    }

    // row_count and column statistics remain in memory during the
    // database session and are serialized during clean database close.

    return TABLE_MUTATION_SUCCESS;
}



/*
 * Add a constraint to an existing table.
 *
 * Constraint definitions are validated before type-specific physical
 * or existing-row validation is performed.
 *
 * PRIMARY KEY creation is currently supported only for an empty table.
 * UNIQUE constraints are validated by building a unique secondary index
 * and backfilling it from the canonical primary index.
 *
 * CHECK, NOT NULL, and FOREIGN KEY constraints validate all existing
 * rows before their logical constraint metadata is added. DEFAULT
 * constraints require no existing-row validation.
 *
 * TODO(transaction):
 * Constraint addition is not currently atomic. If creation/backfill of
 * a physical PRIMARY or UNIQUE index succeeds and a later operation,
 * such as schema_add_constraint(), fails, the earlier physical change
 * is not automatically rolled back.
 *
 * Cleanup of a partially-built UNIQUE index is currently best-effort;
 * full recovery requires future transaction/WAL support.
 */
bool table_add_constraint(Table *table, Pager *pager, Constraint *new_constraint, const EvaluationContext *context) {
    // Validate inputs
    if (!table ||
        table->name[0] == '\0' ||
        !table->table_schema ||
        !table->is_materialized ||
        table->is_deleted ||
        !table->secondary_indexes) {
        return false;
    }

    if (table->total_secondary_indexes > MAX_INDEXES) {
        return false;
    }

    if (!pager || !pager->num_pages) {
        return false;
    }

    if (!new_constraint || new_constraint->constraint_name[0] == '\0') {
        return false;
    }

    if (!context || !context->db) {
        return false;
    }

    // Validate that a constraint with the same name doesn't already exist
    if (schema_find_constraint_index(table->table_schema, new_constraint->constraint_name) >= 0) {
        return false;
    }

    // Validate constraint definition and column references
    if (!constraint_validate_column_refs(context->db, table->table_schema, new_constraint)) {
        return false;
    }

    // Since the constraint's name becomes the name for a primary or unique index,
    // verify that it doesn't already exist
    if ((new_constraint->type == PRIMARY_KEY || new_constraint->type == UNIQUE) &&
        table_find_index(table, new_constraint->constraint_name)) {

        return false;
    }

    
    // Handle each constraint type 
    switch (new_constraint->type) {
         
        case PRIMARY_KEY: {
            // Create primary index only upon table creation (no rows), and reject it otherwise
            if (table->primary_index || table->row_count != 0) {
                return false;
            }

            // Create primary index's key, name, and create the physical index
            const PrimaryKeyConstraint *pk_constraint = &new_constraint->constraint_data.primary_key;

            IndexKey *key = index_key_create(
                pk_constraint->primary_key_columns,
                pk_constraint->amount_columns
            );

            if (!key) {
                return false;
            }
            
            Index *primary_index = index_create(
                new_constraint->constraint_name,
                PRIMARY_INDEX, 
                key, 
                pager, 
                true
            );
            
            index_key_free(key);
            if (!primary_index) {
                return false;
            }

            table->primary_index = primary_index;
            break;
        }

        case UNIQUE: {
            // Check if a new secondary index can be added
            // Reject an existing secondary index with exactly the same ordered key
            if (table->total_secondary_indexes >= MAX_INDEXES) {
                return false;
            }

            const UniqueConstraint *unique = &new_constraint->constraint_data.unique_cols;

            for (uint32_t i = 0; i < table->total_secondary_indexes; i++) {
                Index *index = table->secondary_indexes[i];
                
                if (!index) {
                    return false;
                }

                if (index_key_matches_key(index, unique->column_refs, unique->amount_columns)) {
                    return false;
                }
            }

            // Scan the table and retrieve all rows
            TableRowResult rows = {0};
            TableLookupStatus scan_status = table_scan(table, pager, &rows);

            if (scan_status != TABLE_LOOKUP_SUCCESS) {
                table_row_result_free(&rows);
                return false;
            }

            IndexKey *key = index_key_create(unique->column_refs, unique->amount_columns);
            if (!key) {
                table_row_result_free(&rows);
                return false;
            }

            Index *unique_index = index_create(
                new_constraint->constraint_name,
                SECONDARY_INDEX,
                key,
                pager,
                true
            );

            index_key_free(key);

            if (!unique_index) {
                table_row_result_free(&rows);
                return false;
            }

            for (uint32_t i = 0; i < rows.count; i++) {
                IndexMutationStatus status = index_insert_entry(
                    unique_index,
                    pager,
                    table->table_schema,
                    rows.rows[i]
                );

                if (status != INDEX_MUTATION_SUCCESS) {
                    index_drop(unique_index, pager);
                    table_row_result_free(&rows);
                    return false;
                }
            }

            table_row_result_free(&rows);
            
            table->secondary_indexes[table->total_secondary_indexes] = unique_index;
            table->total_secondary_indexes++;

            break;
        }

        case FOREIGN_KEY: {
            // Scan the table and retrieve all rows
            TableRowResult rows = {0};
            TableLookupStatus scan_status = table_scan(table, pager, &rows);

            if (scan_status != TABLE_LOOKUP_SUCCESS) {
                table_row_result_free(&rows);
                return false;
            }

            // Validate each row against the FOREIGN KEY constraint
            for (uint32_t i = 0; i < rows.count; i++) {
                Row *current_row = rows.rows[i];

                if (!constraint_validate_row(
                    pager,
                    new_constraint,
                    table->table_schema,
                    current_row,
                    context
                )) {
                    table_row_result_free(&rows);
                    return false;
                }
            }

            table_row_result_free(&rows);
            break;
        }

        case CHECK: {
            // Scan the table and retrieve all rows
            TableRowResult rows = {0};
            TableLookupStatus scan_status = table_scan(table, pager, &rows);

            if (scan_status != TABLE_LOOKUP_SUCCESS) {
                table_row_result_free(&rows);
                return false;
            }

            // Create a single relation about the current table
            RelationContext relation = {
                .table = table,
                .row = NULL
            };

            // And an evaluation context that uses the above relation,
            // and binds a different row in each iteration of the validation loop below
            EvaluationContext row_context = {
                .db = context->db,
                .relation_context = &relation,
                .relations_count = 1,
                .transaction = context->transaction
            };

            // Validate each row against the CHECK constraint
            for (uint32_t i = 0; i < rows.count; i++) {
                relation.row = rows.rows[i];

                if (!constraint_validate_row(
                        pager,
                        new_constraint,
                        table->table_schema,
                        rows.rows[i],
                        &row_context)) {

                    table_row_result_free(&rows);
                    return false;
                }
            }

            table_row_result_free(&rows);
            break;
        }

        case NOT_NULL: {
            // Scan the table and retrieve all rows
            TableRowResult rows = {0};
            TableLookupStatus scan_status = table_scan(table, pager, &rows);

            if (scan_status != TABLE_LOOKUP_SUCCESS) {
                table_row_result_free(&rows);
                return false;
            }

            // Validate each row against the NOT NULL constraint
            for (uint32_t i = 0; i < rows.count; i++) {
                Row *current_row = rows.rows[i];

                if (!constraint_validate_row(
                        pager,
                        new_constraint,
                        table->table_schema,
                        current_row,
                        context)) {

                    table_row_result_free(&rows);
                    return false;
                }
            }

            table_row_result_free(&rows);
            break;
        }

        // The DEFAULT constraint doesn't need validation, 
        // since it refers to the default initial value of newly-inserted rows
        case DEFAULT:
            break;

        default:
            return false;
    }

    // After successful validation and potential index creation
    // add the constraint to the Schema structure
    if (!schema_add_constraint(table->table_schema, context->db, new_constraint)) {
        return false;
    }    

    return true;
}


/*
 * Remove a constraint from an existing table.
 *
 * Non-index-backed constraints only modify schema metadata.
 * UNIQUE constraints first remove their physical secondary index,
 * then remove the corresponding logical schema constraint.
 *
 * PRIMARY KEY removal is currently unsupported while the primary
 * index serves as the table's canonical physical row store.
 *
 * TODO(transaction):
 * Constraint removal is not currently atomic across physical index
 * and schema metadata changes.
 *
 * If a physical index is successfully dropped and the subsequent
 * schema_drop_constraint() operation fails, the table may be left
 * with inconsistent physical and logical constraint state.
 *
 * Automatic rollback/reconstruction of the removed index requires
 * future transaction/WAL recovery support.
 */
bool table_remove_constraint(Table *table, Pager *pager, const char *constraint_name, const EvaluationContext *context) {
    // Validate inputs
    if (!table || table->name[0] == '\0' ||
        !table->table_schema || !table->is_materialized || table->is_deleted ||
        (table->total_secondary_indexes > 0 && !table->secondary_indexes)) {
        return false;
    }

    if (table->total_secondary_indexes > MAX_INDEXES) {
        return false;
    }

    if (!pager || !pager->num_pages) {
        return false;
    }

    if (!constraint_name || constraint_name[0] == '\0') {
        return false;
    }

    if (!context || !context->db) {
        return false;
    }

    // Find the target constraint in the table's live schema
    int32_t constraint_index = schema_find_constraint_index(table->table_schema, constraint_name);

    if (constraint_index < 0) {
        return false;
    }

    Constraint *target_constraint = table->table_schema->constraints[constraint_index];

    if (!target_constraint) {
        return false;
    }

    switch (target_constraint->type) {
        case PRIMARY_KEY:
        case UNIQUE: {
            bool referenced = false;

            // Ensure no FOREIGN KEY depends on this candidate key
            if (!constraint_is_referenced_by_foreign_key(
                    context->db,
                    table,
                    table->table_schema,
                    table->name,
                    NULL,
                    target_constraint,
                    &referenced)) {
                return false;
            }

            if (referenced) {
                return false;
            }

            // Only UNIQUE constraints own secondary indexes.
            // PRIMARY KEY removal must preserve the canonical index.
            if (target_constraint->type == UNIQUE) {
                const UniqueConstraint *unique =
                    &target_constraint->constraint_data.unique_cols;

                Index *index = table_find_index(table, target_constraint->constraint_name);

                // Ensure the index is a valid secondary index
                if (!index ||
                    index == table->primary_index ||
                    index->type != SECONDARY_INDEX ||
                    !index->is_unique) {
                    return false;
                }

                // Verify that the index belongs to the UNIQUE constraint
                if (!index_key_matches_key(index, unique->column_refs, unique->amount_columns)) {
                    return false;
                }

                // Remove the constraint-owned physical secondary index
                if (!table_drop_index(table, index->name, pager)) {
                    return false;
                }
            }

            break;
        }

        // These constraints do not own physical indexes
        case FOREIGN_KEY:
        case CHECK:
        case NOT_NULL:
        case DEFAULT:
            break;

        default:
            return false;
    }

    // Remove the logical constraint from the live schema
    if (!schema_drop_constraint(table->table_schema, target_constraint->constraint_name)) {
        return false;
    }

    return true;
}
