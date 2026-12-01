/* USER CODE BEGIN Header */
/**
    ******************************************************************************
    * @file                     : main.c
    * @brief                    : Main program body
    ******************************************************************************
    * @attention
    *
    * Copyright (c) 2026 STMicroelectronics.
    * All rights reserved.
    *
    * This software is licensed under terms that can be found in the LICENSE file
    * in the root directory of this software component.
    * If no LICENSE file comes with this software, it is provided AS-IS.
    *
    ******************************************************************************
    */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "bootloader_lib.h"
#include "stm32f4xx.h"
#include <stdint.h>

void SystemClock_Config(void);

/**
* @brief The application entry point.
* @retval int
*/
int main(void)
{
    /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
    HAL_Init();

    /* Configure the system clock */
    SystemClock_Config();

    /* Initialize all configured peripherals */
    __HAL_RCC_CRC_CLK_ENABLE();

    boot_meta_t meta_data;
    uint32_t address;

    while (1)
    {
        bool result = meta_read_latest(&meta_data, &address);
        if (!result) continue; // No valid meta, need to flash manually

        if (meta_data.retry_count >= META_RETRY_LIMIT) {
            meta_data.state = META_STATE_ROLLED_BACK;
            meta_data.retry_count = 0;
            meta_write(&meta_data);
            continue;
        }

        switch (meta_data.state) {
            case META_STATE_BLANK:
                meta_data.state = META_STATE_ROLLED_BACK;
                meta_data.retry_count = 0;
                meta_write(&meta_data);
                continue;

            case META_STATE_TRIAL: // We need to check image
                app_header_t app_header;
                
                if (!get_app_header(meta_data.active_slot, &app_header)) {
                    meta_data.retry_count++;
                    meta_write(&meta_data);
                    continue;
                }

                bool is_image_valid = verify_firmware_block(meta_data.active_slot, app_header.size, app_header.crc);
                if (!is_image_valid) {
                    meta_data.retry_count++;
                    meta_write(&meta_data);
                    continue;
                }

                meta_data.retry_count++;
                if (meta_write(&meta_data) != HAL_OK) {
                    return ERROR;
                }

                vtor_jump(meta_data.active_slot);
                return ERROR; // jump returned, failed trial

            case META_STATE_ROLLED_BACK: // We switch slot and prepare for trial
                meta_data.active_slot = (meta_data.active_slot == 0) ? 1 : 0;
                meta_data.state = META_STATE_TRIAL;

                meta_write(&meta_data);
                break;

            case META_STATE_CONFIRMED:
                vtor_jump(meta_data.active_slot);

                // vtor_jump ONLY returns if error happend
                meta_data.retry_count++;
                meta_write(&meta_data);

                return ERROR; 

            default:
                return ERROR;
        }
    }
}

/**
* @brief System Clock Configuration
* @retval None
*/
void SystemClock_Config(void)
{
    RCC_OscInitTypeDef RCC_OscInitStruct = {0};
    RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

    /** Configure the main internal regulator output voltage
    */
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    /** Initializes the RCC Oscillators according to the specified parameters
    * in the RCC_OscInitTypeDef structure.
    */
    RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
    RCC_OscInitStruct.HSIState = RCC_HSI_ON;
    RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    RCC_OscInitStruct.PLL.PLLState = RCC_PLL_NONE;
    if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
    {
        Error_Handler();
    }

    /** Initializes the CPU, AHB and APB buses clocks
    */
    RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                                                            |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
    RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_HSI;
    RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
    RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

    if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_0) != HAL_OK)
    {
        Error_Handler();
    }
}

/**
* @brief    This function is executed in case of error occurrence.
* @retval None
*/
void Error_Handler(void)
{
    /* USER CODE BEGIN Error_Handler_Debug */
    /* User can add his own implementation to report the HAL error return state */
    __disable_irq();
    while (1)
    {
    }
    /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT

/**
 * @brief    Reports the name of the source file and the source line number
 *                 where the assert_param error has occurred.
 * @param    file: pointer to the source file name
 * @param    line: assert_param error line source number
 * @retval None
 */
void assert_failed(uint8_t *file, uint32_t line)
{
    /* USER CODE BEGIN 6 */
    /* User can add his own implementation to report the file name and line number,
         ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
    /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
