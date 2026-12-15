#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>

#include "../include/database.h"
#include "../include/catalog.h"
#include "../include/table.h"
#include "../include/constraints.h"
#include "../include/row.h"
#include "../src/table/table_utils.h"
#include "../include/index.h"
#include "../src/index/index_utils.h"
#include "../include/schema.h"
#include "../include/data_types.h"
#include "../include/pager.h"
#include "../include/page.h"
#include "../include/btree.h"
#include "../src/btree/btree_utils.h"
#include "../src/data_types/data_types_utils.h"
#include "../src/catalog/catalog_utils.h"
#include "../include/index.h"
#include "../include/serialize.h"
#include "../src/pager/pager_utils.h"

#define ASSERT(condition) { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #condition); \
        return 1; \
    } \
}

/* ---------- Helpers (Borrowed from catalog_tests.c) ---------- */

static bool allocate_mock_root_page(Pager *pager, uint32_t *page_num) {
    if (!pager || !page_num) {
        return false;
    }

    return pager_allocate_page(
        pager,
        page_num
    );
}

static Schema *create_mock_schema() {
    Schema *schema = NULL;
    Column **columns = calloc(3, sizeof(Column *));
    if (!columns) {
        return NULL;
    }

    columns[0] = column_alloc("id", UNSIGNED_INTEGER, (DataTypeArgs){0}, 0, 0);
    if (!columns[0]) {
        goto cleanup;
    }

    columns[1] = column_alloc("name", VARCHAR, (DataTypeArgs){.length = 64}, 0, 0);
    if (!columns[1]) {
        goto cleanup;
    }

    columns[2] = column_alloc("age", UNSIGNED_INTEGER, (DataTypeArgs){0}, 0, 0);
    if (!columns[2]) {
        goto cleanup;
    }

    schema = schema_create(columns, NULL, 3, 0);
    if (!schema) {
        goto cleanup;
    }

    for (uint32_t i = 0; i < 3; i++) {
        free(columns[i]);
    }

    free(columns);
    return schema;

cleanup:
    for (uint32_t i = 0; i < 3; i++) {
        if (columns[i]) {
            free(columns[i]);
        }
    }

    free(columns);
    return NULL;
}

static Table *create_mock_table(Pager *pager, const char *table_name) {
    if (!pager || !table_name) {
        return NULL;
    }

    Schema *schema = create_mock_schema();
    if (!schema) {
        return NULL;
    }

    Table *table = table_create(
        table_name,
        schema,
        pager
    );

    schema_free(schema);

    return table;
}

static int fill_database(Database *db, uint32_t start_id, uint32_t end_id) {
    if (!db) {
        return -1;
    }

    for (uint32_t i = start_id; i < end_id; i++) {
        Table *table = NULL;
        Index *index = NULL;

        char table_name[64] = {0};
        char index_name[64] = {0};

        snprintf(table_name, 64, "table%02d", i);
        snprintf(index_name, 64, "index%02d", i);

        /* ----- CATALOG TABLE ----- */
        {
            CatalogRecordInfo record_info = {0};
            strncpy(record_info.table_name, table_name, 64);
            record_info.type = CATALOG_TABLE;
            strncpy(record_info.object_name, "", 64);

            if (!allocate_mock_root_page(db->catalog->btree->pager, &record_info.root_page_num)) {
                return -1;
            }

            table = create_mock_table(db->catalog->btree->pager, table_name);
            if (!table) { return -1; }
            record_info.object.table = table;

            BTreeCellContents cell = {0};
            CatalogStatus status = catalog_create_record(db->catalog, &record_info, &cell);
            ASSERT(status == CATALOG_SUCCESS);

            status = catalog_insert_record(db->catalog, &cell);
            ASSERT(status == CATALOG_SUCCESS);

            db->tables[db->table_count] = table;
            db->table_count++;

            btree_cell_contents_free(&cell, &db->catalog->spec);
        }

        /* ----- CATALOG INDEX ----- */
        {
            CatalogRecordInfo record_info = {0};
            strncpy(record_info.table_name, table_name, 64);
            record_info.type = CATALOG_INDEX;
            strncpy(record_info.object_name, index_name, 64);

            uint32_t column_refs[2] = {0, 1};
            IndexKey *index_key = index_key_create(column_refs, 2);
            if (!index_key) { return -1; }
            index = index_create(index_name, (IndexType) (i % 2), index_key, db->pager, (bool) ((i+1) % 2));
            if (!index) { return -1; }
            record_info.object.index = index;
            record_info.root_page_num = index->root_page_num;

            BTreeCellContents cell = {0};

            CatalogStatus status = catalog_create_record(db->catalog, &record_info, &cell);
            ASSERT(status == CATALOG_SUCCESS);

            status = catalog_insert_record(db->catalog, &cell);
            ASSERT(status == CATALOG_SUCCESS);

            if (!table_append_index(db->tables[db->table_count-1], index)) { return -1; }

            btree_cell_contents_free(&cell, &db->catalog->spec);
        }
    }

    return 0;
}

/* ---------- Tests ---------- */

static int test_empty_database_open() {
    const char *pathname = "build/database_db1_1.db";
    Database *db = database_open(pathname);

    ASSERT(db != NULL);
    ASSERT(!strcmp(db->pathname, pathname));

    ASSERT(db->tables != NULL);
    ASSERT(db->table_count == 0);

    ASSERT(db->catalog != NULL);
    ASSERT(db->catalog->btree != NULL);
    ASSERT(db->catalog->btree->pager == db->pager);
    ASSERT(db->catalog->btree->root_page_num == db->pager->num_pages-1);
    // Already tested in tests/catalog_tests.c

    ASSERT(db->pager != NULL);
    ASSERT(db->pager->num_pages == 2);
    ASSERT(db->pager->file_length == 0); // Nothing in disk

    database_free(db);
    return 0;
}

static int test_invalid_database_open() {

    /* ----- EMPTY PATHNAME ----- */
    {
        const char *pathname = "";
        Database *db = database_open(pathname);
        ASSERT(db == NULL);
    }

    /* ----- INVALID SUPERBLOCK PAGE (Superblock Page validation test) ----- */
    {
        const char *pathname = "build/database_db1_2.db";
        Pager *pager = pager_open(pathname);
        if (!pager) { return -1; }

        PageZeroMetadata superblock_page = {0};
        uint8_t *read_offset = pager->pages[SUPERBLOCK_PAGE_NUM]->page_data;
        if (!deserialize_page_zero_metadata(&read_offset, &superblock_page)) {
            return -1;
        }

        uint8_t *write_offset = pager->pages[SUPERBLOCK_PAGE_NUM]->page_data;
        strncpy(superblock_page.magic, "error", 10);
        if (!serialize_page_zero_metadata(&write_offset, &superblock_page)) {
            return -1;
        }

        pager_close(pager);

        Database *db = database_open(pathname);
        ASSERT(db == NULL);
    }

    /* ----- INVALID CATALOG ROOT ----- */
    {
        const char *pathname = "build/database_db1_3.db";
        Pager *pager = pager_open(pathname);
        if (!pager) { return -1; }

        /* More than 1 pages allocated. */
        uint32_t page_num = 0;
        if (!pager_allocate_page(pager, &page_num)
            || !pager_get_page(pager, page_num)) {
            return -1;
        }

        PageZeroMetadata superblock_page = {0};
        uint8_t *read_offset = pager->pages[SUPERBLOCK_PAGE_NUM]->page_data;
        if (!deserialize_page_zero_metadata(&read_offset, &superblock_page)) {
            return -1;
        }

        /* But, THERE'S NO CATALOG ROOT. */
        superblock_page.catalog_root = UINT32_MAX;

        uint8_t *write_offset = pager->pages[SUPERBLOCK_PAGE_NUM]->page_data;

        if (!serialize_page_zero_metadata(&write_offset, &superblock_page)) {
            pager_close(pager);
            return -1;
        }

        if (!pager_close(pager)) {
            return -1;
        }

        Database *db = database_open(pathname);
        ASSERT(db == NULL);
    }

    return 0;
}

static int test_empty_database_close() {
    const char *pathname = "build/database_db2_1.db";
    Database *db = database_open(pathname);
    ASSERT(db != NULL);

    bool res = database_close(db);
    ASSERT(res == true);

    return 0;
}

static int test_database_close() {
    const char *pathname = "build/database_db2_2.db";
    Database *db = database_open(pathname);

    /* Fill database to have some actual data to close with. */
    int res = fill_database(db, 0, 5);
    if (res != 0) { return -1; }

    /* Validate database correctly made and stored metadata. */
    ASSERT(db->table_count == 5);

    uint32_t index_count = 0;
    for (uint32_t i = 0; i < 5; i++) {
        ASSERT(db->tables[i] != NULL);

        if (i%2 == 0) {
            ASSERT(db->tables[i]->primary_index != NULL);
            index_count++;
        } else {
            ASSERT(db->tables[i]->secondary_indexes[0] != NULL);
            index_count++;
        }
    }
    ASSERT(index_count == 5);

    ASSERT(database_close(db));

    return 0;
}

static int test_invalid_database_close() {
    const char *pathname = "build/database_db2_3.db";
    Database *db = database_open(pathname);

    int res = fill_database(db, 0, 5);
    if (res != 0) { return -1; }

    ASSERT(!database_close(NULL));
    ASSERT(database_close(db));
    return 0;
}

static int test_metadata_reconstruction_and_metadata_page_update() {
    const char *pathname = "build/database_db3_1.db";
    Database *db = database_open(pathname);
    if (!db) { return -1; }

    uint32_t num_catalog_records = 5;
    int res = fill_database(db, 0, num_catalog_records);
    if (res != 0) { return -1; }

    char *table_names[] = {"table00", "table01", "table02", "table03", "table04"};
    char *index_names[] = {"index00", "index01", "index02", "index03", "index04"};

    uint32_t total_metadata_records = num_catalog_records * 2;

    uint8_t *buffer_before[MAX_PAGES] = {0};
    uint8_t *buffer_after_modifications[MAX_PAGES] = {0};
    uint8_t *buffer_after_reopen[MAX_PAGES] = {0};

    size_t before_sizes[MAX_PAGES] = {0};
    size_t after_sizes[MAX_PAGES] = {0};

    uint32_t buffer_idx = 0;

    /* ----- STORE SERIALIZED METADATA BEFORE MODIFICATIONS ----- */
    for (uint32_t i = 0; i < num_catalog_records; i++) {
        Table *table = database_find_table(db, table_names[i]);
        if (!table) { return -1; }

        /* ----- TABLE METADATA BEFORE MODIFICATIONS ----- */
        {
            CatalogRecordInfo record_info = {0};
            strncpy(record_info.table_name, table_names[i], 64);
            record_info.type = CATALOG_TABLE;
            memset(record_info.object_name, 0, 64);
            record_info.root_page_num = UINT32_MAX;

            CatalogLookupResult lookup_result = {0};
            CatalogLookupStatus lookup_status =
                catalog_lookup_record(db->catalog, &record_info, &lookup_result);

            if (lookup_status != CATALOG_LOOKUP_SUCCESS) { return -1; }
            if (lookup_result.num_records != 1) { return -1; }

            uint32_t metadata_page_num =
                lookup_result.records[0].cell->BTreePayload.catalog->metadata_page_num;

            CatalogMetadataPages metadata_pages = {0};
            if (!visit_metadata_pages(db->pager, metadata_page_num, &metadata_pages)) {
                return -1;
            }

            before_sizes[buffer_idx] = serialized_table_metadata_size(table);
            if (!before_sizes[buffer_idx]) { return -1; }

            buffer_before[buffer_idx] =
                calloc(before_sizes[buffer_idx], sizeof(uint8_t));
            if (!buffer_before[buffer_idx]) { return -1; }

            size_t remaining_size = before_sizes[buffer_idx];
            uint8_t *write_offset = buffer_before[buffer_idx];

            for (uint32_t j = 0; j < metadata_pages.num_pages; j++) {
                size_t bytes_to_copy =
                    remaining_size > METADATA_PAGE_PAYLOAD_SIZE
                        ? METADATA_PAGE_PAYLOAD_SIZE
                        : remaining_size;

                memcpy(
                    write_offset,
                    metadata_pages.pages[j]->page_data + sizeof(uint32_t),
                    bytes_to_copy
                );

                write_offset += bytes_to_copy;
                remaining_size -= bytes_to_copy;

                if (!remaining_size) {
                    break;
                }
            }

            ASSERT(remaining_size == 0);

            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);

            buffer_idx++;
        }

        /* ----- INDEX METADATA BEFORE MODIFICATIONS ----- */
        {
            Index *index = NULL;

            if (table->primary_index
                && !strcmp(table->primary_index->name, index_names[i])) {
                index = table->primary_index;
            } else {
                for (uint32_t j = 0; j < table->total_secondary_indexes; j++) {
                    if (table->secondary_indexes[j]
                        && !strcmp(table->secondary_indexes[j]->name, index_names[i])) {
                        index = table->secondary_indexes[j];
                        break;
                    }
                }
            }

            if (!index) { return -1; }

            CatalogRecordInfo record_info = {0};
            strncpy(record_info.table_name, table_names[i], 64);
            record_info.type = CATALOG_INDEX;
            strncpy(record_info.object_name, index_names[i], 64);
            record_info.root_page_num = UINT32_MAX;

            CatalogLookupResult lookup_result = {0};
            CatalogLookupStatus lookup_status =
                catalog_lookup_record(db->catalog, &record_info, &lookup_result);

            if (lookup_status != CATALOG_LOOKUP_SUCCESS) { return -1; }
            if (lookup_result.num_records != 1) { return -1; }

            uint32_t metadata_page_num =
                lookup_result.records[0].cell->BTreePayload.catalog->metadata_page_num;

            CatalogMetadataPages metadata_pages = {0};
            if (!visit_metadata_pages(db->pager, metadata_page_num, &metadata_pages)) {
                return -1;
            }

            before_sizes[buffer_idx] = serialized_index_metadata_size(index);
            if (!before_sizes[buffer_idx]) { return -1; }

            buffer_before[buffer_idx] =
                calloc(before_sizes[buffer_idx], sizeof(uint8_t));
            if (!buffer_before[buffer_idx]) { return -1; }

            size_t remaining_size = before_sizes[buffer_idx];
            uint8_t *write_offset = buffer_before[buffer_idx];

            for (uint32_t j = 0; j < metadata_pages.num_pages; j++) {
                size_t bytes_to_copy =
                    remaining_size > METADATA_PAGE_PAYLOAD_SIZE
                        ? METADATA_PAGE_PAYLOAD_SIZE
                        : remaining_size;

                memcpy(
                    write_offset,
                    metadata_pages.pages[j]->page_data + sizeof(uint32_t),
                    bytes_to_copy
                );

                write_offset += bytes_to_copy;
                remaining_size -= bytes_to_copy;

                if (!remaining_size) {
                    break;
                }
            }

            ASSERT(remaining_size == 0);

            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);

            buffer_idx++;
        }
    }

    ASSERT(buffer_idx == total_metadata_records);

    /* ----- MODIFY TABLE/INDEX OBJECTS IN MEMORY ----- */
    for (uint32_t i = 0; i < db->table_count; i++) {
        DataType type = (DataType)(i % 12);
        DataTypeArgs args = {0};

        switch (type) {
            case CHAR:
            case VARCHAR:
                args.length = 64;
                break;

            case NUMERIC:
                args.precision = 10;
                args.scale = 2;
                break;

            default:
                break;
        }

        Column col = {
            .name = "new_col",
            .type = type,
            .type_args = args,
            .null_rows = 0,
            .non_null_rows = 0
        };

        if (!schema_add_column(db->tables[i]->table_schema, &col)) {
            return -1;
        }

        if (i%2 == 0) {
            for (uint32_t j = 0;
                 j < db->tables[i]->primary_index->key->num_columns;
                 j++) {

                db->tables[i]->primary_index->key->column_index_array[j]++;
            }
        } else {
            for (uint32_t j = 0;
                 j < db->tables[i]->total_secondary_indexes;
                 j++) {

                for (uint32_t k = 0;
                     k < db->tables[i]->secondary_indexes[j]->key->num_columns;
                     k++) {

                    db->tables[i]
                        ->secondary_indexes[j]
                        ->key
                        ->column_index_array[k]++;
                }
            }
        }
    }

    /* ----- CREATE EXPECTED SERIALIZED METADATA AFTER MODIFICATIONS ----- */
    buffer_idx = 0;

    for (uint32_t i = 0; i < num_catalog_records; i++) {
        Table *table = database_find_table(db, table_names[i]);
        if (!table) { return -1; }

        /* ----- EXPECTED TABLE METADATA ----- */
        {
            after_sizes[buffer_idx] =
                serialized_table_metadata_size(table);

            if (!after_sizes[buffer_idx]) { return -1; }

            buffer_after_modifications[buffer_idx] =
                calloc(after_sizes[buffer_idx], sizeof(uint8_t));

            if (!buffer_after_modifications[buffer_idx]) {
                return -1;
            }

            uint8_t *write_offset =
                buffer_after_modifications[buffer_idx];

            if (!serialize_table_metadata(&write_offset, table)) {
                return -1;
            }

            buffer_idx++;
        }

        /* ----- EXPECTED INDEX METADATA ----- */
        {
            Index *index = NULL;

            if (table->primary_index
                && !strcmp(table->primary_index->name, index_names[i])) {
                index = table->primary_index;
            } else {
                for (uint32_t j = 0; j < table->total_secondary_indexes; j++) {
                    if (table->secondary_indexes[j]
                        && !strcmp(table->secondary_indexes[j]->name, index_names[i])) {
                        index = table->secondary_indexes[j];
                        break;
                    }
                }
            }

            if (!index) { return -1; }

            after_sizes[buffer_idx] =
                serialized_index_metadata_size(index);

            if (!after_sizes[buffer_idx]) { return -1; }

            buffer_after_modifications[buffer_idx] =
                calloc(after_sizes[buffer_idx], sizeof(uint8_t));

            if (!buffer_after_modifications[buffer_idx]) {
                return -1;
            }

            uint8_t *write_offset =
                buffer_after_modifications[buffer_idx];

            if (!serialize_index_metadata(&write_offset, index)) {
                return -1;
            }

            buffer_idx++;
        }
    }

    ASSERT(buffer_idx == total_metadata_records);

    /*
     * BEFORE must differ from AFTER MODIFICATIONS.
     *
     * Table metadata can also change serialized size after adding a column,
     * so a size difference is already sufficient to establish inequality.
     */
    for (uint32_t i = 0; i < total_metadata_records; i++) {
        if (before_sizes[i] == after_sizes[i]) {
            ASSERT(memcmp(
                buffer_before[i],
                buffer_after_modifications[i],
                after_sizes[i]
            ));
        } else {
            ASSERT(before_sizes[i] != after_sizes[i]);
        }
    }

    /* database_close() must persist the modified metadata pages. */
    ASSERT(database_close(db));

    db = database_open(pathname);
    ASSERT(db != NULL);

    /* ----- STORE SERIALIZED METADATA AFTER REOPEN ----- */
    buffer_idx = 0;

    for (uint32_t i = 0; i < num_catalog_records; i++) {
        Table *table = database_find_table(db, table_names[i]);
        if (!table) { return -1; }

        /* ----- TABLE METADATA AFTER REOPEN ----- */
        {
            CatalogRecordInfo record_info = {0};
            strncpy(record_info.table_name, table_names[i], 64);
            record_info.type = CATALOG_TABLE;
            memset(record_info.object_name, 0, 64);
            record_info.root_page_num = UINT32_MAX;

            CatalogLookupResult lookup_result = {0};
            CatalogLookupStatus lookup_status =
                catalog_lookup_record(db->catalog, &record_info, &lookup_result);

            if (lookup_status != CATALOG_LOOKUP_SUCCESS) { return -1; }
            if (lookup_result.num_records != 1) { return -1; }

            size_t reopened_size =
                serialized_table_metadata_size(table);

            ASSERT(reopened_size == after_sizes[buffer_idx]);

            uint32_t metadata_page_num =
                lookup_result.records[0].cell->BTreePayload.catalog->metadata_page_num;

            CatalogMetadataPages metadata_pages = {0};
            if (!visit_metadata_pages(db->pager, metadata_page_num, &metadata_pages)) {
                return -1;
            }

            buffer_after_reopen[buffer_idx] =
                calloc(reopened_size, sizeof(uint8_t));

            if (!buffer_after_reopen[buffer_idx]) {
                return -1;
            }

            size_t remaining_size = reopened_size;
            uint8_t *write_offset = buffer_after_reopen[buffer_idx];

            for (uint32_t j = 0; j < metadata_pages.num_pages; j++) {
                size_t bytes_to_copy =
                    remaining_size > METADATA_PAGE_PAYLOAD_SIZE
                        ? METADATA_PAGE_PAYLOAD_SIZE
                        : remaining_size;

                memcpy(
                    write_offset,
                    metadata_pages.pages[j]->page_data + sizeof(uint32_t),
                    bytes_to_copy
                );

                write_offset += bytes_to_copy;
                remaining_size -= bytes_to_copy;

                if (!remaining_size) {
                    break;
                }
            }

            ASSERT(remaining_size == 0);

            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);

            buffer_idx++;
        }

        /* ----- INDEX METADATA AFTER REOPEN ----- */
        {
            Index *index = NULL;

            if (table->primary_index
                && !strcmp(table->primary_index->name, index_names[i])) {
                index = table->primary_index;
            } else {
                for (uint32_t j = 0; j < table->total_secondary_indexes; j++) {
                    if (table->secondary_indexes[j]
                        && !strcmp(table->secondary_indexes[j]->name, index_names[i])) {
                        index = table->secondary_indexes[j];
                        break;
                    }
                }
            }

            if (!index) { return -1; }

            CatalogRecordInfo record_info = {0};
            strncpy(record_info.table_name, table_names[i], 64);
            record_info.type = CATALOG_INDEX;
            strncpy(record_info.object_name, index_names[i], 64);
            record_info.root_page_num = UINT32_MAX;

            CatalogLookupResult lookup_result = {0};
            CatalogLookupStatus lookup_status =
                catalog_lookup_record(db->catalog, &record_info, &lookup_result);

            if (lookup_status != CATALOG_LOOKUP_SUCCESS) { return -1; }
            if (lookup_result.num_records != 1) { return -1; }

            size_t reopened_size =
                serialized_index_metadata_size(index);

            ASSERT(reopened_size == after_sizes[buffer_idx]);

            uint32_t metadata_page_num =
                lookup_result.records[0].cell->BTreePayload.catalog->metadata_page_num;

            CatalogMetadataPages metadata_pages = {0};
            if (!visit_metadata_pages(db->pager, metadata_page_num, &metadata_pages)) {
                return -1;
            }

            buffer_after_reopen[buffer_idx] =
                calloc(reopened_size, sizeof(uint8_t));

            if (!buffer_after_reopen[buffer_idx]) {
                return -1;
            }

            size_t remaining_size = reopened_size;
            uint8_t *write_offset = buffer_after_reopen[buffer_idx];

            for (uint32_t j = 0; j < metadata_pages.num_pages; j++) {
                size_t bytes_to_copy =
                    remaining_size > METADATA_PAGE_PAYLOAD_SIZE
                        ? METADATA_PAGE_PAYLOAD_SIZE
                        : remaining_size;

                memcpy(
                    write_offset,
                    metadata_pages.pages[j]->page_data + sizeof(uint32_t),
                    bytes_to_copy
                );

                write_offset += bytes_to_copy;
                remaining_size -= bytes_to_copy;

                if (!remaining_size) {
                    break;
                }
            }

            ASSERT(remaining_size == 0);

            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);

            buffer_idx++;
        }
    }

    ASSERT(buffer_idx == total_metadata_records);

    /*
     * Expected serialized metadata after the in-memory modifications must be
     * exactly equal to the serialized metadata persisted by database_close()
     * and read from the metadata page chains after database_open().
     */
    for (uint32_t i = 0; i < total_metadata_records; i++) {
        ASSERT(!memcmp(
            buffer_after_modifications[i],
            buffer_after_reopen[i],
            after_sizes[i]
        ));
    }

    for (uint32_t i = 0; i < total_metadata_records; i++) {
        free(buffer_before[i]);
        free(buffer_after_modifications[i]);
        free(buffer_after_reopen[i]);
    }

    ASSERT(database_close(db));

    return 0;
}

static int test_empty_database_reopen() {
    const char *pathname = "build/database_db4_1.db";
    Database *db = NULL;
    int result = 1;

    if (unlink(pathname) < 0 && errno != ENOENT) {
        return 1;
    }

    db = database_open(pathname);

    if (!db || !db->pager || !db->tables || !db->catalog || !db->catalog->btree ||
        db->table_count != 0 || db->pager->num_pages != 2) {
        goto cleanup;
    }

    uint32_t catalog_root_page_num = db->catalog->btree->root_page_num;

    bool close_succeeded = database_close(db);
    db = NULL;

    if (!close_succeeded) {
        goto cleanup;
    }

    db = database_open(pathname);

    if (!db || !db->pager || !db->tables || !db->catalog || !db->catalog->btree ||
        db->table_count != 0 || db->pager->num_pages != 2) {
        goto cleanup;
    }

    if (db->pager->file_length != 2 * PAGE_SIZE) {
        goto cleanup;
    }

    // Verify that the System Catalog root was preserved
    if (db->catalog->btree->root_page_num != catalog_root_page_num) {
        goto cleanup;
    }

    // Verify that no Table metadata was reconstructed
    for (uint32_t i = 0; i < MAX_TABLES; i++) {
        if (db->tables[i] != NULL) {
            goto cleanup;
        }
    }

    // Close the reopened database
    close_succeeded = database_close(db);
    db = NULL;

    if (!close_succeeded) {
        goto cleanup;
    }

    result = 0;

cleanup:
    if (db) {
        database_free(db);
    }

    if (unlink(pathname) < 0 && errno != ENOENT) {
        result = 1;
    }

    return result;
}


/* ---------- Metadata resizing integration tests ---------- */
#define CHECK_RESIZE(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #condition); \
        goto cleanup; \
    } \
} while (0)

static bool get_table_metadata_chain(Database *db, const char *name,
    uint32_t *root, uint32_t *head, uint32_t *ids, uint32_t *count) {
    CatalogRecordInfo info = {0};
    CatalogLookupResult lookup = {0};
    CatalogMetadataPages pages = {0};
    bool ok = false;
    strncpy(info.table_name, name, sizeof(info.table_name)-1);
    info.type = CATALOG_TABLE;
    if (catalog_lookup_record(db->catalog, &info, &lookup) != CATALOG_LOOKUP_SUCCESS ||
        lookup.num_records != 1 || !lookup.records || !lookup.records[0].cell ||
        !lookup.records[0].cell->BTreePayload.catalog) goto cleanup;
    CatalogPayload *payload = lookup.records[0].cell->BTreePayload.catalog;
    *root = payload->root_page_num;
    *head = payload->metadata_page_num;
    if (!visit_metadata_pages(db->pager, *head, &pages)) goto cleanup;
    *count = pages.num_pages;
    for (uint32_t i = 0; i < *count; i++) ids[i] = pages.pages[i]->page_num;
    ok = true;
cleanup:
    catalog_lookup_result_free(&lookup, &db->catalog->spec);
    return ok;
}

/* Register a small, empty table and its primary index using the same physical root. */
static bool create_resize_test_table(Database *db) {
    Table *table = create_mock_table(db->pager, "table00");
    Index *index = NULL;
    IndexKey *key = NULL;
    BTreeCellContents cell = {0};
    bool ok = false;
    bool owned_by_db = false;
    if (!table) goto cleanup;
    uint32_t refs[] = {0, 1};
    key = index_key_create(refs, 2);
    if (!key) goto cleanup;
    index = index_create("index00", PRIMARY_INDEX, key, db->pager, true);
    if (!index || !table_append_index(table, index)) goto cleanup;
    index = NULL; /* The table now owns it. */
    CatalogRecordInfo info = {0};
    strcpy(info.table_name, table->name);
    info.type = CATALOG_TABLE;
    info.root_page_num = table->primary_index->root_page_num;
    info.object.table = table;
    if (catalog_create_record(db->catalog, &info, &cell) != CATALOG_SUCCESS ||
        catalog_insert_record(db->catalog, &cell) != CATALOG_SUCCESS) goto cleanup;
    btree_cell_contents_free(&cell, &db->catalog->spec);
    info.type = CATALOG_INDEX;
    strcpy(info.object_name, table->primary_index->name);
    info.object.index = table->primary_index;
    if (catalog_create_record(db->catalog, &info, &cell) != CATALOG_SUCCESS ||
        catalog_insert_record(db->catalog, &cell) != CATALOG_SUCCESS) goto cleanup;
    if (!database_add_table(db, table)) goto cleanup;
    owned_by_db = true;
    ok = true;
cleanup:
    btree_cell_contents_free(&cell, &db->catalog->spec);
    if (key) index_key_free(key);
    if (index) index_free(index);
    if (table && !owned_by_db) table_free(table);
    /* On setup failure, the caller discards the entire temporary database file. */
    return ok;
}

/* Change schema metadata only; this deliberately does not test physical ALTER TABLE. */
static bool grow_mock_table_metadata(Table *table) {
    for (uint32_t i = 0; i < 128; i++) {
        if (serialized_table_metadata_size(table) > METADATA_PAGE_PAYLOAD_SIZE) return true;
        Column col = {0};
        snprintf(col.name, sizeof(col.name), "extra_%u", i);
        col.type = UNSIGNED_INTEGER;
        if (!schema_add_column(table->table_schema, &col)) return false;
    }
    return false;
}

static int run_database_metadata_resize_test(bool shrink) {
    const char *pathname = shrink ? "build/database_metadata_shrink.db" : "build/database_metadata_grow.db";
    Database *db = NULL;
    uint8_t *expected = NULL, *actual = NULL;
    uint32_t old_root = 0, old_head = 0, old_count = 0, old_ids[MAX_PAGES] = {0};
    uint32_t root = 0, head = 0, count = 0, ids[MAX_PAGES] = {0};
    
    int result = 1;
    CHECK_RESIZE(unlink(pathname) == 0 || errno == ENOENT);
    
    db = database_open(pathname);
    CHECK_RESIZE(db != NULL);
    CHECK_RESIZE(create_resize_test_table(db));
    
    Table *table = database_find_table(db, "table00");
    CHECK_RESIZE(table && table->primary_index && table->primary_index->key);
    
    uint32_t index_root = table->primary_index->root_page_num;
    CHECK_RESIZE(get_table_metadata_chain(db, table->name, &old_root, &old_head, old_ids, &old_count));
    CHECK_RESIZE(old_count == 1);
    CHECK_RESIZE(old_root == index_root);
    
    if (shrink) {
        /* First create and reopen a genuinely persisted multi-page chain. */
        CHECK_RESIZE(grow_mock_table_metadata(table));
        bool closed = database_close(db);
        db = NULL;
        CHECK_RESIZE(closed);
        
        db = database_open(pathname);
        CHECK_RESIZE(db != NULL);
        
        table = database_find_table(db, "table00");
        CHECK_RESIZE(table && table->primary_index);
        CHECK_RESIZE(get_table_metadata_chain(db, table->name, &old_root, &old_head, old_ids, &old_count));
        CHECK_RESIZE(old_count > 1);
        
        Schema *small = create_mock_schema();
        CHECK_RESIZE(small != NULL);
        
        schema_free(table->table_schema);
        table->table_schema = small;
    } else {
        CHECK_RESIZE(grow_mock_table_metadata(table));
    }
    
    /* Explicitly verify statistics as well as schema contents after reopening. */
    table->row_count = 10;
    uint32_t expected_columns = table->table_schema->num_columns;
    for (uint32_t i = 0; i < expected_columns; i++) {
        table->table_schema->columns[i]->null_rows = i % 4;
        table->table_schema->columns[i]->non_null_rows = 10 - i % 4;
    }
    
    size_t size = serialized_table_metadata_size(table);
    CHECK_RESIZE(size != 0);
    
    uint32_t required = (uint32_t) (1 + (size - 1) / METADATA_PAGE_PAYLOAD_SIZE);
    CHECK_RESIZE(shrink ? required < old_count : required > old_count);
    
    expected = malloc(size);
    actual = malloc(size);
    CHECK_RESIZE(expected && actual);
    
    uint8_t *write = expected;
    
    for (uint32_t i = 0; i < table->table_schema->num_columns; i++) {

        Column *column = table->table_schema->columns[i];

        CHECK_RESIZE(column != NULL);

        if ((uint64_t) column->non_null_rows + column->null_rows != table->row_count) {

            fprintf(
                stderr,
                "[DEBUG] Invalid statistics BEFORE serialization:\n"
                "  Column index: %u\n"
                "  Column name: %s\n"
                "  Non-null rows: %u\n"
                "  Null rows: %u\n"
                "  Table rows: %u\n",
                i,
                column->name,
                column->non_null_rows,
                column->null_rows,
                table->row_count
            );

            goto cleanup;
        }
    }
    CHECK_RESIZE(serialize_table_metadata(&write, table));
    CHECK_RESIZE((size_t) (write - expected) == size);
    
    bool closed = database_close(db);
    
    db = NULL;
    CHECK_RESIZE(closed);
    
    db = database_open(pathname);
    CHECK_RESIZE(db != NULL);
    CHECK_RESIZE(db->table_count == 1);
    
    table = database_find_table(db, "table00");
    CHECK_RESIZE(table && table->primary_index && table->primary_index->key);
    CHECK_RESIZE(table->primary_index->root_page_num == index_root);
    CHECK_RESIZE(strcmp(table->primary_index->name, "index00") == 0);
    CHECK_RESIZE(table->primary_index->key->num_columns == 2);
    CHECK_RESIZE(table->primary_index->key->column_index_array[0] == 0);
    CHECK_RESIZE(table->primary_index->key->column_index_array[1] == 1);
    CHECK_RESIZE(table->row_count == 10 && table->table_schema->num_columns == expected_columns);
    
    for (uint32_t i = 0; i < expected_columns; i++) {
        CHECK_RESIZE(table->table_schema->columns[i]->null_rows == i % 4);
        CHECK_RESIZE(table->table_schema->columns[i]->non_null_rows == 10 - i % 4);
    }
    
    CHECK_RESIZE(serialized_table_metadata_size(table) == size);
    
    write = actual;
    
    CHECK_RESIZE(serialize_table_metadata(&write, table));
    CHECK_RESIZE((size_t) (write - actual) == size && memcmp(expected, actual, size) == 0);
    CHECK_RESIZE(get_table_metadata_chain(db, table->name, &root, &head, ids, &count));
    CHECK_RESIZE(root == old_root && head != old_head && count == required);
    
    for (uint32_t i = 0; i < old_count; i++) 
        CHECK_RESIZE(is_page_free(db->pager, old_ids[i]) == PAGE_IS_FREE);
    
    for (uint32_t i = 0; i < count; i++) 
        CHECK_RESIZE(is_page_free(db->pager, ids[i]) == PAGE_NOT_FREE);

    closed = database_close(db);
    db = NULL;
    CHECK_RESIZE(closed);

    result = 0;
cleanup:
    free(expected);
    free(actual);
    if (db) database_free(db);
    if (unlink(pathname) < 0 && errno != ENOENT) result = 1;
    return result;
}

static int test_database_metadata_growth_after_reopen(void) { return run_database_metadata_resize_test(false); }
static int test_database_metadata_shrink_after_reopen(void) { return run_database_metadata_resize_test(true); }
#undef CHECK_RESIZE


/* ---------- Catalog root synchronization and lifecycle tests ---------- */
#define CHECK_ROOT(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #condition); \
        goto cleanup; \
    } \
} while (0)

static bool read_root_test_superblock(Pager *pager, PageZeroMetadata *metadata) {
    Page *page = pager_get_page(pager, SUPERBLOCK_PAGE_NUM);
    if (!page) return false;
    uint8_t *read = page->page_data;
    return deserialize_page_zero_metadata(&read, metadata);
}

static bool root_test_is_synchronized(Database *db) {
    PageZeroMetadata metadata = {0};
    return db && db->catalog && db->catalog->btree &&
        read_root_test_superblock(db->pager, &metadata) &&
        metadata.catalog_root == db->catalog->btree->root_page_num &&
        is_page_free(db->pager, metadata.catalog_root) == PAGE_NOT_FREE;
}

/* Two catalog records per table force a root split with 15 tables,
 * within the current MAX_TABLES and MAX_PAGES limits. Each table and
 * its primary index share the same physical root reference. */
#define ROOT_TEST_TABLES 15u

static bool create_root_test_table(Database *db, uint32_t id) {
    char table_name[64], index_name[64];
    snprintf(table_name, sizeof(table_name), "table%02u", id);
    snprintf(index_name, sizeof(index_name), "index%02u", id);
    Table *table = create_mock_table(db->pager, table_name);
    Index *index = NULL;
    IndexKey *key = NULL;
    BTreeCellContents cell = {0};
    bool ok = false, registered = false;
    if (!table) goto cleanup;
    uint32_t refs[] = {0, 1};
    key = index_key_create(refs, 2);
    if (!key) goto cleanup;
    index = index_create(index_name, PRIMARY_INDEX, key, db->pager, true);
    if (!index || !table_append_index(table, index)) goto cleanup;
    index = NULL; /* Owned by the table. */

    CatalogRecordInfo info = {0};
    strcpy(info.table_name, table_name);
    info.type = CATALOG_TABLE;
    info.root_page_num = table->primary_index->root_page_num;
    info.object.table = table;
    if (catalog_create_record(db->catalog, &info, &cell) != CATALOG_SUCCESS ||
        catalog_insert_record(db->catalog, &cell) != CATALOG_SUCCESS ||
        !root_test_is_synchronized(db)) goto cleanup;
    btree_cell_contents_free(&cell, &db->catalog->spec);

    info.type = CATALOG_INDEX;
    strcpy(info.object_name, index_name);
    info.object.index = table->primary_index;
    if (catalog_create_record(db->catalog, &info, &cell) != CATALOG_SUCCESS ||
        catalog_insert_record(db->catalog, &cell) != CATALOG_SUCCESS ||
        !root_test_is_synchronized(db)) goto cleanup;
    if (!database_add_table(db, table)) goto cleanup;
    registered = true;
    ok = true;
cleanup:
    btree_cell_contents_free(&cell, &db->catalog->spec);
    if (key) index_key_free(key);
    if (index) index_free(index);
    if (table && !registered) table_free(table);
    /* On failure, the caller discards the temporary database file. */
    if (!ok) fprintf(stderr, "%s: setup/synchronization failed at table %u\n", __func__, id);
    return ok;
}

static bool fill_root_test_database(Database *db) {
    for (uint32_t i = 0; i < ROOT_TEST_TABLES; i++) {
        if (!create_root_test_table(db, i)) return false;
    }
    return true;
}

static bool check_root_test_tables(Database *db, uint32_t count) {
    if (db->table_count != count) return false;
    for (uint32_t i = 0; i < count; i++) {
        char table_name[64], index_name[64];
        snprintf(table_name, sizeof(table_name), "table%02u", i);
        snprintf(index_name, sizeof(index_name), "index%02u", i);
        Table *table = database_find_table(db, table_name);
        if (!table || !table->table_schema || table->table_schema->num_columns != 3)
            return false;
        Index *index = table_find_index(table, index_name);
        if (!index || index != table->primary_index || !index->key || index->key->num_columns != 2 ||
            index->key->column_index_array[0] != 0 ||
            index->key->column_index_array[1] != 1) return false;
    }
    CatalogLookupResult lookup = {0};
    bool ok = catalog_scan(db->catalog, &lookup) == CATALOG_LOOKUP_SUCCESS &&
        lookup.num_records == count * 2;
    catalog_lookup_result_free(&lookup, &db->catalog->spec);
    return ok;
}

static bool delete_root_test_record(Database *db, const char *table_name,
                                    CatalogEntryType type, const char *object_name) {
    CatalogRecordInfo info = {0};
    CatalogLookupResult lookup = {0};
    snprintf(info.table_name, sizeof(info.table_name), "%s", table_name);
    snprintf(info.object_name, sizeof(info.object_name), "%s", object_name);
    info.type = type;
    bool ok = catalog_lookup_record(db->catalog, &info, &lookup) == CATALOG_LOOKUP_SUCCESS &&
        lookup.num_records == 1 && lookup.records && lookup.records[0].cell;
    if (ok) {
        ok = catalog_delete_record(db->catalog, lookup.records[0].cell) == CATALOG_SUCCESS;
    }
    catalog_lookup_result_free(&lookup, &db->catalog->spec);
    return ok && root_test_is_synchronized(db);
}

static int test_pager_set_catalog_root(void) {
    const char *pathname = "build/database_root_pager.db";
    Pager *pager = NULL;
    Catalog *catalog = NULL;
    int result = 1;
    uint32_t root = UINT32_MAX, free_page = 0;
    PageZeroMetadata before = {0}, after = {0};
    CHECK_ROOT(unlink(pathname) == 0 || errno == ENOENT);
    pager = pager_open(pathname);
    CHECK_ROOT(pager != NULL);
    catalog = catalog_create(pager, &root);
    CHECK_ROOT(catalog != NULL);
    CHECK_ROOT(pager_allocate_page(pager, &free_page));
    CHECK_ROOT(pager_release_page(pager, free_page));
    CHECK_ROOT(read_root_test_superblock(pager, &before));
    CHECK_ROOT(before.catalog_root == UINT32_MAX); /* Not yet published. */
    CHECK_ROOT(before.free_list_head == free_page);
    CHECK_ROOT(pager_set_catalog_root(pager, root));
    CHECK_ROOT(read_root_test_superblock(pager, &after));
    CHECK_ROOT(after.catalog_root == root);
    CHECK_ROOT(after.free_list_head == before.free_list_head);
    CHECK_ROOT(after.version == before.version && after.page_size == before.page_size);
    CHECK_ROOT(memcmp(after.magic, before.magic, sizeof(before.magic)) == 0);
    Page *superblock = pager_get_page(pager, SUPERBLOCK_PAGE_NUM);
    CHECK_ROOT(superblock != NULL);
    CHECK_ROOT(pager_flush_page(pager, SUPERBLOCK_PAGE_NUM));
    CHECK_ROOT(!superblock->is_dirty);
    CHECK_ROOT(pager_set_catalog_root(pager, root)); /* Idempotent. */
    CHECK_ROOT(!superblock->is_dirty);
    CHECK_ROOT(!pager_set_catalog_root(NULL, root));
    CHECK_ROOT(!pager_set_catalog_root(pager, SUPERBLOCK_PAGE_NUM));
    CHECK_ROOT(!pager_set_catalog_root(pager, UINT32_MAX));
    CHECK_ROOT(!pager_set_catalog_root(pager, pager->num_pages));
    CHECK_ROOT(!pager_set_catalog_root(pager, free_page));
    CHECK_ROOT(read_root_test_superblock(pager, &after));
    CHECK_ROOT(after.catalog_root == root && after.free_list_head == before.free_list_head);
    catalog_free(catalog); catalog = NULL;
    bool closed = pager_close(pager); pager = NULL;
    CHECK_ROOT(closed);
    pager = pager_open(pathname);
    CHECK_ROOT(pager != NULL && read_root_test_superblock(pager, &after));
    CHECK_ROOT(after.catalog_root == root && after.free_list_head == before.free_list_head);
    result = 0;
cleanup:
    if (catalog) catalog_free(catalog);
    if (pager && !pager_close(pager)) result = 1;
    if (unlink(pathname) < 0 && errno != ENOENT) result = 1;
    return result;
}

static int test_database_catalog_root_split_persistence(void) {
    const char *pathname = "build/database_root_split.db";
    Database *db = NULL;
    int result = 1;
    CHECK_ROOT(unlink(pathname) == 0 || errno == ENOENT);
    db = database_open(pathname);
    CHECK_ROOT(root_test_is_synchronized(db));
    uint32_t initial_root = db->catalog->btree->root_page_num;
    CHECK_ROOT(fill_root_test_database(db));
    uint32_t root = db->catalog->btree->root_page_num;
    CHECK_ROOT(root != initial_root); /* Must actually split. */
    CHECK_ROOT(root_test_is_synchronized(db)); /* Before close. */
    CHECK_ROOT(check_root_test_tables(db, ROOT_TEST_TABLES));
    for (uint32_t i = 0; i < 3; i++) {
        bool closed = database_close(db); db = NULL;
        CHECK_ROOT(closed);
        db = database_open(pathname);
        CHECK_ROOT(root_test_is_synchronized(db));
        CHECK_ROOT(db->catalog->btree->root_page_num == root);
        CHECK_ROOT(check_root_test_tables(db, ROOT_TEST_TABLES));
    }
    bool closed = database_close(db); db = NULL;
    CHECK_ROOT(closed);
    result = 0;
cleanup:
    if (db) database_free(db);
    if (unlink(pathname) < 0 && errno != ENOENT) result = 1;
    return result;
}

static int test_database_catalog_root_shrink_persistence(void) {
    const char *pathname = "build/database_root_shrink.db";
    Database *db = NULL;
    int result = 1;
    CHECK_ROOT(unlink(pathname) == 0 || errno == ENOENT);
    db = database_open(pathname);
    CHECK_ROOT(root_test_is_synchronized(db));
    uint32_t initial_root = db->catalog->btree->root_page_num;
    CHECK_ROOT(fill_root_test_database(db));
    uint32_t split_root = db->catalog->btree->root_page_num;
    CHECK_ROOT(split_root != initial_root);
    uint32_t remaining = ROOT_TEST_TABLES;
    /* Delete complete table/index pairs, preserving a consistent registry.
     * Physical table/index pages are intentionally not dropped: this fixture
     * isolates catalog deletion, and the temporary file is discarded. */
    while (remaining > 1 && db->catalog->btree->root_page_num == split_root) {
        char table_name[64], index_name[64];
        snprintf(table_name, sizeof(table_name), "table%02u", remaining - 1);
        snprintf(index_name, sizeof(index_name), "index%02u", remaining - 1);
        CHECK_ROOT(delete_root_test_record(db, table_name, CATALOG_INDEX, index_name));
        CHECK_ROOT(delete_root_test_record(db, table_name, CATALOG_TABLE, ""));
        CHECK_ROOT(database_remove_table(db, table_name));
        remaining--;
    }
    uint32_t root = db->catalog->btree->root_page_num;
    CHECK_ROOT(root != split_root); /* Must actually collapse. */
    CHECK_ROOT(is_page_free(db->pager, split_root) == PAGE_IS_FREE);
    CHECK_ROOT(root_test_is_synchronized(db));
    CHECK_ROOT(check_root_test_tables(db, remaining));
    bool closed = database_close(db); db = NULL;
    CHECK_ROOT(closed);
    db = database_open(pathname);
    CHECK_ROOT(root_test_is_synchronized(db));
    CHECK_ROOT(db->catalog->btree->root_page_num == root);
    CHECK_ROOT(check_root_test_tables(db, remaining));
    closed = database_close(db); db = NULL;
    CHECK_ROOT(closed);
    result = 0;
cleanup:
    if (db) database_free(db);
    if (unlink(pathname) < 0 && errno != ENOENT) result = 1;
    return result;
}

/* Deliberately stale the superblock to exercise the final close safeguard,
 * independently of immediate synchronization in catalog_insert_record(). */
static int test_database_close_resynchronizes_catalog_root(void) {
    const char *pathname = "build/database_root_close_repair.db";
    Database *db = NULL;
    int result = 1;
    CHECK_ROOT(unlink(pathname) == 0 || errno == ENOENT);
    db = database_open(pathname);
    CHECK_ROOT(root_test_is_synchronized(db));
    uint32_t initial_root = db->catalog->btree->root_page_num;
    CHECK_ROOT(fill_root_test_database(db));
    uint32_t root = db->catalog->btree->root_page_num;
    CHECK_ROOT(root != initial_root);
    /* The former root remains a live child page after splitting. */
    CHECK_ROOT(pager_set_catalog_root(db->pager, initial_root));
    CHECK_ROOT(!root_test_is_synchronized(db));
    bool closed = database_close(db); db = NULL;
    CHECK_ROOT(closed);
    db = database_open(pathname);
    CHECK_ROOT(root_test_is_synchronized(db));
    CHECK_ROOT(db->catalog->btree->root_page_num == root);
    CHECK_ROOT(check_root_test_tables(db, ROOT_TEST_TABLES));
    closed = database_close(db); db = NULL;
    CHECK_ROOT(closed);
    result = 0;
cleanup:
    if (db) database_free(db);
    if (unlink(pathname) < 0 && errno != ENOENT) result = 1;
    return result;
}

static int test_database_free_partial_initialization(void) {
    database_free(NULL);
    Database *db = calloc(1, sizeof(*db));
    if (!db) return 1;
    database_free(db);
    db = calloc(1, sizeof(*db));
    if (!db) return 1;
    db->tables = calloc(MAX_TABLES, sizeof(*db->tables));
    if (!db->tables) { database_free(db); return 1; }
    database_free(db);
    return 0;
}

static int test_database_close_invalid_state(void) {
    Database *db = calloc(1, sizeof(*db));
    if (!db) return 1;
    /* Non-NULL pointer is consumed even when closing fails. */
    return database_close(db) ? 1 : 0;
}

#undef ROOT_TEST_TABLES
#undef CHECK_ROOT

/* ---------- Physical statistics persistence integration tests ---------- */
#define CHECK_STATS(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #condition); \
        goto cleanup; \
    } \
} while (0)

/* Independent expected contents, never populated from table statistics. */
typedef struct statistics_test_row {
    bool present;
    int32_t id;
    const char *email;
    bool age_is_null;
    int32_t age;
} StatisticsTestRow;

#define STATISTICS_TEST_ROWS 5u

static Row *create_statistics_test_row(const StatisticsTestRow *expected) {
    Row *row = calloc(1, sizeof(*row));
    if (!row) return NULL;
    row->n_columns = 3;
    row->values = calloc(row->n_columns, sizeof(*row->values));
    if (!row->values) { row_free(row); return NULL; }
    row->values[0] = value_create(INTEGER, &expected->id);
    row->values[1] = value_create(TEXT, expected->email);
    row->values[2] = expected->age_is_null ? value_create_null(INTEGER) :
        value_create(INTEGER, &expected->age);
    if (!row->values[0] || !row->values[1] || !row->values[2]) {
        row_free(row);
        return NULL;
    }
    return row;
}

static bool statistics_insert_catalog_record(Catalog *catalog, CatalogRecordInfo *info) {
    BTreeCellContents cell = {0};
    CatalogStatus status = catalog_create_record(catalog, info, &cell);
    if (status == CATALOG_SUCCESS) status = catalog_insert_record(catalog, &cell);
    btree_cell_contents_free(&cell, &catalog->spec);
    return status == CATALOG_SUCCESS;
}

/* Use the physical table fixture's schema, including the unique secondary index.
 * database_open() owns the pager and catalog; do not create a second catalog. */
static bool create_statistics_test_table(Database *db) {
    Column id = {.name = "id", .type = INTEGER};
    Column email = {.name = "email", .type = TEXT};
    Column age = {.name = "age", .type = INTEGER};
    Column *columns[] = {&id, &email, &age};
    uint32_t primary_columns[] = {0}, unique_columns[] = {1};
    Constraint *primary = constraint_create_primary_key("pk_users", primary_columns, 1);
    Constraint *unique = constraint_create_unique("uq_users_email", unique_columns, 1);
    Constraint *not_null = constraint_create_not_null("nn_users_email", 1);
    Schema *schema = NULL;
    Table *table = NULL;
    bool registered = false, ok = false;
    if (!primary || !unique || !not_null) goto cleanup;
    Constraint *constraints[] = {primary, unique, not_null};
    schema = schema_create(columns, constraints, 3, 3);
    if (!schema) goto cleanup;
    table = table_create("users", schema, db->pager);
    if (!table || !table->primary_index || table->total_secondary_indexes != 1 ||
        !table->secondary_indexes[0]) goto cleanup;
    if (!database_add_table(db, table)) goto cleanup;
    registered = true;

    CatalogRecordInfo info = {0};
    strcpy(info.table_name, table->name);
    info.type = CATALOG_INDEX;
    Index *indexes[] = {table->primary_index, table->secondary_indexes[0]};
    for (uint32_t i = 0; i < 2; i++) {
        strcpy(info.object_name, indexes[i]->name);
        info.root_page_num = indexes[i]->root_page_num;
        info.object.index = indexes[i];
        if (!statistics_insert_catalog_record(db->catalog, &info)) goto cleanup;
    }
    memset(info.object_name, 0, sizeof(info.object_name));
    info.type = CATALOG_TABLE;
    info.root_page_num = table->primary_index->root_page_num;
    info.object.table = table;
    ok = statistics_insert_catalog_record(db->catalog, &info);
cleanup:
    if (table && !registered) table_free(table);
    if (schema) schema_free(schema);
    if (primary) constraint_free(primary);
    if (unique) constraint_free(unique);
    if (not_null) constraint_free(not_null);
    /* On failure, the caller discards the temporary database. */
    return ok;
}

static bool statistics_row_matches(const Row *row, const StatisticsTestRow *expected) {
    if (!row || row->is_deleted || row->n_columns != 3 || !row->values ||
        !row->values[0] || !row->values[1] || !row->values[2]) return false;
    const Value *id = row->values[0], *email = row->values[1], *age = row->values[2];
    return id->type == INTEGER && !id->null_val && id->value.int32_val == expected->id &&
        email->type == TEXT && !email->null_val && email->value.text_val &&
        strcmp(email->value.text_val, expected->email) == 0 &&
        age->type == INTEGER && age->null_val == expected->age_is_null &&
        (age->null_val || age->value.int32_val == expected->age);
}

/* Validate exact counters and independently scan physical primary and secondary
 * index contents. The seen arrays detect duplicates and missing rows. */
static bool verify_statistics_test_table(Database *db, const StatisticsTestRow *expected) {
    TableRowResult scan = {0};
    IndexRangeResult secondary = {0};
    bool ok = false;
    uint32_t rows = 0, nulls[3] = {0}, actual_nulls[3] = {0};
    bool seen[STATISTICS_TEST_ROWS] = {0}, secondary_seen[STATISTICS_TEST_ROWS] = {0};
    Table *table = database_find_table(db, "users");
    CHECK_STATS(db->table_count == 1 && table && table->is_materialized && !table->is_deleted);
    CHECK_STATS(table->table_schema && table->table_schema->num_columns == 3 &&
        table->table_schema->columns && table->primary_index && table->secondary_indexes &&
        table->total_secondary_indexes == 1 && table->secondary_indexes[0]);
    CHECK_STATS(strcmp(table->primary_index->name, "pk_users") == 0);
    CHECK_STATS(strcmp(table->secondary_indexes[0]->name, "uq_users_email") == 0);
    for (uint32_t i = 0; i < STATISTICS_TEST_ROWS; i++) {
        if (expected[i].present) { rows++; nulls[2] += expected[i].age_is_null; }
    }
    CHECK_STATS(table->row_count == rows);
    const char *names[] = {"id", "email", "age"};
    for (uint32_t i = 0; i < 3; i++) {
        Column *column = table->table_schema->columns[i];
        CHECK_STATS(column && strcmp(column->name, names[i]) == 0);
        CHECK_STATS(column->null_rows == nulls[i]);
        CHECK_STATS(column->non_null_rows == rows - nulls[i]);
        CHECK_STATS((uint64_t)column->non_null_rows + column->null_rows == table->row_count);
    }
    CHECK_STATS(table_scan(table, db->pager, &scan) == TABLE_LOOKUP_SUCCESS);
    CHECK_STATS(scan.count == rows);
    for (uint32_t i = 0; i < scan.count; i++) {
        Row *row = scan.rows[i];
        uint32_t j = 0;
        for (; j < STATISTICS_TEST_ROWS; j++) {
            if (expected[j].present && statistics_row_matches(row, &expected[j])) break;
        }
        CHECK_STATS(j < STATISTICS_TEST_ROWS && !seen[j]);
        seen[j] = true;
        for (uint32_t c = 0; c < 3; c++) actual_nulls[c] += row->values[c]->null_val;
    }
    for (uint32_t c = 0; c < 3; c++) CHECK_STATS(actual_nulls[c] == nulls[c]);
    IndexLookupStatus status = index_scan(table->secondary_indexes[0], db->pager,
        table->table_schema, &secondary);
    CHECK_STATS(status == INDEX_LOOKUP_SUCCESS || (rows == 0 && status == INDEX_LOOKUP_NOT_FOUND));
    CHECK_STATS(secondary.count == rows);
    for (uint32_t i = 0; i < secondary.count; i++) {
        uint32_t j = 0;
        for (; j < STATISTICS_TEST_ROWS; j++) {
            if (expected[j].present && statistics_row_matches(secondary.entries[i].row, &expected[j])) break;
        }
        CHECK_STATS(j < STATISTICS_TEST_ROWS && !secondary_seen[j]);
        secondary_seen[j] = true;
    }
    for (uint32_t i = 0; i < STATISTICS_TEST_ROWS; i++) {
        CHECK_STATS(seen[i] == expected[i].present && secondary_seen[i] == expected[i].present);
    }
    ok = true;
cleanup:
    table_row_result_free(&scan);
    index_range_result_free(&secondary);
    return ok;
}

static bool statistics_insert_row(Database *db, StatisticsTestRow *expected) {
    Table *table = database_find_table(db, "users");
    Row *row = create_statistics_test_row(expected);
    EvaluationContext context = {.db = db};
    bool ok = table && row && table_insert_entry(table, db->pager, row, &context) == TABLE_MUTATION_SUCCESS;
    if (row) row_free(row);
    if (ok) expected->present = true;
    return ok;
}

static bool statistics_delete_row(Database *db, StatisticsTestRow *expected) {
    if (!expected->present) return false;
    Table *table = database_find_table(db, "users");
    Row *row = create_statistics_test_row(expected);
    EvaluationContext context = {.db = db};
    bool ok = table && row && table_delete_entry(table, db->pager, row, &context) == TABLE_MUTATION_SUCCESS;
    if (row) row_free(row);
    if (ok) expected->present = false;
    return ok;
}

static bool statistics_update_row(Database *db, StatisticsTestRow *expected,
    bool age_is_null, int32_t age, const char *email) {
    if (!expected->present) return false;
    StatisticsTestRow replacement = *expected;
    replacement.age_is_null = age_is_null;
    replacement.age = age;
    replacement.email = email;
    Row *old_row = create_statistics_test_row(expected);
    Row *new_row = create_statistics_test_row(&replacement);
    Table *table = database_find_table(db, "users");
    EvaluationContext context = {.db = db};
    bool ok = table && old_row && new_row &&
        table_update_entry(table, db->pager, old_row, new_row, &context) == TABLE_MUTATION_SUCCESS;
    if (old_row) row_free(old_row);
    if (new_row) row_free(new_row);
    if (ok) *expected = replacement;
    return ok;
}

static bool statistics_truncate_table(Database *db, StatisticsTestRow *expected) {
    Table *table = database_find_table(db, "users");
    if (!table || !table_truncate(table, db->pager)) return false;
    for (uint32_t i = 0; i < STATISTICS_TEST_ROWS; i++) expected[i].present = false;
    return true;
}

/* Close consumes the Database even on failure. Never retain Table/Index pointers
 * or EvaluationContext objects across this boundary. */
static bool statistics_reopen(Database **db, const char *pathname, const StatisticsTestRow *expected) {
    if (!verify_statistics_test_table(*db, expected)) return false;
    bool closed = database_close(*db);
    *db = NULL;
    if (!closed) return false;
    *db = database_open(pathname);
    return *db && verify_statistics_test_table(*db, expected);
}

typedef enum statistics_test_kind {
    STATISTICS_INSERT, STATISTICS_DELETE, STATISTICS_UPDATE,
    STATISTICS_TRUNCATE, STATISTICS_MULTIPLE_REOPENS
} StatisticsTestKind;

static int run_statistics_persistence_test(const char *pathname, StatisticsTestKind kind) {
    Database *db = NULL;
    int result = 1;
    StatisticsTestRow expected[STATISTICS_TEST_ROWS] = {
        {false, 1, "alice@example.com", false, 25},
        {false, 2, "bob@example.com", true, 0},
        {false, 3, "charlie@example.com", false, 30},
        {false, 4, "david@example.com", true, 0},
        {false, 5, "eve@example.com", false, 35}
    };
    CHECK_STATS(unlink(pathname) == 0 || errno == ENOENT);
    db = database_open(pathname);
    CHECK_STATS(db != NULL);
    CHECK_STATS(create_statistics_test_table(db));
    CHECK_STATS(verify_statistics_test_table(db, expected));
    for (uint32_t i = 0; i < STATISTICS_TEST_ROWS; i++) {
        CHECK_STATS(statistics_insert_row(db, &expected[i]));
        CHECK_STATS(verify_statistics_test_table(db, expected));
    }
    /* Seeded state: 5 rows, 3 non-NULL ages, 2 NULL ages. */
    CHECK_STATS(statistics_reopen(&db, pathname, expected));
    switch (kind) {
        case STATISTICS_INSERT:
            break;
        case STATISTICS_DELETE:
            /* Delete one NULL and one non-NULL age in separate sessions. */
            CHECK_STATS(statistics_delete_row(db, &expected[1]));
            CHECK_STATS(statistics_reopen(&db, pathname, expected));
            CHECK_STATS(statistics_delete_row(db, &expected[2]));
            CHECK_STATS(statistics_reopen(&db, pathname, expected));
            break;
        case STATISTICS_UPDATE:
            /* Persist and independently verify every NULL transition. */
            CHECK_STATS(statistics_update_row(db, &expected[1], false, 40, expected[1].email));
            CHECK_STATS(statistics_reopen(&db, pathname, expected));
            CHECK_STATS(statistics_update_row(db, &expected[0], true, 0, expected[0].email));
            CHECK_STATS(statistics_reopen(&db, pathname, expected));
            CHECK_STATS(statistics_update_row(db, &expected[2], false, 31, expected[2].email));
            CHECK_STATS(statistics_reopen(&db, pathname, expected));
            /* Change email too, so NULL -> NULL is a real physical update. */
            CHECK_STATS(statistics_update_row(db, &expected[3], true, 0, "david.new@example.com"));
            CHECK_STATS(statistics_reopen(&db, pathname, expected));
            break;
        case STATISTICS_TRUNCATE:
            CHECK_STATS(statistics_truncate_table(db, expected));
            CHECK_STATS(statistics_reopen(&db, pathname, expected));
            break;
        case STATISTICS_MULTIPLE_REOPENS:
            CHECK_STATS(statistics_delete_row(db, &expected[1]));
            CHECK_STATS(statistics_reopen(&db, pathname, expected));
            CHECK_STATS(statistics_update_row(db, &expected[3], false, 40, expected[3].email));
            CHECK_STATS(statistics_reopen(&db, pathname, expected));
            CHECK_STATS(statistics_truncate_table(db, expected));
            CHECK_STATS(statistics_reopen(&db, pathname, expected));
            /* Reuse the truncated table to verify counters restart at zero. */
            CHECK_STATS(statistics_insert_row(db, &expected[1]));
            CHECK_STATS(statistics_reopen(&db, pathname, expected));
            break;
        default:
            goto cleanup;
    }
    bool closed = database_close(db);
    db = NULL;
    CHECK_STATS(closed);
    result = 0;
cleanup:
    if (db) database_free(db);
    if (unlink(pathname) < 0 && errno != ENOENT) result = 1;
    return result;
}

static int test_database_insert_statistics_persistence(void) {
    return run_statistics_persistence_test("build/database_stats_insert.db", STATISTICS_INSERT);
}
static int test_database_delete_statistics_persistence(void) {
    return run_statistics_persistence_test("build/database_stats_delete.db", STATISTICS_DELETE);
}
static int test_database_update_statistics_persistence(void) {
    return run_statistics_persistence_test("build/database_stats_update.db", STATISTICS_UPDATE);
}
static int test_database_truncate_statistics_persistence(void) {
    return run_statistics_persistence_test("build/database_stats_truncate.db", STATISTICS_TRUNCATE);
}
static int test_database_statistics_multiple_reopens(void) {
    return run_statistics_persistence_test("build/database_stats_sessions.db", STATISTICS_MULTIPLE_REOPENS);
}
#undef STATISTICS_TEST_ROWS
#undef CHECK_STATS

/* ---------- Logging Helper ---------- */

void generate_output(int result, int test_num, char *test_desc) {
    int space = 40 - (int) strlen(test_desc);
    char *result_str = result == 0 ? "SUCCESS" : "ERROR";

    printf("TEST[%d]: %s - %*s\n", test_num, test_desc, space, result_str);
}

int main(int argc, char *argv[]) {
    int result;
    int failed = 0;

    result = unlink("build/database_db1_1.db");
    if (result < 0) { if (errno != ENOENT) { return 1; } }
    result = unlink("build/database_db1_2.db");
    if (result < 0) { if (errno != ENOENT) { return 1; } }
    result = unlink("build/database_db2_1.db");
    if (result < 0) { if (errno != ENOENT) { return 1; } }
    result = unlink("build/database_db2_2.db");
    if (result < 0) { if (errno != ENOENT) { return 1; } }
    result = unlink("build/database_db2_3.db");
    if (result < 0) { if (errno != ENOENT) { return 1; } }
    result = unlink("build/database_db3_1.db");
    if (result < 0) { if (errno != ENOENT) { return 1; } }

    result = test_empty_database_open();
    generate_output(result, 0, "test_empty_database_open");
    failed |= (result != 0);
    result = test_invalid_database_open();
    generate_output(result, 1, "test_invalid_database_open");
    failed |= (result != 0);
    result = test_empty_database_close();
    generate_output(result, 2, "test_empty_database_close");
    failed |= (result != 0);
    result = test_database_close();
    generate_output(result, 3, "test_database_close");
    failed |= (result != 0);
    result = test_invalid_database_close();
    generate_output(result, 4, "test_invalid_database_close");
    failed |= (result != 0);
    result = test_metadata_reconstruction_and_metadata_page_update();
    generate_output(result, 5, "test_metadata_reconstruction_and_metadata_page_update");
    failed |= (result != 0);
    result = test_empty_database_reopen();
    generate_output(result, 6, "test_empty_database_reopen");
    failed |= (result != 0);
    result = test_database_metadata_growth_after_reopen();
    generate_output(result, 7, "test_database_metadata_growth_after_reopen");
    failed |= (result != 0);
    result = test_database_metadata_shrink_after_reopen();
    generate_output(result, 8, "test_database_metadata_shrink_after_reopen");
    failed |= (result != 0);
    
    result = test_pager_set_catalog_root();
    generate_output(result, 9, "test_pager_set_catalog_root");
    failed |= (result != 0);
    result = test_database_catalog_root_split_persistence();
    generate_output(result, 10, "test_database_catalog_root_split_persistence");
    failed |= (result != 0);
    result = test_database_catalog_root_shrink_persistence();
    generate_output(result, 11, "test_database_catalog_root_shrink_persistence");
    failed |= (result != 0);
    result = test_database_close_resynchronizes_catalog_root();
    generate_output(result, 12, "test_database_close_resynchronizes_catalog_root");
    failed |= (result != 0);
    result = test_database_free_partial_initialization();
    generate_output(result, 13, "test_database_free_partial_initialization");
    failed |= (result != 0);
    result = test_database_close_invalid_state();
    generate_output(result, 14, "test_database_close_invalid_state");
    failed |= (result != 0);

    result = test_database_insert_statistics_persistence();
    generate_output(result, 15, "test_database_insert_statistics_persistence");
    failed |= (result != 0);
    result = test_database_delete_statistics_persistence();
    generate_output(result, 16, "test_database_delete_statistics_persistence");
    failed |= (result != 0);
    result = test_database_update_statistics_persistence();
    generate_output(result, 17, "test_database_update_statistics_persistence");
    failed |= (result != 0);
    result = test_database_truncate_statistics_persistence();
    generate_output(result, 18, "test_database_truncate_statistics_persistence");
    failed |= (result != 0);
    result = test_database_statistics_multiple_reopens();
    generate_output(result, 19, "test_database_statistics_multiple_reopens");
    failed |= (result != 0);

    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
