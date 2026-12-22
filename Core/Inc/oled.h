/**
  ******************************************************************************
  * @file    oled.h
  * @brief   SSD1306 128x64 I2C OLED 精简驱动 / 文本行显示（6x8 字体）
  *
  *  说明：
  *   - 仅用于自检结果展示，不含任何业务逻辑：自检期间用 OLED_PrintLine 逐行追加
  *     （超过 8 行向上滚动）；分页显示时用 OLED_ShowLines 整页重绘 8 行。
  *   - 所有 I2C 操作为带超时的阻塞调用（HAL_I2C_Mem_Write）；OLED 未接/无应答/
  *     总线卡死时函数直接返回错误，不阻塞、不影响调用方流程。
  *   - SSD1306 没有寄存器地址：HAL_I2C_Mem_Write 的 MemAddress 就是控制字节
  *     （0x00 = 命令流，0x40 = 数据流），pData 只放命令/数据本身，不能再带控制字节。
  *   - 不动态分配内存，不使用浮点/printf。
  ******************************************************************************
  */
#ifndef __OLED_H
#define __OLED_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32f1xx_hal.h"

/* ------------------------- 屏参配置（可修改） ------------------------- */
#define OLED_I2C_ADDR       0x78U   /* I2C 写地址（8 位）：7 位 0x3C << 1 */
#define OLED_CTRL_CMD       0x00U   /* 控制字节：命令流 */
#define OLED_CTRL_DATA      0x40U   /* 控制字节：数据流（GDDRAM） */
#define OLED_WIDTH          128U    /* 像素宽（列） */
#define OLED_HEIGHT         64U     /* 像素高（行） */
#define OLED_PAGES          (OLED_HEIGHT / 8U)  /* 页数 = 8 */
#define OLED_I2C_TIMEOUT    100U    /* 单次 I2C 传输超时 (ms)：100kHz 下 129 字节约 12ms，留足余量 */

/* 编译期开关：置 1 时把 OLED 所用 I2C1 的速率从 400 kHz 降到 100 kHz
   （模块上拉偏弱/连线较长导致 400 kHz 字节错乱时打开）；I2C2 不受影响。 */
#define OLED_I2C_USE_100K   0
#define OLED_I2C_CLOCK_HZ   (OLED_I2C_USE_100K ? 100000U : 400000U)

#define OLED_CHAR_W         6U      /* 字符宽（5x7 字形 + 1 列间隔） */
#define OLED_FONT_H         8U      /* 字符高（1 页） */
#define OLED_COLS           (OLED_WIDTH / OLED_CHAR_W)  /* 每行字符数 = 21 */

/* ------------------------------ 接口 ------------------------------ */
/* @brief 初始化 OLED。成功返回 HAL_OK；无应答/失败返回 HAL_ERROR，不阻塞。
   @param hi2c 使用的 I2C 句柄（本工程为 &hi2c1）。 */
HAL_StatusTypeDef OLED_Init(I2C_HandleTypeDef *hi2c);

/* @brief 清屏并清空文本缓冲区（整屏 8 页置为待发送，仅此一次全发）。 */
void OLED_Clear(void);

/* @brief 追加一行文本（最多 21 字符，超出截断；小写自动转大写）：
    - 屏幕内逐页只发送有变化的页（新行通常只发 1 页）；
    - 文本超过 8 行时向上滚动一行，此时 8 页全部重发一次。 */
void OLED_PrintLine(const char *s);

/* @brief 整页重绘（分页显示用）：lines[0..count-1] 依次显示在第 0..count-1 行，
    其余行清空；count 最大 8（超出截断），lines 为 NULL 或某行为 NULL 时对应行留空。
    - 文本规则同 OLED_PrintLine（最多 21 字符、小写转大写、非法字符转 '@'）；
    - 8 页全部发送（每次调用整屏 8 页重画，不依赖脏页）；不滚动。 */
void OLED_ShowLines(const char *const *lines, uint8_t count);

/* @brief 返回自最近一次 OLED_Init() 起累计的 I2C 写失败次数（供串口诊断）。
    初始化失败时也计入；OLED 未初始化/未接时该计数不再增长。 */
uint32_t OLED_GetI2CErrorCount(void);

#ifdef __cplusplus
}
#endif

#endif /* __OLED_H */
