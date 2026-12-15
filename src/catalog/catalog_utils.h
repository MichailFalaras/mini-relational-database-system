#ifndef CATALOG_UTILS_H_
#define CATALOG_UTILS_H_

#include <stdint.h>
#include <stdbool.h>
#include "../../include/page.h"
#include "../../include/encoding.h"

typedef struct catalog Catalog;
typedef struct catalog_lookup_result CatalogLookupResult;
typedef struct catalog_record_info CatalogRecordInfo;
typedef struct catalog_metadata_pages CatalogMetadataPages;
typedef enum catalog_lookup_status CatalogLookupStatus;
typedef enum catalog_status CatalogStatus;
typedef struct catalog_payload CatalogPayload;


/* Create Catalog Key from CatalogRecordInfo. */
bool create_catalog_key(CatalogRecordInfo *record_info, Value ***key);

/* Validate the canonical key of a catalog record. */
bool catalog_validate_record_key(const CatalogRecordInfo *record_info);

/* Validate the canonical key of a catalog cell. */
bool catalog_validate_cell_key(const BTreeCellContents *cell);

/* Validate the structure and identity of a catalog leaf cell. */
bool catalog_validate_leaf_cell(const BTreeCellContents *cell);

/* Returns Table's/Index's serialized metadata size. */
size_t get_catalog_payload_serialized_size(CatalogRecordInfo *record_info);

/* Persist Catalog payload. (Table/Index metadata). */
bool persist_catalog_payload(CatalogRecordInfo *record_info, uint8_t **write_offset);

/* Deserialize Catalog Payload. (Table/Index metadata). */
bool read_catalog_payload(EncodingByteReader *reader, CatalogRecordInfo *record_info,
    const BTreeCellContents *catalog_cell);

/* BTree → Catalog Status. */
CatalogStatus btree_to_catalog_status(BTreeStatus status);

/* BTree → Catalog Lookup Status. */
CatalogLookupStatus btree_to_catalog_lookup_status(BTreeStatus status);

/* Check if page number is contained in CatalogMetadataPages. */
bool is_page_in_metadata_pages(CatalogMetadataPages *metadata_pages, uint32_t page_num);

/* Calculate the number of metadata pages required. */
bool get_required_metadata_pages(size_t serialized_size, uint32_t *num_pages);

/* Visit a list of metadata pages and store them all in a CatalogMetadataPages struct. */
bool visit_metadata_pages(Pager *pager, uint32_t metadata_page_num, CatalogMetadataPages *metadata_pages);

/* CatalogPayload metadata copy. */
CatalogPayload *catalog_payload_copy(const CatalogPayload *payload);

/* BTreeSearchEntries to CatalogLookupResult. */
bool btree_search_entries_to_lookup_result(BTreeIndexSpec *spec, BTreeSearchEntries *search_entries,
    CatalogLookupResult *lookup_result);

/* BTreeCellContents to CatalogRecordInfo for lookup purposes. */
bool btree_cell_contents_to_catalog_record_info(BTreeIndexSpec *spec, BTreeCellContents *cell, CatalogRecordInfo *record_info);

/* Update a catalog record's payload without deleting it. */
CatalogStatus catalog_update_record_payload(const Catalog *catalog, CatalogRecordInfo *record_info,
    const CatalogPayload *new_payload);

/* Conversion from catalog lookup status to catalog status */
CatalogStatus catalog_lookup_to_catalog_status(CatalogLookupStatus status);

/* ---------- METADATA PAGE INLINE HELPERS ---------- */

static inline uint32_t get_next_metadata_page_num(Page *page) {
    if (!page || !page->page_num) {
        return 0;
    }

    return load_u32_le(page->page_data);
}

static inline bool set_next_metadata_page_num(Page *page, uint32_t metadata_page_num) {
    if (!page || !page->page_num) {
        return false;
    }

    store_u32_le(page->page_data, metadata_page_num);
    return true;
}

#endif