#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../include/catalog.h"
#include "../../include/btree.h"
#include "../src/btree/btree_utils.h"
#include "../../include/data_types.h"
#include "../../include/pager.h"
#include "../../include/page.h"
#include "../../include/serialize.h"
#include "../../include/index.h"
#include "../src/data_types/data_types_utils.h"
#include "catalog_utils.h"
#include "../pager/pager_utils.h"

/* Create Catalog Key from CatalogRecordInfo.
 *
 * table_name: CHAR(64)
 * object_type: UNSIGNED_INTEGER
 * object_name: CHAR(64). */
bool create_catalog_key(CatalogRecordInfo *record_info, Value ***key) {
    if (!catalog_validate_record_key(record_info) || !key) {
        return false;
    }

    *key = (Value **) calloc(CATALOG_KEY_COUNT, sizeof(Value *));
    if (!(*key)) {
        *key = NULL;
        return false;
    }

    char_n_t table_name = { .n = 64, .string = strdup(record_info->table_name) };
    if (!table_name.string) {
        value_free_array(*key, CATALOG_KEY_COUNT);
        *key = NULL;
        return false;
    }

    (*key)[0] = value_create(CHAR, &table_name);
    free(table_name.string);
    if (!(*key)[0]) {
        value_free_array(*key, CATALOG_KEY_COUNT);
        *key = NULL;
        return false;
    }
    
    uint32_t object_type = (uint32_t) record_info->type;
    (*key)[1] = value_create(UNSIGNED_INTEGER, &object_type);
    if (!(*key)[1]) {
        value_free_array(*key, CATALOG_KEY_COUNT);
        *key = NULL;
        return false;
    }

    char_n_t object_name = { .n = 64, .string = strdup(record_info->object_name) };

    if (!object_name.string) {
        value_free_array(*key, CATALOG_KEY_COUNT);
        *key = NULL;
        return false;
    }

    (*key)[2] = value_create(CHAR, &object_name);
    free(object_name.string);

    if (!(*key)[2]) {
        value_free_array(*key, CATALOG_KEY_COUNT);
        *key = NULL;
        return false;
    }

    return true;
}

/* Validate the canonical key of a catalog record. */
bool catalog_validate_record_key(const CatalogRecordInfo *record_info) {
    if (!record_info) {
        return false;
    }

    if (record_info->type != CATALOG_TABLE && record_info->type != CATALOG_INDEX) {
        return false;
    }

    if (record_info->table_name[0] == '\0') {
        return false;
    }

    // Both names must be null-terminated
    if (!memchr(record_info->table_name, '\0', sizeof(record_info->table_name)) ||
        !memchr(record_info->object_name, '\0', sizeof(record_info->object_name))) {
        return false;
    }

    switch (record_info->type) {
        case CATALOG_TABLE:
            return record_info->object_name[0] == '\0';

        case CATALOG_INDEX:
            return record_info->object_name[0] != '\0';

        default:
            return false;
    }
}

/* Validate the canonical key of a catalog cell. */
bool catalog_validate_cell_key(const BTreeCellContents *cell) {
    if (!cell ||
        cell->num_keys != CATALOG_KEY_COUNT || cell->key_size != CATALOG_KEY_SIZE ||
        !cell->keys || !cell->keys[0] || !cell->keys[1] || !cell->keys[2]) {
        return false;
    }

    const Value *table_name = cell->keys[0];
    const Value *object_type = cell->keys[1];
    const Value *object_name = cell->keys[2];

    // Catalog key components must never be NULL
    if (table_name->null_val || object_type->null_val || object_name->null_val) {
        return false;
    }

    // Validate the component data types
    if (table_name->type != CHAR ||
        object_type->type != UNSIGNED_INTEGER ||
        object_name->type != CHAR) {
        return false;
    }

    if (!table_name->value.char_val.string || !object_name->value.char_val.string ||
        table_name->value.char_val.n > 64 || object_name->value.char_val.n > 64) {
        return false;
    }

    if (table_name->value.char_val.string[0] == '\0' ||
        strlen(table_name->value.char_val.string) >= 64 ||
        strlen(object_name->value.char_val.string) >= 64) {
        return false;
    }

    switch (object_type->value.uint32_val) {
        case CATALOG_TABLE:
            return object_name->value.char_val.string[0] == '\0';

        case CATALOG_INDEX:
            return object_name->value.char_val.string[0] != '\0';

        default:
            return false;
    }
}

/* Validate the structure and identity of a catalog leaf cell. */
bool catalog_validate_leaf_cell(const BTreeCellContents *cell) {
    if (!catalog_validate_cell_key(cell) || cell->type != BTREE_LEAF_NODE || 
        cell->cell_size != CATALOG_CELL_SIZE || !cell->BTreePayload.catalog) {
        return false;
    }

    const CatalogPayload *payload = cell->BTreePayload.catalog;

    if (payload->type != CATALOG_TABLE && payload->type != CATALOG_INDEX) {
        return false;
    }

    if ((uint32_t) payload->type != cell->keys[1]->value.uint32_val) {
        return false;
    }

    if (!payload->root_page_num || !payload->metadata_page_num) {
        return false;
    }

    return true;
}

/* Returns Table's/Index's serialized metadata size. */
size_t get_catalog_payload_serialized_size(CatalogRecordInfo *record_info) {
    if (!catalog_validate_record_key(record_info) || !record_info->root_page_num) {
        return 0;
    }
    switch (record_info->type) {
        case CATALOG_TABLE:
            return serialized_table_metadata_size(record_info->object.table);
        case CATALOG_INDEX:
            return serialized_index_metadata_size(record_info->object.index);
        default:
            fprintf(stderr, "catalog_create_metadata_page: Catalog Record Info does not match.\n");
            return 0;
    }
}

/* Persist Catalog payload. (Table/Index metadata). */
bool persist_catalog_payload(CatalogRecordInfo *record_info, uint8_t **write_offset) {
    if (!catalog_validate_record_key(record_info) || !record_info->root_page_num) {
        return false;
    }

    if (!write_offset || !(*write_offset)) {
        return false;
    }

    switch (record_info->type) {
        case CATALOG_TABLE:
            if (!serialize_table_metadata(write_offset, record_info->object.table)) {
                return false;
            }
            break;
        case CATALOG_INDEX:
            if (!serialize_index_metadata(write_offset, record_info->object.index)) {
                return false;
            }
            break;
        default:
            fprintf(stderr, "catalog_persist_metadata_page: Catalog Entry Type does not match.\n");
            return false;
    }

    return true;
}

/* Deserialize Catalog Payload. (Table/Index metadata). */
bool read_catalog_payload(EncodingByteReader *reader, CatalogRecordInfo *record_info,
    const BTreeCellContents *catalog_cell) {
    if (!reader || !reader->src) {
        return false;
    }

    if (!catalog_validate_record_key(record_info) || !record_info->root_page_num) {
        return false;
    }

    if (!catalog_validate_leaf_cell(catalog_cell)) {
        return false;
    }

    // Ensure the requested record and actual cell agree
    if (record_info->type != catalog_cell->BTreePayload.catalog->type ||
        strcmp(record_info->table_name, catalog_cell->keys[0]->value.char_val.string) != 0 ||
        strcmp(record_info->object_name, catalog_cell->keys[2]->value.char_val.string) != 0) {
        return false;
    }

    switch (record_info->type) {
        case CATALOG_TABLE:
            if (record_info->object.table) {
                return false;
            }

            return deserialize_table_metadata(reader, catalog_cell, &record_info->object.table);

        case CATALOG_INDEX:
            if (record_info->object.index) {
                return false;
            }

            return deserialize_index_metadata(reader, catalog_cell, &record_info->object.index);

        default:
            return false;
    }
}

/* BTree → Catalog Status. */
CatalogStatus btree_to_catalog_status(BTreeStatus status) {
    switch (status) {
        case BTREE_SUCCESS:
            return CATALOG_SUCCESS;

        case BTREE_DUPLICATE_KEY:
            return CATALOG_DUPLICATE_KEY;

        case BTREE_NOT_FOUND:
            return CATALOG_NOT_FOUND;

        case BTREE_INVALID_ARGUMENTS:
            return CATALOG_INVALID_ARGUMENTS;

        case BTREE_ERROR:
        case BTREE_CORRUPT_PAGE:
        case BTREE_INVALID_PAGE:
        case BTREE_FREE_PAGE:
        case BTREE_NEEDS_SPLIT:
        case BTREE_NODE_UNDERFLOW:
        case BTREE_UNDERFLOW_UNRESOLVED:
        case BTREE_NEEDS_MERGE:
            return CATALOG_ERROR;

        default:
            return CATALOG_ERROR;
    }
}

/* BTree → Catalog Lookup Status. */
CatalogLookupStatus btree_to_catalog_lookup_status(BTreeStatus status) {
    switch (status) {
        case BTREE_SUCCESS:
            return CATALOG_LOOKUP_SUCCESS;

        case BTREE_NOT_FOUND:
            return CATALOG_LOOKUP_NOT_FOUND;

        case BTREE_INVALID_ARGUMENTS:
            return CATALOG_LOOKUP_INVALID_ARGUMENTS;

        default:
            return CATALOG_LOOKUP_ERROR;
    }
}

/* Check if page number is contained in CatalogMetadataPages. */
bool is_page_in_metadata_pages(CatalogMetadataPages *metadata_pages, uint32_t page_num) {
    if (!metadata_pages || !metadata_pages->num_pages || page_num >= MAX_PAGES) {
        return false;
    }

    for (uint32_t i = 0; i < metadata_pages->num_pages; i++) {
        if (!metadata_pages->pages[i]) {
            return false;
        }

        if (metadata_pages->pages[i]->page_num == page_num) {
            return true;
        } 
    }

    return false;
}

/* Calculate the number of metadata pages required. */
bool get_required_metadata_pages(size_t serialized_size, uint32_t *num_pages) {
    if (!serialized_size || !num_pages) {
        return false;
    }

    size_t required = serialized_size / METADATA_PAGE_PAYLOAD_SIZE;

    if (serialized_size % METADATA_PAGE_PAYLOAD_SIZE != 0) {
        required++;
    }

    if (required >= MAX_PAGES) {
        return false;
    }

    *num_pages = (uint32_t) required;
    
    return true;
}

/* Visit a list of metadata pages and store them in a CatalogMetadataPages struct. */
bool visit_metadata_pages(Pager *pager, uint32_t metadata_page_num, CatalogMetadataPages *metadata_pages) {
    if (!pager || 
        !metadata_pages || metadata_pages->num_pages != 0 || 
        !metadata_page_num || 
        metadata_page_num >= pager->num_pages || 
        metadata_page_num >= MAX_PAGES) {
        return false;
    }

    uint32_t page_num = metadata_page_num;

    while (page_num != 0) {
        if (page_num >= pager->num_pages || 
            page_num >= MAX_PAGES || 
            metadata_pages->num_pages >= MAX_PAGES) {
            goto cleanup;
        }

        // Detect cycles
        if (is_page_in_metadata_pages(metadata_pages, page_num)) {
            goto cleanup;
        }

        // Reject released pages
        if (is_page_free(pager, page_num) != PAGE_NOT_FREE) {
            goto cleanup;
        }

        Page *page = pager_get_page(pager, page_num);

        if (!page) {
            goto cleanup;
        }

        metadata_pages->pages[metadata_pages->num_pages] = page;
        metadata_pages->num_pages++;

        page_num = get_next_metadata_page_num(page);
    }

    return true;

cleanup:
    memset(metadata_pages, 0, sizeof(*metadata_pages));

    return false;
}

/* CatalogPayload metadata copy. */
CatalogPayload *catalog_payload_copy(const CatalogPayload *payload) {
    if (!payload || !payload->metadata_page_num
        || !payload->root_page_num || payload->type > CATALOG_INDEX) {
        return NULL;
    }

    CatalogPayload *copy = (CatalogPayload *) calloc(1, sizeof(CatalogPayload));
    if (!copy) {
        return NULL;
    }

    copy->root_page_num = payload->root_page_num;
    copy->type = payload->type;
    copy->metadata_page_num = payload->metadata_page_num;

    return copy;
}

/* BTreeSearchEntries to CatalogLookupResult. */
bool btree_search_entries_to_lookup_result(BTreeIndexSpec *spec, BTreeSearchEntries *search_entries,
    CatalogLookupResult *lookup_result) {
    if (!search_entries || !lookup_result || !spec) {
        return false;
    }

    if (!spec->schema || spec->payload_type != BTREE_CATALOG_PAYLOAD || 
        spec->key_size != CATALOG_KEY_SIZE || !spec->is_unique || !spec->index_key || 
        !spec->index_key->column_index_array || 
        !spec->index_key->num_columns || 
        !spec->column_types) {
        return false;
    }

    // The output result must initially be empty
    if (lookup_result->records || lookup_result->num_records) {
        return false;
    }

    // Validate search result consistency
    if (search_entries->count > search_entries->capacity
        || (search_entries->capacity && !search_entries->entries)
        || (!search_entries->capacity && search_entries->entries)) {
        return false;
    }

    // An empty search result is a valid result
    if (search_entries->count == 0) {
        return true;
    }

    // Allocate the catalog records array
    lookup_result->records = (CatalogRecord *) calloc(search_entries->count, sizeof(CatalogRecord));

    if (!lookup_result->records) {
        return false;
    }

    // Copy all B-Tree search entries
    for (uint32_t i = 0; i < search_entries->count; i++) {
        if (!catalog_validate_leaf_cell(&search_entries->entries[i].cell)) {
            catalog_lookup_result_free(lookup_result, spec);
            return false;
        }

        lookup_result->records[i].cell = 
            btree_cell_contents_copy(&search_entries->entries[i].cell, spec);

        if (!lookup_result->records[i].cell) {
            catalog_lookup_result_free(lookup_result, spec);
            return false;
        }

        lookup_result->records[i].cell_index = search_entries->entries[i].cell_index;
        lookup_result->records[i].page_num = search_entries->entries[i].page_num;

        lookup_result->num_records++;
    }

    return true;
}

/* BTreeCellContents to CatalogRecordInfo for lookup purposes. */
bool btree_cell_contents_to_catalog_record_info(BTreeIndexSpec *spec, BTreeCellContents *cell, CatalogRecordInfo *record_info) {
    if (!catalog_validate_leaf_cell(cell)) {
        return false;
    }

    if (!record_info || !spec || spec->payload_type != BTREE_CATALOG_PAYLOAD) {
        return false;
    }

    strncpy(record_info->table_name, cell->keys[0]->value.char_val.string, 64);
    record_info->table_name[63] = '\0';

    record_info->type = cell->BTreePayload.catalog->type;

    strncpy(record_info->object_name, cell->keys[2]->value.char_val.string, 64);
    record_info->object_name[63] = '\0';

    record_info->root_page_num = cell->BTreePayload.catalog->root_page_num;

    return true;
}

/* Update a catalog record's payload without deleting it. */
CatalogStatus catalog_update_record_payload(const Catalog *catalog, CatalogRecordInfo *record_info,
    const CatalogPayload *new_payload) {
    if (!catalog || !catalog->btree || !catalog->btree->pager ||
        !catalog_validate_record_key(record_info) || !new_payload) {
        return CATALOG_INVALID_ARGUMENTS;
    }

    if (new_payload->type != record_info->type || 
        !new_payload->root_page_num || !new_payload->metadata_page_num) {
        return CATALOG_INVALID_ARGUMENTS;
    }

    Pager *pager = catalog->btree->pager;
    BTreeIndexSpec *spec = (BTreeIndexSpec *) &catalog->spec;

    CatalogLookupResult lookup_result = {0};
    CatalogStatus status = CATALOG_ERROR;

    // Locate the existing catalog record
    CatalogLookupStatus lookup_status = catalog_lookup_record(catalog, record_info, &lookup_result);

    if (lookup_status != CATALOG_LOOKUP_SUCCESS) {
        status = catalog_lookup_to_catalog_status(lookup_status);
        goto cleanup;
    }

    if (lookup_result.num_records != 1 || !lookup_result.records || !lookup_result.records[0].cell) {
        goto cleanup;
    }

    CatalogRecord *record = &lookup_result.records[0];

    BTreeCellContents *cell = record->cell;

    // Validate the existing catalog cell
    if (!catalog_validate_leaf_cell(cell) ||
        cell->BTreePayload.catalog->type != new_payload->type) {
        goto cleanup;
    }

    // Obtain the physical page containing the record
    Page *page = pager_get_page(pager, record->page_num);

    if (!page) {
        goto cleanup;
    }

    BTreePage btree_page = {0};

    if (btree_page_attach_load_validate(pager, &btree_page, page, spec) != BTREE_SUCCESS) {
        goto cleanup;
    }

    if (btree_page.type != BTREE_LEAF_NODE || record->cell_index >= btree_page.cell_count) {
        goto cleanup;
    }

    // Obtain the serialized cell's location
    uint32_t cell_pointer = get_cell_pointer(page->page_data, record->cell_index);

    uint16_t cell_offset = get_cell_offset(cell_pointer);
    uint16_t cell_size = get_cell_size(cell_pointer);

    if (cell_size != CATALOG_CELL_SIZE || (size_t) cell_offset + cell_size > PAGE_SIZE) {
        goto cleanup;
    }

    // Modify the lookup result's private cell copy
    *cell->BTreePayload.catalog = *new_payload;

    // Prepare the replacement before changing the page
    uint8_t buffer[CATALOG_CELL_SIZE] = {0};

    if (!serialize_catalog_leaf_node(buffer, cell, spec)) {
        goto cleanup;
    }

    // Overwrite the existing fixed-size cell
    memcpy(page->page_data + cell_offset, buffer, CATALOG_CELL_SIZE);

    page_mark_dirty(page);

    status = CATALOG_SUCCESS;

cleanup:
    catalog_lookup_result_free(&lookup_result, spec);

    return status;
}


// Conversion from catalog lookup status to catalog status
CatalogStatus catalog_lookup_to_catalog_status(CatalogLookupStatus status) {
    switch (status) {
        case CATALOG_LOOKUP_SUCCESS:
            return CATALOG_SUCCESS;

        case CATALOG_LOOKUP_NOT_FOUND:
            return CATALOG_NOT_FOUND;

        case CATALOG_LOOKUP_INVALID_ARGUMENTS:
            return CATALOG_INVALID_ARGUMENTS;

        case CATALOG_LOOKUP_ERROR:
        default:
            return CATALOG_ERROR;
    }
}