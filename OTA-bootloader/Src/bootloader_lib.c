#include "bootloader_lib.h"

#include "stm32f407xx.h"
#include "stm32f4xx_hal.h"
#include "stm32f4xx_hal_flash.h"
#include "stm32f4xx_hal_flash_ex.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdbool.h>

static inline uint32_t read_flash_word(uint32_t address);
static uint32_t byte_crc32(const uint8_t *data, uint32_t size);
static uint32_t word_crc32(uint32_t address, uint32_t size);
static uint32_t meta_highest_seq(void);
static uint32_t meta_find_next_free_slot(void);

/**
 * @brief Read a 32-bit word from flash.
 * @param address must be 4-byte aligned.
 * @return the 32-bit value at address.
 */
static inline uint32_t read_flash_word(uint32_t address) {
    return *(volatile uint32_t *)address;
}

/**
 * @brief CRC32 of a RAM buffer using the hardware CRC unit.
 * @param data buffer to checksum.
 * @param size number of bytes in data.
 * @return CRC32 value.
 *
 * @note The F4 CRC unit consumes a 32-bit word MSB-first. Words are
 *       assembled big-endian so the hardware sees bytes in memory order.
 *       A trailing 1-3 bytes are zero-padded, matching the host-side packer.
 */
static uint32_t byte_crc32(const uint8_t *data, uint32_t size) {
    CRC->CR = CRC_CR_RESET;

    uint32_t i = 0;
    while (i + 4 <= size) {
        uint32_t word = ((uint32_t)data[i]     << 24)
                      | ((uint32_t)data[i + 1] << 16)
                      | ((uint32_t)data[i + 2] << 8)
                      |  (uint32_t)data[i + 3];
        CRC->DR = word;
        i += 4;
    }

    if (i < size) {
        uint32_t word = 0;
        for (uint32_t j = 0; i + j < size; j++) {
            word |= (uint32_t)data[i + j] << (24 - 8 * j);
        }
        CRC->DR = word;
    }

    uint32_t v = CRC->DR;
    CRC->CR = CRC_CR_RESET;
    return v;
}

/**
 * @brief CRC32 of a flash region using the hardware CRC unit.
 * @param address start address (4-byte aligned for the word loop).
 * @param size number of bytes to checksum.
 * @return CRC32 value.
 *
 * @note Flash words are byte-swapped so the CRC unit consumes bytes in memory
 *       order (MSB-first). A trailing 1-3 bytes are zero-padded to a word.
 */
static uint32_t word_crc32(uint32_t address, uint32_t size) {
    CRC->CR = CRC_CR_RESET;

    uint32_t i = 0;
    while (i + 4 <= size) {
        CRC->DR = __REV(read_flash_word(address + i));
        i += 4;
    }

    if (i < size) {
        uint32_t word = 0;
        for (uint32_t j = 0; i + j < size; j++) {
            word |= (uint32_t)(*(volatile const uint8_t *)(address + i + j)) << (24 - 8 * j);
        }
        CRC->DR = word;
    }

    uint32_t v = CRC->DR;
    CRC->CR = CRC_CR_RESET;
    return v;
}

/**
 * @brief Verify firmware CRC of a whole slot by reading back from flash.
 * @param block which slot to verify (BLOCK_A / BLOCK_B).
 * @param firmware_size image length in bytes.
 * @param expected_crc correct CRC32 value.
 * @return true if the slot's image CRC matches expected_crc.
 */
bool verify_firmware_block(flash_block_t block, uint32_t firmware_size, uint32_t expected_crc) {
    if (firmware_size == 0 || firmware_size > OTA_MAX_IMAGE_SIZE) return false;
    uint32_t address = (block == BLOCK_A) ? BLOCK_A_BEGIN : BLOCK_B_BEGIN;
    address += IMAGE_OFFSET;
    return word_crc32(address, firmware_size) == expected_crc;
}

/**
 * @brief Verify CRC of a chunk still in RAM (before writing to flash).
 * @param data chunk data of a firmware.
 * @param size size of a chunk.
 * @param expected_crc correct CRC32 value.
 * @return true if the chunk's CRC matches expected_crc.
 */
bool verify_firmware_chunk(uint8_t *data, uint32_t size, uint32_t expected_crc) {
    if (size == 0) return false;
    return byte_crc32(data, size) == expected_crc;
}

/**
 * @brief Erase a single flash sector.
 * @param sector FLASH_SECTOR_x (0..7 on F407xE).
 */
HAL_StatusTypeDef erase_flash_sector(uint8_t sector) {
    HAL_FLASH_Unlock();

    FLASH_EraseInitTypeDef erase_init;
    erase_init.TypeErase    = FLASH_TYPEERASE_SECTORS;
    erase_init.Banks        = FLASH_BANK_1;
    erase_init.Sector       = sector;
    erase_init.NbSectors    = 1; // one sector per call
    erase_init.VoltageRange = FLASH_VOLTAGE_RANGE_3;

    uint32_t sector_err = 0;
    HAL_StatusTypeDef s = HAL_FLASHEx_Erase(&erase_init, &sector_err);
    if (s != HAL_OK) {
        HAL_FLASH_Lock();
        return HAL_ERROR;
    }
    /* HAL returns 0xFFFFFFFF in sector_err on success. */
    if (sector_err != 0xFFFFFFFFU) {
        HAL_FLASH_Lock();
        return HAL_ERROR;
    }

    HAL_FLASH_Lock();
    return HAL_OK;
}

/**
 * @brief Erase all sectors spanned by a slot.
 * @param block which slot to erase (BLOCK_A / BLOCK_B).
 * @return HAL_OK on success, HAL_ERROR otherwise.
 */
HAL_StatusTypeDef erase_block(flash_block_t block) {
    uint8_t first;
    uint8_t count;
    if (block == BLOCK_A) { first = BLOCK_A_SECTOR; count = BLOCK_A_SECTOR_COUNT; }
    else                   { first = BLOCK_B_SECTOR; count = BLOCK_B_SECTOR_COUNT; }

    for (uint8_t i = 0; i < count; i++) {
        if (erase_flash_sector(first + i) != HAL_OK) return HAL_ERROR;
    }
    return HAL_OK;
}

/**
 * @brief Write a byte buffer to flash using byte-program mode.
 * @param address starting address.
 * @param data pointer to a data buffer.
 * @param size size of a data buffer.
 * @return HAL_OK on success, HAL_ERROR otherwise.
 * @note Caller must erase the range first and keep the address inside a slot / META region.
 */
HAL_StatusTypeDef write_flash(uint32_t address, uint8_t *data, uint32_t size) {
    if (size == 0 || size > OTA_MAX_IMAGE_SIZE) return HAL_ERROR;

    HAL_FLASH_Unlock();
    for (uint32_t i = 0; i < size; i++) {
        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_BYTE, address + i, data[i]) != HAL_OK) {
            HAL_FLASH_Lock();
            return HAL_ERROR;
        }
    }
    HAL_FLASH_Lock();
    return HAL_OK;
}

static uint32_t block_base(flash_block_t block) {
    return (block == BLOCK_A) ? BLOCK_A_BEGIN : BLOCK_B_BEGIN;
}

/**
 * @brief Write the image header at a slot's base.
 * @param block which slot the header belongs to.
 * @param header pointer to app_header_t struct to save.
 * @return HAL_OK on success, HAL_ERROR otherwise.
 *
 * @note Image bytes are written separately during the update flow. The slot
 *       must already be erased before the header is committed.
 */
HAL_StatusTypeDef write_app_header(flash_block_t block, const app_header_t *header) {
    if (!is_header_valid(header)) return HAL_ERROR;

    /* Header lives in the first IMAGE_OFFSET bytes of the slot.
     * The slot must already be erased by the update flow before the
     * header is committed, we do NOT erase here to avoid wiping image
     * bytes that may already have been written.
     */
    return write_flash(block_base(block), (uint8_t *)header, sizeof(*header));
}

/**
 * @brief Structural header validation (no image CRC check).
 * @param header pointer to app_header_t struct to validate.
 * @return true if magic and size are valid.
 */
bool is_header_valid(const app_header_t *header) {
    if (header->magic != OTA_MAGIC) return false;
    if (header->size == 0 || header->size > OTA_MAX_IMAGE_SIZE) return false;
    return true;
}

/**
 * @brief Full validation: structural check + read-back CRC of the image.
 * @param block which slot the header belongs to.
 * @param header pointer to app_header_t struct to validate.
 * @return true if the header is structurally valid and the image CRC matches.
 */
bool header_validate_image(flash_block_t block, const app_header_t *header) {
    if (!is_header_valid(header)) return false;
    uint32_t base = block_base(block) + IMAGE_OFFSET;
    return word_crc32(base, header->size) == header->crc;
}

/**
 * @brief Load the app header from a slot's base into *header.
 * @param block which slot to read from.
 * @param header pointer to app_header_t struct to save data to.
 * @return true if structurally valid.
 */
bool get_app_header(flash_block_t block, app_header_t *header) {
    memcpy(header, (const void *)block_base(block), sizeof(*header));
    return is_header_valid(header);
}

// Boot metadata (META sector)

// A record is "blank" when its magic field reads 0xFFFFFFFF (erased flash)
static bool meta_record_blank(uint32_t slot) {
    return read_flash_word(META_BEGIN + slot * META_RECORD_SIZE) == 0xFFFFFFFFU;
}

static bool meta_record_valid(const boot_meta_t *r) {
    if (r->magic != META_MAGIC) return false;
    uint32_t c = byte_crc32((const uint8_t *)r, offsetof(boot_meta_t, crc));
    return c == r->crc;
}

/**
 * @brief Find the first free (0xFFFFFFFF) record slot.
 * @return slot index, or META_RECORDS if the ring is full.
 */
static uint32_t meta_find_next_free_slot(void) {
    for (uint32_t i = 0; i < META_RECORDS; i++) {
        if (meta_record_blank(i)) return i;
    }
    return META_RECORDS;
}

/**
 * @brief Highest valid seq currently in the META sector.
 * @return the highest seq value, or 0 if no valid record exists.
 */
static uint32_t meta_highest_seq(void) {
    uint32_t best = 0;
    for (uint32_t i = 0; i < META_RECORDS; i++) {
        boot_meta_t r;
        memcpy(&r, (const void *)(META_BEGIN + i * META_RECORD_SIZE), sizeof r);
        if (meta_record_valid(&r) && r.seq > best) best = r.seq;
    }
    return best;
}

/**
 * @brief Read the newest valid META record.
 * @param out pointer to boot_meta_t struct to save data to.
 * @param meta_address address of latest boot_meta_t, pass NULL if you don't need it.
 * @return true if a valid record was found.
 */
bool meta_read_latest(boot_meta_t *out, uint32_t *meta_address) {
    bool found = false;
    uint32_t best_seq = 0;
    uint32_t best_address = 0x0;
    boot_meta_t best;

    for (uint32_t i = 0; i < META_RECORDS; i++) {
        boot_meta_t r;
        uint32_t address = META_BEGIN + i * META_RECORD_SIZE;
        memcpy(&r, (const void *)(address), sizeof r);

        if (!meta_record_valid(&r)) continue;

        if (!found || r.seq > best_seq) {
            best = r;
            best_seq = r.seq;
            best_address = address;
            found = true;
        }
    }
    if (found) {
        *out = best;
        if (meta_address != NULL) *meta_address = best_address;
    }

    return found;
}

/**
 * @brief Compact the META sector by erasing it and rewriting the latest record.
 * @param latest pointer to the latest valid boot_meta_t record.
 * @return HAL_OK on success, HAL_ERROR otherwise.
 *
 * @note Called only when the ring is full. The latest record is passed in so
 *       we don't lose it across the erase.
 */
HAL_StatusTypeDef meta_compact_and_erase(const boot_meta_t *latest) {
    if (erase_flash_sector(META_SECTOR) != HAL_OK) return HAL_ERROR;

    boot_meta_t rec = *latest;
    rec.seq = 1;
    rec.crc = byte_crc32((const uint8_t *)&rec, offsetof(boot_meta_t, crc));
    return write_flash(META_BEGIN, (uint8_t *)&rec, sizeof rec);
}

/**
 * @brief Append a new META record without erasing to commit.
 * @param m pointer to boot_meta_t record to append.
 * @return HAL_OK on success, HAL_ERROR otherwise.
 *
 * @note Writes to the next free slot. Compacts only when the ring is full.
 */
HAL_StatusTypeDef meta_write(const boot_meta_t *m) {
    uint32_t slot = meta_find_next_free_slot();

    if (slot >= META_RECORDS) {
        // Ring full, we will erase meta and store latest record
        boot_meta_t latest;

        if (!meta_read_latest(&latest, NULL)) return HAL_ERROR;
        if (meta_compact_and_erase(&latest) != HAL_OK) return HAL_ERROR;
        slot = 1;  // reset slot value
    }

    boot_meta_t rec = *m;
    rec.magic = META_MAGIC;
    rec.seq   = meta_highest_seq() + 1;
    rec.crc   = byte_crc32((const uint8_t *)&rec, offsetof(boot_meta_t, crc));

    return write_flash(META_BEGIN + slot * META_RECORD_SIZE,
                       (uint8_t *)&rec, sizeof rec);
}

/**
 * @brief Jump to the beginning of application in specified block.
 * @param block A or B
 *
 * @note Disables interrupts, changes vtable with stack, enables interrupts and 
 *       executes appliaction.
 */
void vtor_jump(flash_block_t block) {
    __disable_irq();
    
    uint32_t block_base = (block == BLOCK_A) ? BLOCK_A_BEGIN : BLOCK_B_BEGIN;

    uint32_t *vt = (uint32_t *)(block_base + IMAGE_OFFSET);
    SCB->VTOR = (uint32_t)vt;

    __set_MSP(vt[0]);
    __enable_irq();
    ((void (*)(void))vt[1])(); // We call app's entry function
}