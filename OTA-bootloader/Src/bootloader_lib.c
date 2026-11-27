#include "bootloader_lib.h"

#include "stm32f407xx.h"
#include "stm32f4xx_hal.h"
#include "stm32f4xx_hal_def.h"
#include "stm32f4xx_hal_flash.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>
#include <stdbool.h>

bool verify_firmware_block(flash_block_t block, uint32_t firmware_size, uint32_t expected_crc);
bool verify_firmware_chunk(uint8_t *data, uint32_t size, uint32_t expected_crc);
HAL_StatusTypeDef erase_flash_sector(uint8_t sector);
HAL_StatusTypeDef write_flash(uint32_t address, uint8_t *data, uint32_t size);
inline HAL_StatusTypeDef write_app_header(const app_header_t *header);
bool is_header_valid(const app_header_t *header);
bool get_app_header(app_header_t *header);

/**
 * @brief Read data at given address
 *
 * @param address address to read from
 *
 * @return value at address
 */
static inline uint32_t read_flash_word(uint32_t address) {
    return *(volatile uint32_t*)address;
}

/**
 * @brief Verify firmware CRC checksum by block
 *
 * @param block which block verify (A/B)
 * @param firmware_size size of a firmware to check
 * @param expected_crc correct CRC checksum
 *
 * @return bool
 */
bool verify_firmware_block(flash_block_t block, uint32_t firmware_size, uint32_t expected_crc) {
    uint32_t address = (block == BLOCK_A) ? BLOCK_A_BEGIN : BLOCK_B_BEGIN;

    CRC->CR = CRC_CR_RESET; // Reset before work

    uint32_t i = 0;
    while (i < firmware_size) {
        uint32_t value = read_flash_word(address + i);

        for (uint8_t j = 0; j < 4; j++) {
            CRC->DR = (uint8_t)(value & 0xFF);
            value >>= 8U;
        }

        i += 4;
    }

    uint32_t crc_value = CRC->DR;
    CRC->CR = CRC_CR_RESET; // Reset after work

    return (crc_value == expected_crc) ? true : false;
}

/**
 * @brief Verify firmware CRC checksum by 1 KB chunks (chunk size = CHUNK_SIZE)
 *
 * @param data chunk data of a firmware
 * @param size size of a chunk
 * @param expected_crc correct CRC checksum
 *
 * @return bool
 */
bool verify_firmware_chunk(uint8_t *data, uint32_t size, uint32_t expected_crc) {
    CRC->CR = CRC_CR_RESET;

    for (uint32_t i = 0; i < size; i++) CRC->DR = data[i];

    uint32_t crc_value = CRC->DR;
    CRC->CR = CRC_CR_RESET; // Reset after work

    return (crc_value == expected_crc) ? true : false;
}

/**
 * @brief Erase flash sector data
 *
 * @param sector number of a sector
 *
 * @return bool
 */
HAL_StatusTypeDef erase_flash_sector(uint8_t sector) {
    HAL_FLASH_Unlock();

    FLASH_EraseInitTypeDef erase_init;
    erase_init.TypeErase    = FLASH_TYPEERASE_SECTORS;
    erase_init.VoltageRange = FLASH_VOLTAGE_RANGE_3;
    erase_init.NbSectors    = (sector == META_SECTOR) ? 1 : BANKSN_SECTORS;
    erase_init.Sector       = sector;

    uint32_t sector_err;
    if (HAL_FLASHEx_Erase(&erase_init, &sector_err) == HAL_ERROR) {
        HAL_FLASH_Lock();
        return HAL_FLASH_GetError();
    }

    HAL_FLASH_Lock();
    return HAL_OK;
}

/**
 * @brief Write firmware data to flash memory
 *
 * @param address starting address
 * @param sector flash sector
 * @param data pointer to a data buffer
 * @param size size of a data buffer
 *
 * @return HAL_StatusTypeDef
 */
HAL_StatusTypeDef write_flash(uint32_t address, uint8_t *data, uint32_t size) {
    if (size >= OTA_MAX_IMAGE_SIZE) return HAL_ERROR; // Buffer bigger than block

    HAL_FLASH_Unlock();

    // Writeing to block checking the size
    uint32_t i = 0;
    while (i < size && (address + i) - address < OTA_MAX_IMAGE_SIZE) {
        HAL_StatusTypeDef s = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, address + i, data[i]);
        i += 4;

        if (s == HAL_ERROR) {
            HAL_FLASH_Lock();
            return HAL_FLASH_GetError();
        }
    }

    HAL_FLASH_Lock();
    return HAL_OK;
}

/**
 * @brief Erase meta flash sector and then write header to a flash memory
 *
 * @param header pointer to app_header_t struct which will be saved
 *
 * @return bool true - success, false - failure
 */
inline HAL_StatusTypeDef write_app_header(const app_header_t *header) {
    if (erase_flash_sector(META_SECTOR) == HAL_ERROR) return HAL_ERROR; // TODO: Is it correct ?

    return write_flash(META_BEGIN, (uint8_t *)header, sizeof(*header));
}

/**
 * @brief Validate header based on it's data
 *
 * @param header pointer to app_header_t struct to validate
 *
 * @return bool true - success, false - failure
 */
bool is_header_valid(const app_header_t *header) {
    return header->magic == OTA_MAGIC &&
           header->size > 0 && header->size <= OTA_MAX_IMAGE_SIZE;
           // add when crc function implemented  && header->crc ==
}

/**
 * @brief Get app header from flash memory
 *
 * @param header pointer to app_header_t struct to save data to
 *
 * @return bool true - success, false - failure
 */
bool get_app_header(app_header_t *header) {
    memcpy(header, (void *)META_BEGIN, sizeof(*header));

    return (is_header_valid(header)) ? true : false;
}
