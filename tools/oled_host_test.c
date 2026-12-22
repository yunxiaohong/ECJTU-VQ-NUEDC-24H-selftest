/* OLED 驱动主机行为测试（不依赖硬件）：
 *   - 用桩函数替换 HAL_I2C_Mem_Write，记录每次 I2C 事务并维护 8x128 屏幕模型；
 *   - 验证：初始化序列 / 逐页按需发送（不整屏刷新）/ 超过 8 行向上滚动 /
 *           小写转大写、越界字符显示 '@'、21 字符截断 / OLED 缺失与中途失败时
 *           不阻塞且不重试、失败页下次重发 / 事务参数（0x78、20ms 超时）/
 *           OLED_ShowLines 整页重绘（8 页全发、不足 8 行补空、NULL 安全、截断）。
 * 线上协议模型：HAL_I2C_Mem_Write(DevAddress=0x78, MemAddress=控制字节, 8bit, pData, Size)
 * 对应 SSD1306 线序 [0x78][控制字节 0x00|0x40][pData...]；pData 内不得再出现控制字节。
 *
 * 构建与运行（在 selftest/ 下）：
 *   gcc -std=c99 -Wall -Wextra -Werror -Itools/mock -ICore/Inc ^
 *       tools/oled_host_test.c Core/Src/oled.c -o build/oled_host_test.exe
 *   build\oled_host_test.exe
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "oled.h"

/* ------------------------- HAL 桩与屏幕模型 ------------------------- */
static uint8_t screen[OLED_PAGES][OLED_WIDTH]; /* 模拟 SSD1306 GDDRAM */
static int cmd_calls;         /* 控制字节 0x00 的命令流事务数 */
static int disp_on_calls;     /* 单独的 0xAF 开显示命令数 */
static int page_cmd_calls;    /* 页地址设置命令（1 + 3 字节）事务数 */
static int data_calls;        /* 控制字节 0x40 的整页数据事务数（成功） */
static int data_attempts;     /* 尝试发送的整页数（含失败） */
static int total_calls;
static int delay_calls;       /* HAL_Delay 调用次数 */
static uint32_t delay_total;  /* HAL_Delay 累计 ms */
static uint8_t init_stream[64]; /* 记录第一条配置命令流 */
static int init_stream_len;
static int tx_log[512];       /* 事务顺序：0=配置命令 1=页地址命令 2=数据页 3=0xAF */
static int tx_log_cnt;
static int fail_all;          /* 1 = 所有 I2C 调用失败 */
static int fail_next_data;    /* >0 = 接下来 N 次数据页写失败 */
static int bad_params;        /* 地址/存储单元/超时参数不符合预期 */
static int cur_page;          /* 最近一次页地址命令指定的页 */
static int page_history[256]; /* 成功写入的页号顺序 */
static int page_hist_count;

void HAL_Delay(uint32_t Delay)
{
  delay_calls++;
  delay_total += Delay;
}

/* 测试用到的字形（与 oled.c 的 g_font 一致；完整字形检查见 tools/font_preview.ps1） */
static const uint8_t gC[5] = {0x3EU, 0x41U, 0x41U, 0x41U, 0x22U};
static const uint8_t gL[5] = {0x7FU, 0x40U, 0x40U, 0x40U, 0x40U};
static const uint8_t gO[5] = {0x3EU, 0x41U, 0x41U, 0x41U, 0x3EU};
static const uint8_t gK[5] = {0x7FU, 0x08U, 0x14U, 0x22U, 0x41U};
static const uint8_t gP[5] = {0x7FU, 0x09U, 0x09U, 0x09U, 0x06U};
static const uint8_t gA[5] = {0x7EU, 0x11U, 0x11U, 0x11U, 0x7EU};
static const uint8_t gS[5] = {0x46U, 0x49U, 0x49U, 0x49U, 0x31U};
static const uint8_t gT[5] = {0x01U, 0x01U, 0x7FU, 0x01U, 0x01U};
static const uint8_t gE[5] = {0x7FU, 0x49U, 0x49U, 0x49U, 0x41U};
static const uint8_t gX[5] = {0x63U, 0x14U, 0x08U, 0x14U, 0x63U};
static const uint8_t gAt[5] = {0x32U, 0x49U, 0x79U, 0x41U, 0x3EU};
static const uint8_t gR[5] = {0x7FU, 0x09U, 0x19U, 0x29U, 0x46U};
static const uint8_t gY[5] = {0x07U, 0x08U, 0x70U, 0x08U, 0x07U};
static const uint8_t gN[5] = {0x7FU, 0x04U, 0x08U, 0x10U, 0x7FU};
static const uint8_t gSpace[5] = {0x00U, 0x00U, 0x00U, 0x00U, 0x00U};

HAL_StatusTypeDef HAL_I2C_Mem_Write(I2C_HandleTypeDef *hi2c, uint16_t DevAddress,
                                    uint16_t MemAddress, uint16_t MemAddSize,
                                    uint8_t *pData, uint16_t Size, uint32_t Timeout)
{
  (void)hi2c;
  if ((DevAddress != OLED_I2C_ADDR) ||
      ((MemAddress != OLED_CTRL_CMD) && (MemAddress != OLED_CTRL_DATA)) ||
      (MemAddSize != I2C_MEMADD_SIZE_8BIT) || (Timeout != OLED_I2C_TIMEOUT))
  {
    bad_params = 1;
  }
  if (Size == 0U)
  {
    bad_params = 1;
  }
  total_calls++;
  if (fail_all)
  {
    return HAL_ERROR;
  }
  /* 控制字节必须只出现在 MemAddress，不能作为 pData[0] 再发一遍 */
  if ((MemAddress == OLED_CTRL_CMD) && (pData[0] == OLED_CTRL_CMD) && (Size > 1U) &&
      (pData[1] == 0xAEU))
  {
    bad_params = 1;   /* 旧 bug：命令流被多包了一层 0x00 控制字节 */
  }
  if (MemAddress == OLED_CTRL_CMD)
  {
    /* 页地址命令（3 字节：0xB0|page, 0x00, 0x10） */
    if ((Size == 3U) && ((pData[0] & 0xF8U) == 0xB0U) &&
        (pData[1] == 0x00U) && (pData[2] == 0x10U))
    {
      page_cmd_calls++;
      cur_page = (int)(pData[0] & 0x07U);
      if (tx_log_cnt < 512) { tx_log[tx_log_cnt++] = 1; }
      return HAL_OK;
    }
    /* 单独的 0xAF 开显示 */
    if ((Size == 1U) && (pData[0] == 0xAFU))
    {
      cmd_calls++;
      disp_on_calls++;
      if (tx_log_cnt < 512) { tx_log[tx_log_cnt++] = 3; }
      return HAL_OK;
    }
    cmd_calls++;
    if ((init_stream_len == 0) && (Size > 1U) && (Size <= sizeof(init_stream)))
    {
      memcpy(init_stream, pData, Size);
      init_stream_len = (int)Size;
    }
    if (tx_log_cnt < 512) { tx_log[tx_log_cnt++] = 0; }
    return HAL_OK;
  }
  if (MemAddress == OLED_CTRL_DATA)
  {
    if ((Size != OLED_WIDTH) || (pData[0] == OLED_CTRL_DATA))
    {
      bad_params = 1;   /* 数据缓冲里不能带 0x40 前缀，且每页必须正好 128 字节 */
      return HAL_ERROR;
    }
    data_attempts++;
    if (fail_next_data > 0)
    {
      fail_next_data--;
      return HAL_ERROR;
    }
    data_calls++;
    if ((cur_page < 0) || (cur_page >= (int)OLED_PAGES))
    {
      bad_params = 1;
      return HAL_ERROR;
    }
    memcpy(screen[cur_page], pData, OLED_WIDTH);
    if (page_hist_count < (int)(sizeof(page_history) / sizeof(page_history[0])))
    {
      page_history[page_hist_count++] = cur_page;
    }
    if (tx_log_cnt < 512) { tx_log[tx_log_cnt++] = 2; }
    return HAL_OK;
  }
  bad_params = 1;
  return HAL_ERROR;
}

static void reset_counts(void)
{
  cmd_calls = 0;
  disp_on_calls = 0;
  page_cmd_calls = 0;
  data_calls = 0;
  data_attempts = 0;
  total_calls = 0;
  page_hist_count = 0;
  cur_page = -1;
  init_stream_len = 0;
  tx_log_cnt = 0;
}

/* ------------------------------ 断言辅助 ------------------------------ */
static int g_checks;
static int g_fails;

static void check(int cond, const char *what)
{
  g_checks++;
  if (!cond)
  {
    g_fails++;
    printf("  FAIL: %s\n", what);
  }
}

typedef struct
{
  char c;
  const uint8_t *g;
} GlyphRef;

static int glyph_at(int page, int col, const uint8_t g[5])
{
  return memcmp(&screen[page][col], g, 5U) == 0;
}

static int row_is_blank(int page)
{
  for (int i = 0; i < (int)OLED_WIDTH; i++)
  {
    if (screen[page][i] != 0U)
    {
      return 0;
    }
  }
  return 1;
}

static int screen_is_blank(void)
{
  for (int p = 0; p < (int)OLED_PAGES; p++)
  {
    if (!row_is_blank(p))
    {
      return 0;
    }
  }
  return 1;
}

/* page 行是否为 text 的渲染：字形 5 列 + 间隔列 1 列全 0，文本后到 127 列全 0 */
static int row_is_text(int page, const char *text, const GlyphRef *refs)
{
  int col = 0;

  for (size_t i = 0; text[i] != '\0'; i++)
  {
    const uint8_t *g = NULL;
    for (int k = 0; refs[k].c != '\0'; k++)
    {
      if (refs[k].c == text[i])
      {
        g = refs[k].g;
        break;
      }
    }
    if (g == NULL)
    {
      return -1; /* 参考表缺少该字符 */
    }
    if (!glyph_at(page, col, g))
    {
      return 0;
    }
    if (screen[page][col + 5] != 0U)
    {
      return 0; /* 间隔列必须为 0 */
    }
    col += 6;
  }
  for (int x = col; x < (int)OLED_WIDTH; x++)
  {
    if (screen[page][x] != 0U)
    {
      return 0; /* 文本之后必须留白 */
    }
  }
  return 1;
}

int main(void)
{
  static const GlyphRef refs[] = {
    {'C', gC}, {'L', gL}, {'O', gO}, {'K', gK}, {'P', gP}, {'A', gA},
    {'S', gS}, {'T', gT}, {'E', gE}, {'X', gX}, {'@', gAt}, {'R', gR},
    {'Y', gY}, {'N', gN}, {' ', gSpace}, {'\0', NULL}
  };
  I2C_HandleTypeDef hi2c;
  uint8_t saved[OLED_PAGES][OLED_WIDTH];
  int before;

  memset(&hi2c, 0, sizeof(hi2c));

  /* ---------- A. OLED 未接/无应答：Init 失败后不再发起任何 I2C，不阻塞 ---------- */
  printf("A. OLED absent / no ACK\n");
  fail_all = 1;
  memset(screen, 0, sizeof(screen));
  reset_counts();
  check(OLED_Init(&hi2c) == HAL_ERROR, "init returns HAL_ERROR when no ACK");
  check(OLED_GetI2CErrorCount() == 1U, "failed init counts as 1 I2C write error");
  before = total_calls;
  OLED_PrintLine("CLOCK PASS");
  OLED_PrintLine("LED1 PASS");
  OLED_PrintLine("KEY_PRESS WAIT");
  check(total_calls == before, "no I2C attempts after failed init");
  check(OLED_GetI2CErrorCount() == 1U, "error count frozen after failed init");
  check(screen_is_blank(), "screen model untouched after failed init");
  fail_all = 0;

  /* ---------- B. 正常初始化：先配置(显示关) -> 8 页清零 -> 最后 0xAF 开显示 ---------- */
  printf("B. init sequence\n");
  {
    static const uint8_t expect_init[] = {
      0xAEU, 0xD5U, 0x80U, 0xA8U, 0x3FU, 0xD3U, 0x00U, 0x40U,
      0x8DU, 0x14U, 0x20U, 0x02U, 0xA1U, 0xC8U, 0xDAU, 0x12U,
      0x81U, 0xCFU, 0xD9U, 0xF1U, 0xDBU, 0x40U, 0xA4U, 0xA6U
    };
    int dc_before = delay_calls;
    uint32_t dt_before = delay_total;
    int order_ok = 1;

    reset_counts();
    check(OLED_Init(&hi2c) == HAL_OK, "init returns HAL_OK");
    check((delay_calls > dc_before) && ((delay_total - dt_before) >= 100U),
          "init waits >= 100 ms before first I2C access");
    check(cmd_calls == 2, "init sends config stream + single 0xAF");
    check(disp_on_calls == 1, "0xAF sent exactly once");
    check((init_stream_len == (int)sizeof(expect_init)) &&
          (memcmp(init_stream, expect_init, sizeof(expect_init)) == 0),
          "config stream has expected bytes/order (AE..A6, page mode 0x20 0x02)");
    check(tx_log_cnt == 18, "init = 1 config + 8*(page cmd + data) + 1 display-on");
    check(tx_log[0] == 0, "config stream first (display still off)");
    for (int p = 0; p < (int)OLED_PAGES; p++)
    {
      if ((tx_log[1 + (2 * p)] != 1) || (tx_log[2 + (2 * p)] != 2))
      {
        order_ok = 0;
      }
    }
    check(order_ok, "each page: page/column command then 128 data bytes");
    check(tx_log[tx_log_cnt - 1] == 3, "0xAF is the very last init transaction");
    check(page_cmd_calls == 8, "init selects each of the 8 pages once");
    check((data_calls == 8) && (data_attempts == 8), "init clears all 8 pages");
    check(screen_is_blank(), "screen blank after init");
    check(OLED_GetI2CErrorCount() == 0U, "no I2C errors after good init");
    check(!bad_params, "address/memaddr/timeout parameters correct");
  }

  /* ---------- C. 追加一行：只发 1 页（不整屏刷新），字形与留白正确 ---------- */
  printf("C. append one line -> only 1 page\n");
  reset_counts();
  OLED_PrintLine("CLOCK PASS");
  check(data_attempts == 1, "one line sends exactly 1 page");
  check((page_hist_count == 1) && (page_history[0] == 0), "first line goes to page 0");
  check(row_is_text(0, "CLOCK PASS", refs) == 1, "page 0 renders CLOCK PASS correctly");
  check(row_is_blank(1) && row_is_blank(7), "other pages untouched");

  /* ---------- D. 追加到第 8 行：每行仅 1 页 ---------- */
  printf("D. append lines 2..8 -> 1 page each\n");
  {
    const char *lines[7] = {"C PASS", "L PASS", "O PASS", "K PASS",
                            "P PASS", "A PASS", "S PASS"};
    for (int i = 0; i < 7; i++)
    {
      reset_counts();
      OLED_PrintLine(lines[i]);
      check(data_attempts == 1, "each appended line sends 1 page");
      check((page_hist_count == 1) && (page_history[0] == i + 1), "line goes to next page");
      check(row_is_text(i + 1, lines[i], refs) == 1, "line rendered on its page");
    }
  }

  /* ---------- E. 第 9 行：向上滚动一行，8 页全部重发 ---------- */
  printf("E. 9th line -> scroll, resend 8 pages\n");
  memcpy(saved, screen, sizeof(screen));
  reset_counts();
  OLED_PrintLine("CLOCK PASS");
  check(data_attempts == 8, "scroll resends all 8 pages");
  check((page_hist_count == 8) && (page_history[0] == 0) && (page_history[7] == 7),
        "scroll sends pages 0..7 in order");
  {
    int shifted = 1;
    for (int p = 0; p < 7; p++)
    {
      if (memcmp(screen[p], saved[p + 1], OLED_WIDTH) != 0)
      {
        shifted = 0;
      }
    }
    check(shifted, "pages 0..6 equal previous pages 1..7 (scroll up by 1 line)");
    check(row_is_text(7, "CLOCK PASS", refs) == 1, "new line placed on page 7");
  }

  /* ---------- F. 小写转大写；越界字符（{ ~）显示 '@' ---------- */
  printf("F. lowercase + out-of-range chars\n");
  OLED_PrintLine("test {x~{");
  check(row_is_text(7, "TEST @X@@", refs) == 1, "lowercase->upper, '{' and '~' rendered as '@'");

  /* ---------- G. 21 字符截断 + 尾部留白 ---------- */
  printf("G. 21-char truncation\n");
  OLED_PrintLine("CLOCK PASS CLOCK PASS");   /* 恰好 21 字符；再长则截断 */
  check(row_is_text(7, "CLOCK PASS CLOCK PASS", refs) == 1, "exactly 21 chars fit on one line");
  OLED_PrintLine("CLOCK PASS CLOCK PASS EXTRA");
  check(glyph_at(7, 0, gC), "col 0 = 'C'");
  check(glyph_at(7, 120, gS), "col 120 = 21st char 'S'");
  check((screen[7][126] == 0U) && (screen[7][127] == 0U), "cols 126..127 remain blank");

  /* ---------- H. NULL / 空串安全 ---------- */
  printf("H. NULL / empty string\n");
  OLED_PrintLine(NULL);
  check(row_is_blank(7), "NULL clears last row");
  OLED_PrintLine("");
  check(row_is_blank(7), "empty string clears last row");
  OLED_PrintLine("CLOCK PASS");
  check(row_is_text(7, "CLOCK PASS", refs) == 1, "printing works after NULL/empty");

  /* ---------- I. OLED_Clear：8 页全发、行号归零 ---------- */
  printf("I. OLED_Clear\n");
  reset_counts();
  OLED_Clear();
  check(data_attempts == 8, "clear sends all 8 pages");
  check(screen_is_blank(), "screen blank after clear");
  reset_counts();
  OLED_PrintLine("CLOCK PASS");
  check((data_attempts == 1) && (page_history[0] == 0), "row index resets to 0 after clear");
  check(row_is_text(0, "CLOCK PASS", refs) == 1, "page 0 renders CLOCK PASS");

  /* ---------- J. 单页写失败：不阻塞；失败页在下次调用时重发 ---------- */
  printf("J. failed page write -> retried next call\n");
  OLED_Clear();
  OLED_PrintLine("CLOCK PASS");          /* row 0 */
  fail_next_data = 1;
  reset_counts();
  OLED_PrintLine("RETRY");               /* row 1: 数据写失败 */
  check(data_attempts == 1, "failed row attempted once");
  check(OLED_GetI2CErrorCount() == 1U, "failed page write counted as 1 I2C error");
  check(row_is_blank(1), "failed page not shown yet");
  fail_next_data = 0;
  reset_counts();
  OLED_PrintLine("NEXT");                /* row 2: 应重发 row1 + 发送 row2 */
  check(data_attempts == 2, "retry resends failed page + new page");
  check(OLED_GetI2CErrorCount() == 1U, "error count unchanged after successful retry");
  check(row_is_text(1, "RETRY", refs) == 1, "failed page 1 recovered on retry");
  check(row_is_text(2, "NEXT", refs) == 1, "new page 2 shown");
  check(row_is_text(0, "CLOCK PASS", refs) == 1, "page 0 unchanged");

  /* ---------- K. 所有事务参数（0x78 / 0x00 / 8bit / 20ms） ---------- */
  printf("K. transaction parameters\n");
  check(!bad_params, "all transactions use 0x78, memaddr 0, 8-bit, timeout 20ms");

  /* ---------- L. 连续失败：计数累加并封顶，停用后不再发起 I2C；重新 Init 可恢复 ---------- */
  printf("L. repeated failures -> error counter + disable\n");
  fail_all = 1;
  reset_counts();
  for (int i = 0; i < 20; i++)
  {
    OLED_PrintLine("X");
  }
  /* J 已累计 1 次失败；本轮连续失败 8 次后停用（1 + 8 = 9），之后不再增长 */
  check(OLED_GetI2CErrorCount() == 9U, "error counter stops growing once 8 consecutive failures disable OLED");
  check(total_calls <= 8, "no further I2C calls once consecutive-error limit reached");
  before = total_calls;
  OLED_PrintLine("Y");
  check(total_calls == before, "driver stays disabled after error limit");
  fail_all = 0;
  reset_counts();
  check(OLED_Init(&hi2c) == HAL_OK, "re-init recovers after bus errors");
  check(OLED_GetI2CErrorCount() == 0U, "error count resets on re-init");
  check(tx_log_cnt == 18, "re-init repeats full config + clear + 0xAF sequence");

  /* ---------- M. OLED_ShowLines：分页整页重绘 ---------- */
  printf("M. OLED_ShowLines full-page redraw\n");
  {
    static const char *const page_a[8] = {
      "CLOCK PASS", "PASS", "TEST", "OK", "KEY PASS", "YES", "NEXT", "RETRY"
    };
    static const char *const page_b[2] = {"NEXT", "OK"};
    static const char *const page_c[2] = {"PASS", NULL};
    static const char *const page_d[2] = {"test {x", "CLOCK PASS CLOCK PASS EXTRA"};

    reset_counts();
    OLED_ShowLines(page_a, 8U);
    check(data_attempts == 8, "ShowLines sends all 8 pages");
    check((page_hist_count == 8) && (page_history[0] == 0) && (page_history[7] == 7),
          "ShowLines sends pages 0..7 in order");
    for (int i = 0; i < 8; i++)
    {
      check(row_is_text(i, page_a[i], refs) == 1, "ShowLines renders each of 8 lines at its row");
    }

    reset_counts();
    OLED_ShowLines(page_b, 2U);
    check((data_attempts == 8) && (page_hist_count == 8),
          "ShowLines with 2 lines still redraws all 8 pages");
    check(row_is_text(0, "NEXT", refs) == 1, "ShowLines: row 0 = NEXT");
    check(row_is_text(1, "OK", refs) == 1, "ShowLines: row 1 = OK");
    for (int i = 2; i < 8; i++)
    {
      check(row_is_blank(i), "ShowLines: unused rows 2..7 cleared");
    }

    reset_counts();
    OLED_ShowLines(page_c, 2U);
    check(row_is_text(0, "PASS", refs) == 1, "ShowLines: row 0 = PASS");
    check(row_is_blank(1), "ShowLines: NULL line becomes blank");
    check(row_is_blank(7), "ShowLines: remaining rows blank");

    reset_counts();
    OLED_ShowLines(page_a, 99U);
    check(data_attempts == 8, "ShowLines clamps count > 8 to 8 pages");
    check(row_is_text(7, "RETRY", refs) == 1, "ShowLines: 8th line drawn when count too large");

    reset_counts();
    OLED_ShowLines(page_d, 2U);
    check(row_is_text(0, "TEST @X", refs) == 1, "ShowLines: lowercase->upper, '{'->'@'");
    check(row_is_text(1, "CLOCK PASS CLOCK PASS", refs) == 1,
          "ShowLines: 21-char truncation, tail blank");
    check((screen[1][126] == 0U) && (screen[1][127] == 0U), "ShowLines: cols 126..127 blank");

    reset_counts();
    OLED_ShowLines(NULL, 8U);
    check((data_attempts == 8) && screen_is_blank(), "ShowLines(NULL) clears whole screen");
    check(!bad_params, "ShowLines uses valid transaction parameters");
  }

  printf("\nRESULT: %d checks, %d failures\n", g_checks, g_fails);
  return (g_fails == 0) ? 0 : 1;
}
