#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdbool.h>
#include <stdint.h>
#include "../../include/database.h"
#include "../../include/pager.h"
#include "../../include/table.h"
#include "../../include/catalog.h"
#include "../../include/page.h"
#include "../../include/serialize.h"
#include "../../include/index.h"
#include "../../include/btree.h"
#include "../src/btree/btree_utils.h"
#include "database_utils.h"

/* Open an existing Database file or initialize a new one.
 *
 * - Open or initialize the Pager.
 * - Validate the Superblock.
 * - Initialize or load the System Catalog.
 * - Synchronize the System Catalog root.
 * - Reconstruct persisted Table and Index metadata.
 * - Return the initialized Database. */
Database *database_open(const char *pathname) {
    // Validate input name
    if (!pathname || pathname[0] == '\0') {
        printf("database_open: Invalid database name.\n");
        return NULL;
    }

    if (strlen(pathname) >= DATABASE_PATH_MAX) {
        printf("database_open: Database pathname exceeds the %u-char limit.\n", (unsigned int) (DATABASE_PATH_MAX - 1));
        return NULL;
    }

    Database *db = (Database *) calloc(1, sizeof(Database));
    if (!db) {
        printf("database_open: Database structure could not be allocated.\n");
        return NULL;
    }
    
    strcpy(db->pathname, pathname);
    
    db->tables = (Table **) calloc(MAX_TABLES, sizeof(Table *));
    if (!db->tables) {
        printf("database_open: Table pointer array could not be allocated.\n");
        database_free(db);
        return NULL;
    }

    db->table_count = 0;

    // Although not intended at this version where we create an new empty database
    // pager_open() supports the opening of an existing database file (issue to be implemented later)
    db->pager = pager_open(pathname);
    if (!db->pager) {
        printf("database_open: Pager could not be opened.\n");
        database_free(db);
        return NULL;
    }

    // Validate database superblock format
    PageZeroMetadata page_zero_metadata = {0};
    if (!validate_superblock_page(db->pager, &page_zero_metadata)) {
        database_free(db);
        return NULL;
    }

    // There's no way file length bigger than PAGE_SIZE and
    // there's no catalog root.
    if (db->pager->file_length > PAGE_SIZE
        && page_zero_metadata.catalog_root == UINT32_MAX) {
        database_free(db);
        return NULL;
    }

    /* If page_zero_metadata.catalog_root == UINT32_MAX, meaning its a new database:
     * Pass UINT32_MAX and there's an if statement in catalog_initialize which allocates
     * a new page for system catalog and returns that.
     *
     * If page_zero_metadata.catalog_root != UINT32_MAX, meaning its a pre-existing database:
     * Get system catalog root page in memory.*/
    db->catalog = catalog_create(db->pager, &page_zero_metadata.catalog_root);

    if (!db->catalog) {
        database_free(db);
        return NULL;
    }

    if (!database_sync_catalog_root(db)) {
        database_free(db);
        return NULL;
    }

    /* Reconstruct System Catalog if database file length bigger than PAGE_SIZE. */
    /* Reconstruct System Catalog if database file
    * length is bigger than PAGE_SIZE. */
    if (db->pager->file_length > PAGE_SIZE) {
        CatalogLookupResult lookup_result = {0};

        CatalogLookupStatus status = catalog_scan(db->catalog, &lookup_result);

        if (status != CATALOG_LOOKUP_SUCCESS) {
            database_free(db);
            return NULL;
        }

        if (!reconstruct_system_catalog(db, &lookup_result)) {
            catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
            database_free(db);
            return NULL;
        }

        catalog_lookup_result_free(&lookup_result, &db->catalog->spec);
    }

    return db;
}

/* Persist Database metadata, synchronize the System Catalog root,
 * flush all dirty pages and release Database resources.
 * The Database pointer becomes invalid regardless of the
 * returned status, provided it was non-NULL. */
bool database_close(Database *db) {
    if (!db) {
        return false;
    }

    bool succeeded = true;

    // Persist current Table and Index metadata
    if (!update_metadata_pages(db)) {
        succeeded = false;
    }

    // Synchronize the current System Catalog root
    if (!database_sync_catalog_root(db)) {
        succeeded = false;
    }

    // Always release resources, even on persistence failure
    if (!database_release(db)) {
        succeeded = false;
    }

    return succeeded;
}

/* Release Database resources without explicitly persisting
 * in-memory metadata or reporting closing errors.
 * Intended primarily for initialization and error cleanup. */
void database_free(Database *db) {
    if (!db) {
        return;
    }

    (void) database_release(db);
}


/* Add table metadata to database */
bool database_add_table(Database *db, Table *table) {
    // Validate inputs
    if (!db || !db->tables) {
        printf("database_add_table: Invalid or uninitialized database.\n");
        return false;
    }
    
    if (!table || 
        table->name[0] == '\0' || 
        !table->table_schema ||
        !table->secondary_indexes) {
        printf("database_add_table: Invalid or uninitialized new table.\n");
        return false;
    }

    if (db->table_count >= MAX_TABLES) {
        printf("database_add_table: Database is at full Table capacity.\n");
        return false;
    }

    // Traverse the table pointers array and check if table already exists
    for (uint32_t i = 0; i < db->table_count; i++) {
        if (!db->tables[i]) {
            printf("database_add_table: Table array has invalid empty pointer.\n");
            return false;
        }

        // Check for existing table with the same name
        if (strcasecmp(db->tables[i]->name, table->name) == 0) {
            printf("database_add_table: A table with the same name already exists in the database.\n");
            return false;
        }
    }

    // Add new table to the next
    db->tables[db->table_count] = table;
    db->table_count++; 

    return true;
}


/* Check if database contains a Table */
bool database_has_table(const Database *db, const char *table_name) {
    return database_find_table_index(db, table_name) != UINT32_MAX;
}


/* Check if database contains a Table, and return it */
Table *database_find_table(const Database *db, const char *table_name) {
    uint32_t index_pos = database_find_table_index(db, table_name);
    
    if (index_pos == UINT32_MAX) {
        return NULL;
    }

    return db->tables[index_pos];
}


/* Return a Table's registry index, or UINT32_MAX if not found. */
uint32_t database_find_table_index(const Database *db, const char *table_name) {
    // Validate inputs
    if (!db || !db->tables) {
        printf("database_find_table_index: Invalid or uninitialized database.\n");
        return UINT32_MAX;
    }

    if (!table_name || table_name[0] == '\0') {
        printf("database_find_table_index: Invalid input table name.\n");
        return UINT32_MAX;
    }

    if (db->table_count > MAX_TABLES) {
        printf("database_find_table_index: Invalid table count.\n");
        return UINT32_MAX;
    }

    // Traverse the table pointers array and return the target Table metadata
    for (uint32_t i = 0; i < db->table_count; i++) {
        if (!db->tables[i]) {
            printf("database_find_table_index: Table array has invalid empty pointer.\n");
            return UINT32_MAX;
        }

        // Check for existing table with the same name
        if (strcasecmp(db->tables[i]->name, table_name) == 0) {
            return i;
        }
    }

    return UINT32_MAX;    
}


Index *database_find_index(const Database *db, const char *index_name, Table **out_table) {
    if (!db || !index_name || index_name[0] == '\0' ||
        !out_table ||
        (db->table_count > 0 && !db->tables)) {
        return NULL;
    }

    *out_table = NULL;

    for (uint32_t i = 0; i < db->table_count; i++) {
        Table *table = db->tables[i];

        if (!table) {
            return NULL;
        }

        // Reuse the existing table-level index lookup
        Index *index = table_find_index(table, index_name);

        if (index) {
            *out_table = table;
            return index;
        }
    }

    return NULL;
}


/*
 * Remove and free a table owned by the Database.
 *
 * On success, the table metadata is destroyed and any previous pointer
 * to that Table becomes invalid.
 */
bool database_remove_table(Database *db, const char *table_name) {
    uint32_t index = database_find_table_index(db, table_name);

    if (index == UINT32_MAX) {
        return false;
    }

    table_free(db->tables[index]);

    // Shifting the subsequent pointers to cover up the empty pointer slot in the array
    for (uint32_t i = index; i + 1 < db->table_count; i++) {
        db->tables[i] = db->tables[i + 1];
    }

    db->tables[db->table_count - 1] = NULL;
    db->table_count--;

    return true;
}