#ifndef __BOOTLOADER_LIB_H
#define __BOOTLOADER_LIB_H

#include "stm32f4xx_hal.h"

#include <stdint.h>
#include <stdbool.h>

/*
 * Flash sectors
 *
 * 0 -> 0x08000000 = K(16)   #BOOTLOADER
 * 1 -> 0x08004000 = K(16)   #BOOTLOADER
 * 2 -> 0x08008000 = K(16)   #BOOTLOADER
 * 3 -> 0x0800C000 = K(16)   #META
 * 4 -> 0x08010000 = K(64)   #BLOCK A
 * 5 -> 0x08020000 = K(128)  #BLOCK A
 * 6 -> 0x08040000 = K(128)  #BLOCK B
 * 7 -> 0x08060000 = K(128)  #BLOCK B
 */

typedef enum {
    BLOCK_A,
    BLOCK_B
} flash_block_t;

#define META_SECTOR 3
#define BLOCK_A_SECTOR 4
#define BLOCK_B_SECTOR 6

// Number of sectors spanned by each app slot used by slot erase loops
#define BLOCK_A_SECTOR_COUNT 2  // sectors 4-5
#define BLOCK_B_SECTOR_COUNT 2  // sectors 6-7

#define K(n) ((n) * 1024U) // KB
#define OTA_MAX_IMAGE_SIZE K(192)

#define CHUNK_SIZE K(1)

// Image header lives at slot base image bytes start at this offset
#define IMAGE_OFFSET 0x100U

#define META_BEGIN 0x800C000
#define META_END   0x08010000 // META_BEGIN + 16KB

#define BLOCK_A_BEGIN 0x08010000
#define BLOCK_A_END   0x08040000

#define BLOCK_B_BEGIN 0x08040000
#define BLOCK_B_END   0x08060000

// Per-image header, written at the slot base when an image is committed
typedef struct {
    uint32_t magic;      /* OTA_MAGIC                          */
    uint32_t version;    /* firmware version                   */
    uint32_t flag;       /* reserved for future use (0 for now)*/
    uint32_t size;       /* image length in bytes              */
    uint32_t crc;        /* CRC32 of the image bytes           */
} app_header_t;

#define OTA_MAGIC 0x4F544131U // "OTA1"

// Boot metadata (META sector)

#define META_MAGIC 0x4D455441U // "META"

typedef enum {
    META_STATE_BLANK       = 0xFFFFFFFFU, /* erased flash (blank) */
    META_STATE_TRIAL       = 1,           /* just written not yet confirmed */
    META_STATE_CONFIRMED   = 2,           /* app ran healthy and confirmed   */
    META_STATE_ROLLED_BACK = 3,           /* trial failed fell back to other */
} meta_state_t;

// Max failed trial boots before the bootloader rolls back
#define META_RETRY_LIMIT 3U

/*
 * One META record. The META sector holds a ring of these records,
 * the newest valid record (highest seq, magic + crc ok).
 * Torn writes produce a bad crc and are skipped, so a power cut mid-write
 * leaves the previous record intact and readable
 */
typedef struct {
    uint32_t magic;        /* META_MAGIC                        */
    uint32_t active_slot;  /* 0=A, 1=B — which slot to boot     */
    uint32_t state;        /* meta_state_t                      */
    uint32_t retry_count;  /* failed trial boots so far         */
    uint32_t seq;          /* monotonic, newest record wins     */
    uint32_t crc;          /* CRC32 of the 5 fields above       */
} boot_meta_t;

#define META_RECORD_SIZE sizeof(boot_meta_t)
#define META_RECORDS (K(16) / META_RECORD_SIZE)

bool verify_firmware_block(flash_block_t block, uint32_t firmware_size, uint32_t expected_crc);
bool verify_firmware_chunk(uint8_t *data, uint32_t size, uint32_t expected_crc);
HAL_StatusTypeDef erase_flash_sector(uint8_t sector);
HAL_StatusTypeDef write_flash(uint32_t address, uint8_t *data, uint32_t size);
HAL_StatusTypeDef write_app_header(flash_block_t block, const app_header_t *header);
bool is_header_valid(const app_header_t *header);
bool get_app_header(flash_block_t block, app_header_t *header);
bool header_validate_image(flash_block_t block, const app_header_t *header);

HAL_StatusTypeDef meta_write(const boot_meta_t *m);
bool meta_read_latest(boot_meta_t *out, uint32_t *meta_address);
HAL_StatusTypeDef meta_compact_and_erase(const boot_meta_t *latest);

void vtor_jump(flash_block_t block);

#endif
