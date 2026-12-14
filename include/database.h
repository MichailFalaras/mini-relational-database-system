#ifndef DATABASE_H_
#define DATABASE_H_

#include <stdint.h>
#include <stdbool.h>

typedef struct pager Pager;
typedef struct table Table;
typedef struct index Index;
typedef struct catalog Catalog;

#define MAX_TABLES 16  
#define DATABASE_PATH_MAX 256

/* Database struct contains:
 * name: name of the database file
 * pager: pager component that manages page disk I/O
 * tables: tables currently in database
 * table_count: amount of tables in database */
typedef struct database {
    char pathname[DATABASE_PATH_MAX];

    Catalog *catalog;
    Pager *pager;

    Table **tables;
    uint32_t table_count;
} Database;


/* Open an existing Database or initialize a new one.
 * For existing Databases, reconstruct the in-memory
 * System Catalog, Table and Index metadata from disk.
 * Returns NULL on failure. */
extern Database *database_open(const char *pathname);

/* Persist current Database metadata, synchronize the
 * System Catalog root, flush dirty pages and release
 * all Database resources.
 * Returns true if all closing operations succeed.
 * A non-NULL Database pointer becomes invalid regardless
 * of the returned status. */
extern bool database_close(Database *db);

/* Release a partially or fully initialized Database.
 * Does not explicitly persist in-memory Table and Index
 * metadata or report closing errors.
 * Dirty Pager pages may still be flushed.
 * This function does not perform transaction rollback. */
extern void database_free(Database *db);


/* Add table metadata to the Database. On success, ownership of table transfers to the Database.
   On failure, the caller retains ownership. */ 
extern bool database_add_table(Database *db, Table *table);

/* Check if database contains a Table */
extern bool database_has_table(const Database *db, const char *table_name);

/* Check if database contains a Table, and return it */
extern Table *database_find_table(const Database *db, const char *table_name);
    
/* Return a Table's registry index, or UINT32_MAX if not found. */
extern uint32_t database_find_table_index(const Database *db, const char *table_name);

/* Check if the database contains an index */
Index *database_find_index(const Database *db, const char *index_name, Table **out_table);

/* Remove and free table metadata owned by the Database. On success, existing pointers to the removed Table become invalid. */
extern bool database_remove_table(Database *db, const char *table_name);

#endif