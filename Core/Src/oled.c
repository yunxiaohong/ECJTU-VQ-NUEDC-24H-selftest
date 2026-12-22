/**
  ******************************************************************************
  * @file    oled.c
  * @brief   SSD1306 128x64 I2C OLED 精简驱动 / 文本行显示（6x8 字体）
  *
  *  实现要点：
  *   - 显存 g_gddram 按“页”组织：8 页 × 128 列，每页对应一行文字（6x8 字体）。
  *   - I2C 控制字节通过 HAL_I2C_Mem_Write 的 MemAddress 发送（0x00 命令流 /
  *     0x40 数据流），pData 只放命令或 GDDRAM 数据本身，不能再带控制字节。
  *   - 寻址采用页寻址模式（0x20 0x02）：每页先发 0xB0|页、0x00、0x10，
  *     再连续写 128 字节数据。
  *   - OLED_PrintLine 用 8 位脏页位图只发送内容有变化的页（追加一行通常只发 1 页）；
  *     行号超过 8 时显存内向上滚动一行，并发送全部 8 页一次。
  *   - OLED_ShowLines 为分页显示接口：一次重画 8 行，并把全部 8 页发送到屏幕。
  *   - 所有 I2C 调用带超时（OLED_I2C_TIMEOUT）；失败即返回，不阻塞自检；
  *     失败次数累计到 g_i2c_err（OLED_GetI2CErrorCount 可读）；连续失败达到
  *     OLED_I2C_ERR_MAX 次后停用 OLED，不再发起 I2C 访问。
  *   - 6x8 字体只含 ASCII 0x20..0x5F（64 个字形 × 5 字节 = 320 字节），
  *     小写字母转大写、超出范围的字符用 '@' 代替。
  ******************************************************************************
  */
#include "oled.h"

#include <string.h>

/* 6x8 字体：列优先（每字节一列，bit0 为顶部像素），5 列字形 + 1 列间隔。
   覆盖 ASCII 0x20..0x5F 共 64 个字形；小写由 oled_draw_row 转为大写；
   不在范围/无字形的字符显示 '@'。
   字形表顺序：SP ! " # $ % & ' ( ) * + , - . / 0-9 : ; < = > ? @ A-Z [ \ ] ^ _（每行 5 字节）。 */
static const uint8_t g_font[64][5] =
{
  {0x00U, 0x00U, 0x00U, 0x00U, 0x00U}, /* 0x20 空格 */
  {0x00U, 0x00U, 0x5FU, 0x00U, 0x00U}, /* '!' */
  {0x06U, 0x06U, 0x00U, 0x06U, 0x06U}, /* '"' */
  {0x14U, 0x7FU, 0x14U, 0x7FU, 0x14U}, /* '#' */
  {0x04U, 0x04U, 0x04U, 0x04U, 0x04U}, /* '$'（占位，无 $ 字形） */
  {0x12U, 0x19U, 0x05U, 0x03U, 0x13U}, /* '%' */
  {0x1BU, 0x05U, 0x05U, 0x04U, 0x1AU}, /* '&' */
  {0x00U, 0x00U, 0x06U, 0x00U, 0x00U}, /* '\'' */
  {0x00U, 0x0EU, 0x00U, 0x11U, 0x0EU}, /* '(' */
  {0x00U, 0x0EU, 0x11U, 0x00U, 0x0EU}, /* ')'（占位） */
  {0x0AU, 0x04U, 0x1FU, 0x04U, 0x0AU}, /* '*' */
  {0x04U, 0x04U, 0x1FU, 0x04U, 0x04U}, /* '+' */
  {0x00U, 0x00U, 0x40U, 0x30U, 0x00U}, /* ',' */
  {0x04U, 0x04U, 0x04U, 0x04U, 0x04U}, /* '-' */
  {0x00U, 0x00U, 0x30U, 0x00U, 0x00U}, /* '.' */
  {0x00U, 0x10U, 0x0EU, 0x01U, 0x00U}, /* '/' */
  {0x3EU, 0x51U, 0x49U, 0x45U, 0x3EU}, /* '0' */
  {0x00U, 0x42U, 0x7FU, 0x40U, 0x00U}, /* '1' */
  {0x42U, 0x61U, 0x51U, 0x49U, 0x46U}, /* '2' */
  {0x21U, 0x41U, 0x45U, 0x4BU, 0x31U}, /* '3' */
  {0x18U, 0x14U, 0x12U, 0x7FU, 0x10U}, /* '4' */
  {0x27U, 0x45U, 0x45U, 0x45U, 0x39U}, /* '5' */
  {0x3CU, 0x4AU, 0x49U, 0x49U, 0x30U}, /* '6' */
  {0x01U, 0x01U, 0x79U, 0x05U, 0x03U}, /* '7' */
  {0x36U, 0x49U, 0x49U, 0x49U, 0x36U}, /* '8' */
  {0x06U, 0x49U, 0x49U, 0x29U, 0x1EU}, /* '9' */
  {0x00U, 0x00U, 0x36U, 0x00U, 0x00U}, /* ':' */
  {0x00U, 0x00U, 0x34U, 0x00U, 0x00U}, /* ';'（占位） */
  {0x00U, 0x0CU, 0x12U, 0x12U, 0x12U}, /* '<'（占位） */
  {0x14U, 0x14U, 0x14U, 0x14U, 0x14U}, /* '=' */
  {0x12U, 0x12U, 0x12U, 0x0CU, 0x00U}, /* '>'（占位） */
  {0x02U, 0x01U, 0x51U, 0x09U, 0x06U}, /* '?' */
  {0x32U, 0x49U, 0x79U, 0x41U, 0x3EU}, /* '@'（用作非法字符替代） */
  {0x7EU, 0x11U, 0x11U, 0x11U, 0x7EU}, /* 'A' */
  {0x7FU, 0x49U, 0x49U, 0x49U, 0x36U}, /* 'B' */
  {0x3EU, 0x41U, 0x41U, 0x41U, 0x22U}, /* 'C' */
  {0x7FU, 0x41U, 0x41U, 0x22U, 0x1CU}, /* 'D' */
  {0x7FU, 0x49U, 0x49U, 0x49U, 0x41U}, /* 'E' */
  {0x7FU, 0x09U, 0x09U, 0x09U, 0x01U}, /* 'F' */
  {0x3EU, 0x41U, 0x49U, 0x49U, 0x7AU}, /* 'G' */
  {0x7FU, 0x08U, 0x08U, 0x08U, 0x7FU}, /* 'H' */
  {0x00U, 0x41U, 0x7FU, 0x41U, 0x00U}, /* 'I' */
  {0x20U, 0x40U, 0x41U, 0x3FU, 0x01U}, /* 'J' */
  {0x7FU, 0x08U, 0x14U, 0x22U, 0x41U}, /* 'K' */
  {0x7FU, 0x40U, 0x40U, 0x40U, 0x40U}, /* 'L' */
  {0x7FU, 0x02U, 0x0CU, 0x02U, 0x7FU}, /* 'M' */
  {0x7FU, 0x04U, 0x08U, 0x10U, 0x7FU}, /* 'N' */
  {0x3EU, 0x41U, 0x41U, 0x41U, 0x3EU}, /* 'O' */
  {0x7FU, 0x09U, 0x09U, 0x09U, 0x06U}, /* 'P' */
  {0x3EU, 0x41U, 0x51U, 0x21U, 0x5EU}, /* 'Q' */
  {0x7FU, 0x09U, 0x19U, 0x29U, 0x46U}, /* 'R' */
  {0x46U, 0x49U, 0x49U, 0x49U, 0x31U}, /* 'S' */
  {0x01U, 0x01U, 0x7FU, 0x01U, 0x01U}, /* 'T' */
  {0x3FU, 0x40U, 0x40U, 0x40U, 0x3FU}, /* 'U' */
  {0x1FU, 0x20U, 0x40U, 0x20U, 0x1FU}, /* 'V' */
  {0x3FU, 0x40U, 0x38U, 0x40U, 0x3FU}, /* 'W' */
  {0x63U, 0x14U, 0x08U, 0x14U, 0x63U}, /* 'X' */
  {0x07U, 0x08U, 0x70U, 0x08U, 0x07U}, /* 'Y' */
  {0x61U, 0x51U, 0x49U, 0x45U, 0x43U}, /* 'Z' */
  {0x7FU, 0x41U, 0x41U, 0x00U, 0x00U}, /* '[' */
  {0x01U, 0x06U, 0x18U, 0x60U, 0x40U}, /* '\\' */
  {0x00U, 0x00U, 0x41U, 0x41U, 0x7FU}, /* ']' */
  {0x04U, 0x02U, 0x01U, 0x02U, 0x04U}, /* '^' */
  {0x40U, 0x40U, 0x40U, 0x40U, 0x40U}  /* '_' */
};

/* 显存：按页存储，每页 128 字节；本工程 1 行文本 = 1 页（每页前 126 列有效）。 */
static uint8_t g_gddram[OLED_PAGES * OLED_WIDTH];

/* 脏页位图：bit n = 第 n 页与屏幕内容不一致，需要发送；发送成功后才清位。
   初始化失败时 g_hi2c 置 NULL，之后所有调用立即返回错误；单次 I2C 有超时上界。 */
static uint8_t g_dirty = 0xFFU;
static I2C_HandleTypeDef *g_hi2c = NULL;  /* OLED 使用的 I2C 句柄；NULL = 不可用 */
static uint8_t g_row = 0U;                /* 下一个要写入的行号（0 起） */

/* 命令发送缓冲：最多 32 条命令（不含控制字节，控制字节由 MemAddress 发送） */
static uint8_t g_cmd_buf[32];
static uint32_t g_i2c_err = 0U;        /* 自最近一次 OLED_Init 起 I2C 写失败次数 */
static uint8_t g_consec_err = 0U;      /* 连续失败次数，成功一次即清零 */

#define OLED_I2C_ERR_MAX  8U           /* 连续失败达到此次数后停用 OLED */

/* ------------------------------------------------------------------------- */
/* 底层写：ctrl = 控制字节（OLED_CTRL_CMD / OLED_CTRL_DATA），作为 MemAddress   */
/* 由 HAL 先于数据发出；data 只含命令或数据本身。失败计数并返回 HAL_ERROR。       */
/* ------------------------------------------------------------------------- */
static HAL_StatusTypeDef oled_write(uint8_t ctrl, const uint8_t *data, uint16_t len)
{
  if ((g_hi2c == NULL) || (data == NULL) || (len == 0U))
  {
    return HAL_ERROR;
  }
  /* HAL 的 pData 形参不是 const；这里只写不改，故可安全去 const */
  if (HAL_I2C_Mem_Write(g_hi2c, OLED_I2C_ADDR, ctrl, I2C_MEMADD_SIZE_8BIT,
                        (uint8_t *)data, len, OLED_I2C_TIMEOUT) != HAL_OK)
  {
    g_i2c_err++;
    if (g_consec_err < OLED_I2C_ERR_MAX)
    {
      g_consec_err++;
    }
    if (g_consec_err >= OLED_I2C_ERR_MAX)
    {
      g_hi2c = NULL;   /* 总线连续出错：停用 OLED，避免后续调用反复等超时 */
    }
    return HAL_ERROR;
  }
  g_consec_err = 0U;
  return HAL_OK;
}

/* ------------------------------------------------------------------------- */
/* 发送一条或多条命令字节（控制字节 0x00 由 MemAddress 发出，不放进数据缓冲）。  */
/* ------------------------------------------------------------------------- */
static HAL_StatusTypeDef oled_cmd(const uint8_t *cmd, uint16_t len)
{
  if ((cmd == NULL) || (len == 0U) || (len > sizeof(g_cmd_buf)))
  {
    return HAL_ERROR;
  }
  memcpy(g_cmd_buf, cmd, len);
  return oled_write(OLED_CTRL_CMD, g_cmd_buf, len);
}

/* ------------------------------------------------------------------------- */
/* 发送一页（128 字节 GDDRAM）。命令与数据都成功才清脏位，否则下次重发该页。    */
/* ------------------------------------------------------------------------- */
static HAL_StatusTypeDef oled_send_page(uint8_t page)
{
  uint8_t cmd[3];
  uint8_t *src = &g_gddram[(uint32_t)page * OLED_WIDTH];

  cmd[0] = (uint8_t)(0xB0U | page);  /* 页地址 */
  cmd[1] = 0x00U;                    /* 列低 4 位 = 0 */
  cmd[2] = 0x10U;                    /* 列高 4 位 = 0 */
  if (oled_cmd(cmd, 3U) != HAL_OK)
  {
    return HAL_ERROR;
  }
  /* 数据流：控制字节 0x40 走 MemAddress，随后 128 字节纯 GDDRAM 数据 */
  if (oled_write(OLED_CTRL_DATA, src, OLED_WIDTH) == HAL_OK)
  {
    g_dirty = (uint8_t)(g_dirty & (uint8_t)~(1U << page));
    return HAL_OK;
  }
  return HAL_ERROR;
}

/* 只发送脏页（自上次成功发送后内容有变化的页）。全部成功返回 HAL_OK。 */
static HAL_StatusTypeDef oled_flush(void)
{
  uint8_t p;
  HAL_StatusTypeDef ret = HAL_OK;

  for (p = 0U; p < OLED_PAGES; p++)
  {
    if ((g_dirty & (uint8_t)(1U << p)) != 0U)
    {
      if (oled_send_page(p) != HAL_OK)
      {
        ret = HAL_ERROR;
      }
    }
  }
  return ret;
}

/* 把一行文本（最多 21 字符）写入显存第 row 页并标记该页为脏；尾部自动留白。 */
static void oled_draw_row(uint8_t row, const char *s)
{
  uint32_t off = (uint32_t)row * OLED_WIDTH;
  uint8_t col = 0U;

  memset(&g_gddram[off], 0x00, OLED_WIDTH);
  while ((col < OLED_COLS) && (s[col] != '\0'))
  {
    char c = s[col];
    const uint8_t *glyph = g_font[0x40U - 0x20U];  /* 默认 '@'，替代非法字符 */

    if ((c >= 'a') && (c <= 'z'))
    {
      c = (char)(c - 0x20);              /* 小写转大写 */
    }
    if ((c >= 0x20) && (c <= 0x5F))
    {
      glyph = g_font[(uint8_t)(c - 0x20)];
    }
    memcpy(&g_gddram[off + (uint32_t)col * OLED_CHAR_W], glyph, 5U);
    /* 第 6 列（间隔列）已由 memset 清零 */
    col++;
  }
  g_dirty = (uint8_t)(g_dirty | (uint8_t)(1U << row));
}

/* ------------------------------------------------------------------------- */
/* 初始化：上电延时 -> 关闭显示并配置（128x64，页寻址，电荷泵）-> 清空 8 页 GDDRAM
   -> 最后才发 0xAF 开显示。任何一步失败返回 HAL_ERROR 并停用 OLED。 */
/* ------------------------------------------------------------------------- */
HAL_StatusTypeDef OLED_Init(I2C_HandleTypeDef *hi2c)
{
  static const uint8_t init_seq[] =
  {
    0xAEU,              /* 关闭显示 */
    0xD5U, 0x80U,       /* 时钟分频 / 振荡器频率 */
    0xA8U, 0x3FU,       /* 多路复用比 = 64 */
    0xD3U, 0x00U,       /* 显示偏移 = 0 */
    0x40U,              /* 起始行 = 0 */
    0x8DU, 0x14U,       /* 使能内部电荷泵 */
    0x20U, 0x02U,       /* 内存寻址模式 = 页（配合每页 0xB0|页 / 0x00 / 0x10） */
    0xA1U,              /* 段重映射：列 127 -> SEG0 */
    0xC8U,              /* COM 扫描方向：反向 */
    0xDAU, 0x12U,       /* COM 引脚硬件配置 */
    0x81U, 0xCFU,       /* 对比度 */
    0xD9U, 0xF1U,       /* 预充电周期 */
    0xDBU, 0x40U,       /* VCOMH 取消选择电平 */
    0xA4U,              /* 输出跟随 RAM 内容 */
    0xA6U               /* 正常显示（非反色） */
  };
  static const uint8_t disp_on[] = { 0xAFU };  /* 开显示：必须放在整屏清空之后 */

  g_hi2c = hi2c;
  g_row = 0U;
  g_i2c_err = 0U;
  g_consec_err = 0U;
  g_dirty = 0xFFU;
  memset(g_gddram, 0x00, sizeof(g_gddram));

  if (g_hi2c == NULL)
  {
    return HAL_ERROR;
  }

  /* 上电稳定延时（>=100 ms）后再访问 OLED */
  HAL_Delay(100U);

  /* 一次性下发初始化命令（24 字节 <= 32，此时显示仍关闭），失败则停用并返回 */
  if (oled_cmd(init_seq, (uint16_t)sizeof(init_seq)) != HAL_OK)
  {
    g_hi2c = NULL;
    return HAL_ERROR;
  }

  /* 整块 GDDRAM 清零（8 页 × 128 字节全 0），此时显示关闭，不会闪雪花 */
  if (oled_flush() != HAL_OK)
  {
    g_hi2c = NULL;
    return HAL_ERROR;
  }

  /* 清屏成功后才开显示 */
  if (oled_cmd(disp_on, (uint16_t)sizeof(disp_on)) != HAL_OK)
  {
    g_hi2c = NULL;
    return HAL_ERROR;
  }
  return HAL_OK;
}

/* ------------------------------------------------------------------------- */
/* 清屏：清空文本缓冲区并只发送有变化的页。                                     */
/* ------------------------------------------------------------------------- */
void OLED_Clear(void)
{
  g_row = 0U;
  memset(g_gddram, 0x00, sizeof(g_gddram));
  g_dirty = 0xFFU;
  (void)oled_flush();
}

/* ------------------------------------------------------------------------- */
/* 追加一行（超出 21 字符截断）；只发送有变化的页；超过 8 行向上滚动一行。       */
/* ------------------------------------------------------------------------- */
void OLED_PrintLine(const char *s)
{
  char buf[OLED_COLS + 1U];
  uint8_t n = 0U;
  uint8_t row;

  if (s == NULL)
  {
    s = "";
  }
  while ((n < OLED_COLS) && (s[n] != '\0'))
  {
    buf[n] = s[n];
    n++;
  }
  buf[n] = '\0';

  if (g_row >= OLED_PAGES)
  {
    /* 向上滚动一行：显存整体上移一页（页与行一一对应），只重画最后一行；
       滚动后 8 页内容全部改变，因此全部标记为脏。 */
    memmove(&g_gddram[0], &g_gddram[OLED_WIDTH],
            (size_t)((OLED_PAGES - 1U) * OLED_WIDTH));
    g_row = (uint8_t)(OLED_PAGES - 1U);
    g_dirty = 0xFFU;
  }
  row = g_row;
  oled_draw_row(row, buf);
  g_row = (uint8_t)(g_row + 1U);

  (void)oled_flush();   /* 仅发送脏页：新行只发 1 页；滚动后发 8 页 */
}

/* ------------------------------------------------------------------------- */
/* 整页重绘：第 0..count-1 行显示 lines 对应文本，其余行清空；8 页全部发送。      */
/* 不滚动、不检查 NULL 字符串内容；文本超 21 字符截断（同 OLED_PrintLine）。       */
/* ------------------------------------------------------------------------- */
void OLED_ShowLines(const char *const *lines, uint8_t count)
{
  uint8_t row;

  if (count > OLED_PAGES)
  {
    count = (uint8_t)OLED_PAGES;
  }
  for (row = 0U; row < OLED_PAGES; row++)
  {
    const char *s = "";
    if ((row < count) && (lines != NULL) && (lines[row] != NULL))
    {
      s = lines[row];
    }
    oled_draw_row(row, s);
  }
  g_row = (uint8_t)OLED_PAGES;   /* 整屏已写满；之后如再追加将按滚动语义处理 */
  (void)oled_flush();
}

/* ------------------------------------------------------------------------- */
/* 最近一次 OLED_Init 以来的 I2C 写失败次数（含初始化阶段的失败）。             */
/* ------------------------------------------------------------------------- */
uint32_t OLED_GetI2CErrorCount(void)
{
  return g_i2c_err;
}
