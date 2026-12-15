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
#include "../../include/schema.h"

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
    if (!db || !db->pager || !db->catalog || !db->tables || db->table_count > MAX_TABLES) {
        return false;
    }

    for (uint32_t i = 0; i < db->table_count; i++) {
        Table *table = db->tables[i];

        if (!table) {
            continue;
        }

        // Table Metadata
        CatalogRecordInfo record_info = {0};

        memcpy(record_info.table_name, table->name, sizeof(record_info.table_name));
        record_info.type = CATALOG_TABLE;
        record_info.object.table = table;

        CatalogStatus status = catalog_refresh_record_metadata(db->catalog, &record_info);

        if (status != CATALOG_SUCCESS) {
            return false;
        }

        // Primary Index Metadata
        if (table->primary_index) {
            memset(record_info.object_name, 0, sizeof(record_info.object_name));

            memcpy(record_info.object_name, table->primary_index->name, sizeof(record_info.object_name));
            record_info.type = CATALOG_INDEX;
            record_info.object.index = table->primary_index;

            status = catalog_refresh_record_metadata(db->catalog, &record_info);

            if (status != CATALOG_SUCCESS) {
                return false;
            }
        }

        // Secondary Index Metadata
        if (table->total_secondary_indexes > 0 && !table->secondary_indexes) {
            return false;
        }

        for (uint32_t j = 0; j < table->total_secondary_indexes; j++) {
            Index *index = table->secondary_indexes[j];

            if (!index) {
                continue;
            }

            memset(record_info.object_name, 0, sizeof(record_info.object_name));

            memcpy(record_info.object_name, index->name, sizeof(record_info.object_name));
            record_info.type = CATALOG_INDEX;
            record_info.object.index = index;

            status = catalog_refresh_record_metadata(db->catalog, &record_info);

            if (status != CATALOG_SUCCESS) {
                return false;
            }
        }
    }
    
    return true;
}

/* Synchronize the System Catalog root with the Superblock. */
bool database_sync_catalog_root(Database *db) {
    if (!db || !db->pager || !db->catalog || !db->catalog->btree) {
        return false;
    }

    if (db->catalog->btree->pager != db->pager) {
        return false;
    }

    return pager_set_catalog_root(db->pager, db->catalog->btree->root_page_num);
}

/* Release all resources owned by the Database.
 * Supports partially and fully initialized Databases.
 * Does not explicitly persist in-memory Table or Catalog metadata.
 * Returns the Pager closing status, if a Pager exists. */
bool database_release(Database *db) {
    if (!db) {
        return false;
    }

    bool succeeded = true;

    // Free Catalog metadata
    if (db->catalog) {
        catalog_free(db->catalog);
        db->catalog = NULL;
    }

    // Free Table metadata and pointer array
    if (db->tables) {
        for (uint32_t i = 0; i < MAX_TABLES; i++) {
            if (db->tables[i]) {
                table_free(db->tables[i]);
                db->tables[i] = NULL;
            }
        }

        free(db->tables);
        db->tables = NULL;
    }

    db->table_count = 0;

    // Flush and close Pager
    if (db->pager) {
        succeeded = pager_close(db->pager);
        db->pager = NULL;
    }

    free(db);

    return succeeded;
}