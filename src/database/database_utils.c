#include <stdio.h>
#include <stdlib.h>
#include "../../include/database.h"
#include "../../include/catalog.h"
#include "../src/catalog/catalog_utils.h"
#include "../../include/pager.h"
#include "../../include/page.h"
#include "../../include/table.h"
#include "../../include/index.h"
#include "../src/btree/btree_utils.h"
#include "../../include/serialize.h"

/* Superblock Page Validation. */
bool validate_superblock_page(Pager *pager, PageZeroMetadata *page_zero_metadata) {
    if (!pager || !pager->num_pages || !page_zero_metadata) {
        return false;
    }

    Page *superblock_page = pager_get_page(pager, SUPERBLOCK_PAGE_NUM);
    if (!superblock_page) {
        return false;
    }
    uint8_t *read_offset = superblock_page->page_data;

    if (!deserialize_page_zero_metadata(&read_offset, page_zero_metadata)) {
        return false;
    }

    if (strcmp(page_zero_metadata->magic, DB_MAGIC_STRING)) {
        return false;
    }

    if (page_zero_metadata->version != RDBMS_VERSION) {
        return false;
    }

    if (page_zero_metadata->page_size != PAGE_SIZE) {
        return false;
    }

    return true;
}

/* Reconstruct Database from System Catalog B+Tree & metadata pages.
 *
 * Ownership:
 * - lookup_result and its cells are borrowed from the caller.
 * - Successfully reconstructed Tables become owned by the Database.
 * - Successfully attached Indexes become owned by their respective Tables.
 *
 * Failure behavior:
 * - Newly reconstructed Tables and their attached Indexes are freed.
 * - The original CatalogLookupResult remains untouched.
 */
bool reconstruct_system_catalog(Database *db, CatalogLookupResult *lookup_result) {
    if (!db || !db->pager || !db->tables || db->table_count > MAX_TABLES) {
        return false;
    }

    if (!db->catalog || !db->catalog->btree 
        || !db->catalog->btree->pager || !db->catalog->btree->root_page_num
        || !db->catalog->spec.schema || db->catalog->spec.payload_type != BTREE_CATALOG_PAYLOAD
        || db->catalog->spec.key_size != CATALOG_KEY_SIZE || !db->catalog->spec.is_unique 
        || !db->catalog->spec.index_key || !db->catalog->spec.index_key->column_index_array
        || !db->catalog->spec.index_key->num_columns || !db->catalog->spec.column_types) {
        return false;
    }

    if (!lookup_result) {
        return false;
    }

    // An empty System Catalog is valid
    if (lookup_result->num_records == 0) {
        return lookup_result->records == NULL;
    }

    if (!lookup_result->records) {
        return false;
    }

    uint32_t old_table_count = db->table_count;

    // First Pass -> Reconstruct tables
    for (uint32_t i = 0; i < lookup_result->num_records; i++) {
        BTreeCellContents *cell = lookup_result->records[i].cell;

        if (!cell || !cell->BTreePayload.catalog || 
            !cell->BTreePayload.catalog->metadata_page_num ||
            !cell->BTreePayload.catalog->root_page_num ||
            (cell->BTreePayload.catalog->type != CATALOG_TABLE &&
             cell->BTreePayload.catalog->type != CATALOG_INDEX)) {
            goto cleanup;
        }

        // Skip Index records during the first pass
        if (cell->BTreePayload.catalog->type == CATALOG_INDEX) {
            continue;
        }

        // Reconstruct CatalogRecordInfo from Catalog Cell
        CatalogRecordInfo record_info = {0};

        if (!btree_cell_contents_to_catalog_record_info(&db->catalog->spec, cell, &record_info)) {
            goto cleanup;
        }

        uint32_t metadata_page_num = cell->BTreePayload.catalog->metadata_page_num;

        CatalogStatus status = catalog_read_metadata_pages(
            db->catalog,
            cell,
            &record_info,
            metadata_page_num
        );

        if (status != CATALOG_SUCCESS) {
            goto cleanup;
        }

        Table *table = record_info.object.table;

        if (!table) {
            goto cleanup;
        }

        // Register Table in Database.
        // On success, ownership transfers to Database.
        if (!database_add_table(db, table)) {
            table_free(table);
            goto cleanup;
        }
    }

    // Second Pass -> Reconstruct indexes
    for (uint32_t i = 0; i < lookup_result->num_records; i++) {
        BTreeCellContents *cell = lookup_result->records[i].cell;

        // All Catalog Cells were validated during the first pass.
        // Skip Table records during the second pass.
        if (cell->BTreePayload.catalog->type != CATALOG_INDEX) {
            continue;
        }

        // Reconstruct CatalogRecordInfo from Catalog Cell
        CatalogRecordInfo record_info = {0};

        if (!btree_cell_contents_to_catalog_record_info(&db->catalog->spec, cell, &record_info)) {
            goto cleanup;
        }

        // Find the reconstructed Table that owns this Index
        uint32_t table_index = database_find_table_index(db, record_info.table_name);

        if (table_index == UINT32_MAX || table_index < old_table_count) {
            goto cleanup;
        }

        Table *table = db->tables[table_index];

        uint32_t metadata_page_num = cell->BTreePayload.catalog->metadata_page_num;

        // Reconstruct Index metadata from its metadata pages
        CatalogStatus status = catalog_read_metadata_pages(
            db->catalog,
            cell,
            &record_info,
            metadata_page_num
        );

        if (status != CATALOG_SUCCESS) {
            goto cleanup;
        }

        Index *index = record_info.object.index;

        if (!index) {
            goto cleanup;
        }

        // Attach Index to its owning Table.
        // On success, ownership transfers to Table.
        if (!table_append_index(table, index)) {
            index_free(index);
            goto cleanup;
        }
    }

    return true;

cleanup:
    // Free only Tables reconstructed during this invocation.
    // table_free() also frees all successfully attached Indexes.
    for (uint32_t i = old_table_count; i < db->table_count; i++) {
        table_free(db->tables[i]);
        db->tables[i] = NULL;
    }

    db->table_count = old_table_count;

    return false;
}

/* Update metadata pages. Used in database_close(). */
bool update_metadata_pages(Database *db) {
    if (!db || !db->pager || !db->catalog || !db->tables) {
        return false;
    }

    CatalogMetadataPages visited = {0};
    CatalogMetadataPages table_metadata = {0};
    CatalogMetadataPages index_metadata = {0};
    CatalogLookupResult lookup_result = {0};

    // No tables at all => return true
    uint32_t table_idx = 0;
    for (; table_idx < db->table_count; table_idx++) {
        if (!db->tables[table_idx]) {
            continue;
        }

        CatalogRecordInfo record_info = {0};
        memcpy(record_info.table_name, db->tables[table_idx]->name, 64);
        record_info.type = CATALOG_TABLE;
        memset(record_info.object_name, 0, 64);
        record_info.object.table = db->tables[table_idx];

        CatalogLookupStatus lookup_status = catalog_lookup_record(db->catalog, &record_info, &lookup_result);
        if (lookup_status != CATALOG_LOOKUP_SUCCESS) {
            goto restore_old_metadata;
        }

        if (lookup_result.num_records != 1) {
            goto restore_old_metadata;
        }
        
        record_info.root_page_num = lookup_result.records[0].cell->BTreePayload.catalog->root_page_num;
        uint32_t metadata_page_num = lookup_result.records[0].cell->BTreePayload.catalog->metadata_page_num;
        
        // Visit all metadata pages
        memset(&visited, 0, sizeof(visited));
        if (!visit_metadata_pages(db->pager, metadata_page_num, &visited)) {
            goto restore_old_metadata;
        }

        // Copy all of them and connect them together
        uint32_t new_metadata_page_num = 0;
        if (!copy_metadata_pages(db->pager, &visited, &new_metadata_page_num)) {
            goto restore_old_metadata;
        }

        // Keep only the first in table_metadata to restore later
        table_metadata.pages[table_metadata.num_pages] = db->pager->pages[new_metadata_page_num];
        table_metadata.num_pages++;

        CatalogStatus status = catalog_persist_metadata_pages(db->catalog, &record_info, metadata_page_num);
        if (status != CATALOG_SUCCESS) {
            goto restore_old_metadata;
        }

        if (!page_mark_dirty(db->pager->pages[metadata_page_num])) {
            goto restore_old_metadata;
        }
        
        if (db->tables[table_idx]->primary_index != NULL) {

            record_info.type = CATALOG_INDEX;
            strncpy(record_info.object_name, db->tables[table_idx]->primary_index->name, 64);
            record_info.object.index = db->tables[table_idx]->primary_index;

            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);

            lookup_status = catalog_lookup_record(db->catalog, &record_info, &lookup_result);
            if (lookup_status != CATALOG_LOOKUP_SUCCESS) {
                goto restore_old_metadata;
            }

            if (lookup_result.num_records != 1) {
                goto restore_old_metadata;
            }

            record_info.root_page_num = lookup_result.records[0].cell->BTreePayload.catalog->root_page_num;
            metadata_page_num = lookup_result.records[0].cell->BTreePayload.catalog->metadata_page_num;

            // Visit all metadata pages
            memset(&visited, 0, sizeof(visited));
            if (!visit_metadata_pages(db->pager, metadata_page_num, &visited)) {
                goto restore_old_metadata;
            }

            // Copy all of them and connect them together
            new_metadata_page_num = 0;
            if (!copy_metadata_pages(db->pager, &visited, &new_metadata_page_num)) {
                goto restore_old_metadata;
            }

            // Keep only the first in index_metadata to restore later
            index_metadata.pages[index_metadata.num_pages] = db->pager->pages[new_metadata_page_num];
            index_metadata.num_pages++;

            status = catalog_persist_metadata_pages(db->catalog, &record_info, metadata_page_num);
            if (status != CATALOG_SUCCESS) {
                goto restore_old_metadata;
            }

            if (!page_mark_dirty(db->pager->pages[metadata_page_num])) {
                goto restore_old_metadata;
            }

        }

        for (uint32_t j = 0; j < db->tables[table_idx]->total_secondary_indexes; j++) {

            if (!db->tables[table_idx]->secondary_indexes[j]) {
                continue;
            }

            memcpy(record_info.object_name, db->tables[table_idx]->secondary_indexes[j]->name, 64);
            record_info.type = CATALOG_INDEX;
            record_info.object.index = db->tables[table_idx]->secondary_indexes[j];

            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);

            lookup_status = catalog_lookup_record(db->catalog, &record_info, &lookup_result);
            if (lookup_status != CATALOG_LOOKUP_SUCCESS) {
                goto restore_old_metadata;
            }

            if (lookup_result.num_records != 1) {
                goto restore_old_metadata;
            }

            record_info.root_page_num = lookup_result.records[0].cell->BTreePayload.catalog->root_page_num;
            metadata_page_num = lookup_result.records[0].cell->BTreePayload.catalog->metadata_page_num;

            // Visit all metadata pages
            memset(&visited, 0, sizeof(visited));
            if (!visit_metadata_pages(db->pager, metadata_page_num, &visited)) {
                goto restore_old_metadata;
            }

            // Copy all of them and connect them together
            new_metadata_page_num = 0;
            if (!copy_metadata_pages(db->pager, &visited, &new_metadata_page_num)) {
                goto restore_old_metadata;
            }

            // Keep only the first in index_metadata to restore later
            index_metadata.pages[index_metadata.num_pages] = db->pager->pages[new_metadata_page_num];
            index_metadata.num_pages++;

            status = catalog_persist_metadata_pages(db->catalog, &record_info, metadata_page_num);
            if (status != CATALOG_SUCCESS) {
                goto restore_old_metadata;
            }

            if (!page_mark_dirty(db->pager->pages[metadata_page_num])) {
                goto restore_old_metadata;
            }
        }

        catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
    }

    if (lookup_result.records) {
        if (lookup_result.records[0].cell) {
            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
        }
    }

    // Free copies of all metadata pages
    for (uint32_t j = 0; j < table_metadata.num_pages; j++) {
        catalog_release_metadata_pages(db->catalog, table_metadata.pages[j]->page_num);
        // Free as many as possible, don't check status
    }

    for (uint32_t j = 0; j < index_metadata.num_pages; j++) {
        catalog_release_metadata_pages(db->catalog, index_metadata.pages[j]->page_num);
        // Free as many as possible, don't check status
    }

    return true;

restore_old_metadata:
    catalog_lookup_result_free(&lookup_result,&db->catalog->spec);

    uint32_t table_metadata_idx = 0;
    uint32_t index_metadata_idx = 0;

    for (uint32_t j = 0; j <= table_idx; j++) {
        if (!db->tables[j]) {
            continue;
        }

        if (!table_metadata.pages[table_metadata_idx]) {
            return false;
        }

        CatalogRecordInfo record_info = {0};
        memcpy(record_info.table_name, db->tables[j]->name, 64);
        record_info.type = CATALOG_TABLE;
        memset(record_info.object_name, 0, 64);
        record_info.object.table = db->tables[j];

        CatalogLookupResult lookup_result = {0};
        CatalogLookupStatus lookup_status = catalog_lookup_record(db->catalog, &record_info, &lookup_result);
        if (lookup_status != CATALOG_LOOKUP_SUCCESS) {
            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
            return false;
        }

        if (lookup_result.num_records != 1) {
            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
            return false;
        }

        // Copy over new metadata page num which copies the original version of those metadata pages
        // to restore old data
        memcpy(
            &lookup_result.records[0].cell->BTreePayload.catalog->metadata_page_num,
            &table_metadata.pages[table_metadata_idx]->page_num,
            sizeof(uint32_t)
        );
        table_metadata_idx++;

        CatalogStatus status = catalog_replace_record(db->catalog, &record_info, lookup_result.records[0].cell);
        if (status != CATALOG_SUCCESS) {
            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
            return false;
        }
        
        catalog_lookup_result_free(&lookup_result, &db->catalog->spec);

        record_info.type = CATALOG_INDEX;
        memcpy(record_info.object_name, db->tables[j]->primary_index->name, 64);
        record_info.object.index = db->tables[j]->primary_index;

        if (!index_metadata.pages[index_metadata_idx]) {
            return false;
        }

        lookup_status = catalog_lookup_record(db->catalog, &record_info, &lookup_result);
        if (lookup_status != CATALOG_LOOKUP_SUCCESS) {
            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
            return false;
        }

        if (lookup_result.num_records != 1) {
            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
            return false;
        }

        memcpy(
            &lookup_result.records[0].cell->BTreePayload.catalog->metadata_page_num,
            &index_metadata.pages[index_metadata_idx]->page_num,
            sizeof(uint32_t)
        );
        index_metadata_idx++;

        status = catalog_replace_record(db->catalog, &record_info, lookup_result.records[0].cell);
        if (status != CATALOG_SUCCESS) {
            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
            return false;
        }

        catalog_lookup_result_free(&lookup_result, &db->catalog->spec);

        for (uint32_t k = 0; k < db->tables[j]->total_secondary_indexes; k++) {
            if (!db->tables[j]->secondary_indexes[k]) {
                continue;
            }

            if (!index_metadata.pages[index_metadata_idx]) {
                return false;
            }

            memcpy(record_info.object_name, db->tables[j]->secondary_indexes[k]->name, 64);
            record_info.object.index = db->tables[j]->secondary_indexes[k];

            lookup_status = catalog_lookup_record(db->catalog, &record_info, &lookup_result);
            if (lookup_status != CATALOG_LOOKUP_SUCCESS) {
                catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
                return false;
            }

            if (lookup_result.num_records != 1) {
                catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
                return false;
            }

            memcpy(
                &lookup_result.records[0].cell->BTreePayload.catalog->metadata_page_num,
                &index_metadata.pages[index_metadata_idx]->page_num,
                sizeof(uint32_t)
            );
            index_metadata_idx++;

            status = catalog_replace_record(db->catalog, &record_info, lookup_result.records[0].cell);
            if (status != CATALOG_SUCCESS) {
                catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
                return false;
            }

            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
        }
    }

    return false;
}