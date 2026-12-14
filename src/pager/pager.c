#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "../../include/pager.h"
#include "../../include/page.h"
#include "pager_utils.h"
#include "../../include/serialize.h"

/* Create and initialize pager. */
Pager *pager_create(int fd, size_t file_length, uint32_t num_pages) {
    Pager *pager = (Pager *) calloc(1, sizeof(Pager));
    if (!pager) {
        perror("pager_alloc");
        return NULL;
    }

    pager->fd = fd;
    pager->file_length = file_length;
    pager->num_pages = num_pages;
    pager->access_counter = 0;
    return pager;
}

/* Logical allocation of a new page.
 * If there are free pages in cache/disk, returns their page numbers. */
bool pager_allocate_page(Pager *pager, uint32_t *out_page_num) {

    if (!pager || !out_page_num) {
        return false;
    }

    FreePageResult res = FREE_PAGE_EMPTY;
    if (pager->num_pages != 0) {
        res = get_free_page(pager, out_page_num);
    }

    if (res == FREE_PAGE_ERROR) {
        return false;

    /* No free pages. */
    } else if (res == FREE_PAGE_EMPTY) {

        if (pager->num_pages >= MAX_PAGES) {
            printf("Database is full.\n");
            return false;
        }

        *out_page_num = pager->num_pages;
        pager->num_pages++;
    }
    /* Else, free page num is stored in out_page_num automatically. */

    return true;
}

/* Open database file descriptor, initialize basic metrics and
create pager. */
Pager *pager_open(const char *pathname) {

    if (!pathname || !pathname[0]) {
        printf("pager_open: Empty pathname\n");
        return NULL;
    }

    int flags = O_RDWR | O_CREAT;

    #ifdef O_BINARY
        flags |= O_BINARY;
    #endif

    int fd = open(pathname, flags, S_IRUSR | S_IWUSR);

    if (fd == -1) {
        perror("pager_open");
        return NULL;
    }

    off_t len = lseek(fd, (off_t) 0, SEEK_END);
    if (len < 0) {
        perror("pager_open");
        close(fd);
        return NULL;
    }

    uint32_t num_pages = len / PAGE_SIZE;
    if (num_pages > MAX_PAGES) {
        fprintf(stderr, "pager_open: database exceeds MAX_PAGES.\n");
        close(fd);
        return NULL;
    } else if (len > 0 && len % PAGE_SIZE != 0) {
        fprintf(stderr, "pager_open: Database file length is not a multiple of PAGE_SIZE\n");
        close(fd);
        return NULL;
    }

    Pager *pager = pager_create(fd, len, num_pages);
    /* Initialize database with Page 0 and System Catalog. */
    if (len == 0) {
        if (!pager_initialize_new_database(pager)) {
            fprintf(stderr, "Failed to initialize new databse with Pages 0 and 1.\n");
            pager_free(pager);
            close(fd);
            return NULL;
        }

    // Retrieve Page 0 and System Catalog when loading up already existing database.
    } else {
        Page *page = pager_get_page(pager, SUPERBLOCK_PAGE_NUM);

        if (!page) {
            pager_free(pager);
            close(fd);
            return NULL;
        }

        uint8_t *read_offset = page->page_data;
        PageZeroMetadata metadata = {0};

        // Validate SUPERBLOCK before accepting the file
        if (!deserialize_page_zero_metadata(&read_offset, &metadata) ||
            memcmp(metadata.magic, DB_MAGIC_STRING, DB_MAGIC_STRING_LEN) ||
            metadata.version != RDBMS_VERSION ||
            metadata.page_size != PAGE_SIZE) {
            pager_free(pager);
            close(fd);
            return NULL;
        }
    }


    return pager;
}

/* Create Page 0 and System Catalog Page and store it in cache ready
to be flushed. */
bool pager_initialize_new_database(Pager *pager) {
    if (pager == NULL || pager->file_length != 0
        || pager->num_pages != 0) {
        return false;
    }

    PageZeroMetadata *page_zero_metadata = page_zero_create();
    if (!page_zero_metadata) {
        return false;
    }

    uint32_t page_num;
    if (!pager_allocate_page(pager, &page_num)) {
        return false;
    }
    /* Should be: page_num == 0 */
    Page *page = pager_get_page(pager, page_num);
    if (!page) {
        free(page_zero_metadata);
        return false;
    }

    uint8_t *write_offset = page->page_data;
    if (!serialize_page_zero_metadata(&write_offset, page_zero_metadata)) {
        free(page_zero_metadata);
        return false;
    }

    free(page_zero_metadata);
    if (!page_mark_dirty(page)) {
        page_free(page);
        pager->pages[0] = NULL;
        return false;
    }

    pager->num_pages = 1;
    return true;
}

/* Synchronize the System Catalog root in the Superblock.
 *
 * Preserves all unrelated Superblock metadata.
 * Rejects invalid and released page numbers.
 * Does not immediately flush the Superblock to disk. */
bool pager_set_catalog_root(Pager *pager, uint32_t root_page_num) {
    if (!pager ||
        root_page_num == SUPERBLOCK_PAGE_NUM || root_page_num == UINT32_MAX ||
        root_page_num >= MAX_PAGES || root_page_num >= pager->num_pages) {
        return false;
    }

    // The System Catalog root must be an allocated page
    if (is_page_free(pager, root_page_num) != PAGE_NOT_FREE) {
        return false;
    }

    Page *superblock = pager_get_page(pager, SUPERBLOCK_PAGE_NUM);

    if (!superblock) {
        return false;
    }

    // Read the latest Superblock metadata
    PageZeroMetadata metadata = {0};

    uint8_t *read_offset = superblock->page_data;

    if (!deserialize_page_zero_metadata(&read_offset, &metadata)) {
        return false;
    }

    // Validate the Superblock format
    if (memcmp(metadata.magic, DB_MAGIC_STRING, DB_MAGIC_STRING_LEN) != 0 ||
        metadata.version != RDBMS_VERSION ||
        metadata.page_size != PAGE_SIZE) {
        return false;
    }

    // Avoid unnecessary writes
    if (metadata.catalog_root == root_page_num) {
        return true;
    }

    // Update only the System Catalog root reference
    metadata.catalog_root = root_page_num;

    uint8_t *write_offset = superblock->page_data;

    if (!serialize_page_zero_metadata(&write_offset, &metadata)) {
        return false;
    }

    return page_mark_dirty(superblock);
}

/* Close pager and flush all dirty pages back to the disk. */
bool pager_close(Pager *pager) {

    if (!pager) {
        return false;
    }

    bool flush_check = true;
    if (!(flush_check = pager_flush_all(pager))) {
        fprintf(stderr, "Flushing database pages failed.\n");
    }

    bool close_check = true;
    if (close(pager->fd) == -1) {
        perror("pager_close");
        close_check = false;
    }

    pager_free(pager);
    return flush_check && close_check;
}

/* Pager return specific page or create a new one in RAM ready
to be stored in the disk. */
Page *pager_get_page(Pager *pager, uint32_t page_num) {

    if (!pager || page_num >= pager->num_pages ||
        page_num >= MAX_PAGES) {
        return NULL;
    }

    /* Index of pager->pages corresponds to page_num. */
    if (pager->pages[page_num] != NULL) {
        if (!page_touch(pager, pager->pages[page_num])) {
            return NULL;
        }

        return pager->pages[page_num];
    }

    Page *page = page_create(pager, page_num);
    if (!page) {
        return NULL;
    }

    /* Means page is only in cache/RAM, because we update file length only
     * when we flush pages. */
    if ((off_t) page_num * (off_t) PAGE_SIZE >= pager->file_length) {
        pager->pages[page_num] = page;
        if (!page_mark_dirty(pager->pages[page_num])) {
            return NULL;
        }
        return page;
    }

    /* Get page from disk. */
    off_t pos = lseek(pager->fd, (off_t) page_num * (off_t) PAGE_SIZE, SEEK_SET);
    if (pos < 0) {
        perror("pager_get_page");
        page_free(page);
        return NULL;
    }

    if (!read_page_size(pager,page)) {
        page_free(page);
        return NULL;
    }

    if (!page_touch(pager, page)) {
        page_free(page);
        return NULL;
    }
    pager->pages[page_num] = page;
    return page;
}

/* Free page and connect it to the beginning of the list of free pages. */

/* Released page should not be accessible by the B+Tree.
 * Meaning, while traversing the B+Tree you might still access the
 * released/freed page resulting in reading garbage values.
 * B+Tree should handle this problem. */
bool pager_release_page(Pager *pager, uint32_t page_num) {
    if (!pager || page_num == SUPERBLOCK_PAGE_NUM 
        || page_num >= pager->num_pages) {
        return false;
    }

    Page *zero = pager_get_page(pager, 0);
    if (!zero) {
        return false;
    }

    if (!connect_free_page(pager, page_num)) {
        return false;
    }

    return true;
}

/* Remove page from cache and flushing it to the disk. */
bool pager_evict_page(Pager *pager, uint32_t page_num) {
    if (pager == NULL || page_num >= MAX_PAGES) {
        return false;
    }

    /* If it is not in the cache. */
    if (pager->pages[page_num] == NULL) {
        return true;
    }

    if (pager->pages[page_num]->is_dirty == true) {
        if (!pager_flush_page(pager, page_num)) {
            return false;
        }
    }

    page_free(pager->pages[page_num]);
    pager->pages[page_num] = NULL;

    return true;
}

/* Removing least recently used page from cache and flushing it. */
bool pager_evict_lru(Pager *pager) {
    if (pager == NULL) {
        return false;
    }

    uint64_t lru = pager->access_counter;
    uint32_t lru_page_num;
    bool found = false;
    for (uint32_t i = 1; i < MAX_PAGES; i++) {
        if (pager->pages[i] == NULL) {
            continue;
        }

        if (pager->pages[i]->last_interacted <= lru) {
            found = true;
            lru = pager->pages[i]->last_interacted;
            lru_page_num = i;
        }
    }

    if (!found) {
        return false;
    }

    if (!pager_evict_page(pager, lru_page_num)) {
        return false;
    }

    return true;
}

/* Removing all pages from cache and flushing them. */
bool pager_evict_all(Pager *pager) {

    if (pager == NULL) {
        return false;
    }

    bool all_evicted = true;
    /* MAX_PAGES because there might be more pages in RAM than the disk. */
    for (uint32_t i = 0; i < MAX_PAGES; i++) {
        if (pager->pages[i] == NULL) {
            continue;
        }

        if (!pager_evict_page(pager, i)) {
            fprintf(stderr, "Page eviction failed.\n");
            all_evicted = false;
        }
    }

    return all_evicted;
}

/* Flush all pages to the disk. */
bool pager_flush_all(Pager *pager) {
    if (!pager) {
        return false;
    }

    bool all_flushed = true;
    for (uint32_t i = 0; i < MAX_PAGES; i++) {
        if (!pager->pages[i] || pager->pages[i]->is_dirty == false) {
            continue;
        }

        if (!pager_flush_page(pager, i)) {
            fprintf(stderr, "Page flushing failed.\n");
            all_flushed = false;
        }
    }

    return all_flushed;
}

/* Flush specific page to the disk. */
bool pager_flush_page(Pager *pager, uint32_t page_num) {

    if (!pager || page_num >= pager->num_pages 
        || page_num >= MAX_PAGES) {
        return false;
    }

    if (!pager->pages[page_num]) {
        return false;
    }

    if (pager->pages[page_num]->is_dirty == false) {
        return true;
    }

    off_t pos = lseek(pager->fd, (off_t) page_num * (off_t) PAGE_SIZE, SEEK_SET);
    if (pos < 0) {
        perror("pager_flush_page");
        return false;
    }

    if (!write_page_size(pager, pager->pages[page_num])) {
        return false;
    }
    
    off_t current_file_length = lseek(pager->fd, (off_t) 0, SEEK_END);
    if (current_file_length < 0) {
        perror("pager_flush_page");
        return false;
    }

    if (!page_mark_clean(pager->pages[page_num])) {
        return false;
    }

    if (current_file_length > pager->file_length) {
        pager->file_length = (size_t) current_file_length;
    }
    
    return true;       
}

/* Free pager component and caches pages. */
void pager_free(Pager *pager) {
    if (pager != NULL) {
        for (uint32_t i = 0; i < MAX_PAGES; i++) {
            if (pager->pages[i] != NULL) {
                page_free(pager->pages[i]);
                pager->pages[i] = NULL;
            }
        }
        free(pager);
    }
}