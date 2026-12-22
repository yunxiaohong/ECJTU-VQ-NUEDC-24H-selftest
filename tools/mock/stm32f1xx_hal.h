/* 主机测试用最小 HAL 桩头文件：仅提供 oled.c 需要的类型与 HAL_I2C_Mem_Write 声明。
   不用于固件构建（固件使用 Drivers/STM32F1xx_HAL_Driver 的真实头文件）。 */
#ifndef __STM32F1XX_HAL_H
#define __STM32F1XX_HAL_H

#include <stdint.h>

typedef enum
{
  HAL_OK      = 0x00U,
  HAL_ERROR   = 0x01U,
  HAL_BUSY    = 0x02U,
  HAL_TIMEOUT = 0x03U
} HAL_StatusTypeDef;

typedef struct
{
  int dummy;
} I2C_HandleTypeDef;

#define I2C_MEMADD_SIZE_8BIT 0x00000001U

HAL_StatusTypeDef HAL_I2C_Mem_Write(I2C_HandleTypeDef *hi2c, uint16_t DevAddress,
                                    uint16_t MemAddress, uint16_t MemAddSize,
                                    uint8_t *pData, uint16_t Size, uint32_t Timeout);

void HAL_Delay(uint32_t Delay);

#endif /* __STM32F1XX_HAL_H */
