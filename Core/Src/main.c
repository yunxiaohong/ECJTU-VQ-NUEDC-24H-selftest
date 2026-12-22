/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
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
#include "adc.h"
#include "i2c.h"
#include "tim.h"
#include "usart.h"
#include "gpio.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <string.h>
#include "oled.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */
/* 电机状态：
   - 自动运行阶段（自检汇总后一次）：两轮正转 -> 停 -> 反转 -> 停 -> 关闭（st_motor_task 按 HAL_GetTick 推进）；
   - 手动车轮模式（KEY3：短按切轮、长按换向，持续运行直到再按 KEY3 或 KEY4）：仅左轮 / 仅右轮 / 两轮，
     选中轮正转或反转 30%；A 路 = 左轮（PWMA=PB8/TIM4_CH3，AIN1/AIN2=PB12/PB13），
     B 路 = 右轮（PWMB=PB9/TIM4_CH4，BIN1/BIN2=PB14/PB15）。 */
typedef enum
{
  ST_MOTOR_OFF = 0,      /* 未运行 / 自动阶段结束 / 急停：PWM 关、STBY 低 */
  ST_MOTOR_FWD,          /* 自动阶段：两轮正转 */
  ST_MOTOR_STOP1,        /* 自动阶段：正转后停止（滑行） */
  ST_MOTOR_REV,          /* 自动阶段：两轮反转 */
  ST_MOTOR_STOP2,        /* 自动阶段：反转后停止，到时关闭 PWM 并拉低 STBY */
  ST_MOTOR_WHEEL_LEFT,   /* 手动：仅左轮(A 路) 30% 正转，持续 */
  ST_MOTOR_WHEEL_RIGHT,  /* 手动：仅右轮(B 路) 30% 正转，持续 */
  ST_MOTOR_WHEEL_BOTH    /* 手动：两轮 30% 正转，持续 */
} st_motor_state_t;
/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
/* ---- 电机运行阶段（自检汇总显示后执行；速度/时长只需改这组宏） ---- */
#define MOTOR_RUN_DUTY_CCR     1080U  /* PWM 占空比（CCR）：30%（1080/3600，ARR=3599，20kHz） */
#define MOTOR_RUN_FWD_MS       2000U  /* 两轮正转时长 (ms) */
#define MOTOR_RUN_STOP_MS      1000U  /* 停止（滑行）时长 (ms)：正/反转之间及反转结束后各一次 */
#define MOTOR_RUN_REV_MS       2000U  /* 两轮反转时长 (ms) */
/* ---- OLED 分页显示（电机阶段开始后生效，直到复位） ---- */
#define ST_LOG_MAX               24U  /* 记录行数上限（实际 23 行 = 标题1 + 结果15 + 提示4 + 汇总3） */
#define ST_PAGE_ROWS              (OLED_PAGES - 1U)  /* 每页记录行数：8 行中末行固定显示电机状态 */
#define ST_PAGE_PREV_KEY          0U  /* 上一页按键：KEY1（st_key_down 下标 0..3） */
#define ST_PAGE_NEXT_KEY          1U  /* 下一页按键：KEY2 */
#define ST_MOTOR_WHEEL_KEY        2U  /* 短按切换车轮（左→右→两轮循环），长按换向（正↔反）：KEY3 */
#define ST_MOTOR_ESTOP_KEY        3U  /* 急停（立即关断 PWM 并拉低 STBY）：KEY4 */
/* 自检参数（与 README.md 中的判据一一对应） */
#define ST_KEY_WAIT_MS         8000U  /* 按键按下等待窗口 (ms) */
#define ST_KEY_RELEASE_MS      3000U  /* 按键释放等待窗口 (ms) */
#define ST_ENC_WAIT_MS        10000U  /* 编码器旋转等待窗口 (ms) */
#define ST_DEBOUNCE_MS           20U  /* 按键消抖 (ms) */
#define ST_KEY_LONG_MS          800U  /* KEY3 长按阈值 (ms)：稳定按住达到该时长触发一次换向；松手不再切换车轮 */
#define ST_ADC_SAMPLES            8U  /* ADC 连续采样次数 */
#define ST_ADC_RAW_MIN           16U  /* 有效范围下限（非对地饱和） */
#define ST_ADC_RAW_MAX         4080U  /* 有效范围上限（非对电源饱和） */
#define ST_ADC_MAX_SPREAD        64U  /* 采样稳定性：max-min <= 64 LSB */
#define ST_PWM_HALF_DUTY       1800U  /* 20kHz PWM 50% 占空比 (ARR=3599) */
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
/* USER CODE BEGIN PV */
static uint32_t st_pass = 0U;              /* 已通过项计数 */
static uint32_t st_fail = 0U;              /* 失败项计数 */
static volatile uint32_t st_tim1_ticks = 0U;    /* TIM1 更新中断计数 */
static volatile uint32_t st_exti5_events = 0U;  /* EXTI5 中断计数 */
/* OLED 分页：自检期间写到 OLED 的每一行都按顺序记录在此，电机阶段起整页重绘 */
static char st_log[ST_LOG_MAX][OLED_COLS + 1U];
static uint8_t st_log_count = 0U;         /* 已记录行数 */
static uint8_t st_page = 0U;              /* 当前显示页（0 起） */
/* 电机运行阶段状态机 */
static st_motor_state_t st_motor_state = ST_MOTOR_OFF;
static uint32_t st_motor_t0 = 0U;         /* 当前状态起始时刻 (HAL_GetTick) */
/* 按键消抖（KEY1..KEY4）：每个按键记录最近原始采样、已稳定电平、原始电平变化时刻 */
static uint8_t st_key_raw[4] = {0U, 0U, 0U, 0U};
static uint8_t st_key_stable[4] = {0U, 0U, 0U, 0U};
static uint32_t st_key_tick[4] = {0U, 0U, 0U, 0U};
/* 手动车轮方向与 KEY3 长按检测 */
static uint8_t st_wheel_reverse = 0U;      /* 0=正转，1=反转（KEY3 长按切换；st_motor_off 复位为正转） */
static uint8_t st_k3_long_done = 0U;       /* KEY3 本次按下是否已触发长按换向 */
static uint32_t st_k3_press_tick = 0U;     /* KEY3 稳定按下时刻（长按计时起点） */
/* LED 指示心跳（非阻塞） */
static uint32_t st_led_tick = 0U;
static uint8_t st_led_on = 0U;
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
/* USER CODE BEGIN PFP */
static void st_run_all(void);
static void st_uart_puts(const char *s);
static void st_uart_put_u32(uint32_t v);
static void st_uart_put_hex16(uint32_t v);
static void st_begin(const char *item, int pass);
static const char *st_u32_str(uint32_t v);
static void st_oled_line(const char *a, const char *b, const char *c);
static void st_kv_u32(const char *key, uint32_t v);
static void st_kv_str(const char *key, const char *v);
static void st_end(void);
static void st_test_clock(void);
static void st_test_led(const char *item, GPIO_TypeDef *port, uint16_t pin);
static void st_test_motor(void);
static void st_test_adc(void);
static void st_test_usart(void);
static char st_i2c_ready(I2C_HandleTypeDef *hi2c, uint16_t addr7);
static void st_test_i2c(void);
static void st_test_pwm(void);
static void st_test_tim1(void);
static void st_test_exti5(void);
static char st_key_down(uint32_t idx);
static const char *st_key_name(uint32_t idx);
static void st_test_keys(void);
static char st_enc_cfg_ok(TIM_TypeDef *tim);
static void st_test_encoder(void);
static uint8_t st_page_count(void);
static void st_page_show(uint8_t page);
static void st_page_step(int dir);
static const char *st_motor_state_name(void);
static void st_motor_enter(st_motor_state_t next);
static void st_motor_pwm_report(int ok3, int ok4);
static void st_motor_off_report(int estop);
static void st_motor_estop(void);
static void st_motor_wheel_start(st_motor_state_t sel);
static void st_motor_wheel_next(void);
static void st_motor_wheel_dir_toggle(void);
static void st_key_task(void);
static void st_motor_set_dir(int forward);
static void st_motor_coast(void);
static void st_motor_start(void);
static void st_motor_off(void);
static void st_motor_task(void);
static void st_led_task(void);
/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* ------------------------------------------------------------------------- */
/* 自检输出辅助函数（仅使用阻塞式 HAL_UART_Transmit，不使用 printf/float/堆）  */
/* ------------------------------------------------------------------------- */

static void st_uart_puts(const char *s)
{
  if ((s != NULL) && (s[0] != '\0'))
  {
    (void)HAL_UART_Transmit(&huart1, (uint8_t *)s, (uint16_t)strlen(s), 100U);
  }
}

static void st_uart_put_u32(uint32_t v)
{
  char buf[10];
  uint32_t n = 0U;

  if (v == 0U)
  {
    buf[n++] = '0';
  }
  else
  {
    while (v > 0U)
    {
      buf[n++] = (char)('0' + (v % 10U));
      v /= 10U;
    }
  }
  while (n > 0U)
  {
    n--;
    (void)HAL_UART_Transmit(&huart1, (uint8_t *)&buf[n], 1U, 100U);
  }
}

/* 输出 4 位十六进制（"0x0081"），用于串口回读 TIM4 的 CR1/CCER */
static void st_uart_put_hex16(uint32_t v)
{
  static const char hex[16] = {'0', '1', '2', '3', '4', '5', '6', '7',
                               '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};
  int shift;

  st_uart_puts("0x");
  for (shift = 12; shift >= 0; shift -= 4)
  {
    (void)HAL_UART_Transmit(&huart1, (uint8_t *)&hex[(v >> (uint32_t)shift) & 0xFU], 1U, 100U);
  }
}

/* 无符号十进制数转字符串（供 OLED 摘要行使用；12 字节静态缓冲，最多 10 位数字）。
   返回指向静态缓冲的指针，仅在紧接着使用一次时有效。 */
static const char *st_u32_str(uint32_t v)
{
  static char buf[12];
  uint32_t n = 0U;
  uint32_t i;

  if (v == 0U)
  {
    buf[0] = '0';
    buf[1] = '\0';
    return buf;
  }
  while ((v > 0U) && (n < (uint32_t)(sizeof(buf) - 1U)))
  {
    buf[n++] = (char)('0' + (v % 10U));
    v /= 10U;
  }
  buf[n] = '\0';
  for (i = 0U; i < (n / 2U); i++)
  {
    char t = buf[i];
    buf[i] = buf[(n - 1U) - i];
    buf[(n - 1U) - i] = t;
  }
  return buf;
}

/* 拼接最多 3 段字符串为一行并显示到 OLED（每行 21 字符，小写自动转大写）。
   仅用于自检结果展示，不含业务逻辑；OLED 未接时驱动自身带超时直接返回。 */
static void st_oled_line(const char *a, const char *b, const char *c)
{
  char line[OLED_COLS + 1U];
  uint32_t n = 0U;
  const char *src[3];

  src[0] = a;
  src[1] = b;
  src[2] = c;
  for (uint32_t k = 0U; k < 3U; k++)
  {
    if (src[k] != NULL)
    {
      while ((src[k][0] != '\0') && (n < OLED_COLS))
      {
        line[n++] = src[k][0];
        src[k]++;
      }
    }
  }
  line[n] = '\0';
  /* 存入分页缓冲：电机阶段开始后凭此整页重绘（记录满则由 ST_LOG_MAX 保护） */
  if (st_log_count < ST_LOG_MAX)
  {
    memcpy(st_log[st_log_count], line, (size_t)n + 1U);
    st_log_count++;
  }
  OLED_PrintLine(line);
}

/* 输出 "SELFTEST <item> PASS" 或 "SELFTEST <item> FAIL" */
static void st_begin(const char *item, int pass)
{
  if (pass)
  {
    st_pass++;
  }
  else
  {
    st_fail++;
  }
  st_uart_puts("SELFTEST ");
  st_uart_puts(item);
  st_uart_puts(pass ? " PASS" : " FAIL");
  st_oled_line(item, pass ? " PASS" : " FAIL", NULL);
}

static void st_kv_u32(const char *key, uint32_t v)
{
  st_uart_puts(" ");
  st_uart_puts(key);
  st_uart_puts("=");
  st_uart_put_u32(v);
}

static void st_kv_str(const char *key, const char *v)
{
  st_uart_puts(" ");
  st_uart_puts(key);
  st_uart_puts("=");
  st_uart_puts(v);
}

static void st_end(void)
{
  st_uart_puts("\r\n");
}

/* ------------------------------------------------------------------------- */
/* 1. 时钟自检：HSE 8MHz -> PLL x9 -> SYSCLK/HCLK 72MHz, PCLK1 36MHz,         */
/*    PCLK2 72MHz, ADC 分频 /6 -> 12MHz（F1 ADC 上限 14MHz）                  */
/* ------------------------------------------------------------------------- */
static void st_test_clock(void)
{
  uint32_t sysclk = HAL_RCC_GetSysClockFreq();
  uint32_t hclk = HAL_RCC_GetHCLKFreq();
  uint32_t pclk1 = HAL_RCC_GetPCLK1Freq();
  uint32_t pclk2 = HAL_RCC_GetPCLK2Freq();
  uint32_t adcpre = RCC->CFGR & RCC_CFGR_ADCPRE;
  uint32_t adcclk = (adcpre == RCC_CFGR_ADCPRE_DIV6) ? (pclk2 / 6U) : 0U;
  int hse_ok = (__HAL_RCC_GET_FLAG(RCC_FLAG_HSERDY) != RESET) ? 1 : 0;
  int pll_ok = (__HAL_RCC_GET_SYSCLK_SOURCE() == RCC_SYSCLKSOURCE_STATUS_PLLCLK) ? 1 : 0;
  int ok = hse_ok && pll_ok &&
           (sysclk == 72000000U) && (hclk == 72000000U) &&
           (pclk1 == 36000000U) && (pclk2 == 72000000U) &&
           (adcclk == 12000000U);

  st_begin("CLOCK", ok);
  st_kv_str("HSE", hse_ok ? "READY" : "NOT_READY");
  st_kv_str("SYSCLK_SRC", pll_ok ? "PLL" : "OTHER");
  st_kv_u32("SYSCLK", sysclk);
  st_kv_u32("HCLK", hclk);
  st_kv_u32("PCLK1", pclk1);
  st_kv_u32("PCLK2", pclk2);
  st_kv_u32("ADCCLK", adcclk);
  st_end();
}

/* ------------------------------------------------------------------------- */
/* 2. LED 输出自检（PC13=LED1 / PA12=LED2，低电平点亮）                       */
/*    判据：初始为高（灭）；拉低后回读为低；拉高后回读为高                     */
/* ------------------------------------------------------------------------- */
static void st_test_led(const char *item, GPIO_TypeDef *port, uint16_t pin)
{
  GPIO_PinState init = HAL_GPIO_ReadPin(port, pin);
  int low_ok;
  int high_ok;

  HAL_GPIO_WritePin(port, pin, GPIO_PIN_RESET);   /* 点亮 */
  HAL_Delay(10U);
  low_ok = (HAL_GPIO_ReadPin(port, pin) == GPIO_PIN_RESET) ? 1 : 0;

  HAL_GPIO_WritePin(port, pin, GPIO_PIN_SET);     /* 熄灭 */
  HAL_Delay(10U);
  high_ok = (HAL_GPIO_ReadPin(port, pin) == GPIO_PIN_SET) ? 1 : 0;

  st_begin(item, (init == GPIO_PIN_SET) && low_ok && high_ok);
  st_kv_str("INIT", (init == GPIO_PIN_SET) ? "HIGH_OFF" : "LOW_ON");
  st_kv_str("DRIVE_LOW", low_ok ? "READ_LOW" : "BAD");
  st_kv_str("DRIVE_HIGH", high_ok ? "READ_HIGH" : "BAD");
  st_end();
}

/* ------------------------------------------------------------------------- */
/* 3. 电机方向 GPIO 自检：PB12..PB15 推挽输出翻转回读；PA8 STBY 拉高/拉低回读  */
/*    测试全程 STBY=低（TB6612 待机），STBY 拉高时 AIN/BIN 全低（停止状态），   */
/*    保证电机不会转动。                                                      */
/* ------------------------------------------------------------------------- */
static void st_test_motor(void)
{
  const uint16_t dir_pins = MOTOR_AIN1_Pin | MOTOR_AIN2_Pin | MOTOR_BIN1_Pin | MOTOR_BIN2_Pin;
  int dir_ok = 1;
  int stby_ok = 1;

  /* 先进入待机并清方向脚 */
  HAL_GPIO_WritePin(MOTOR_STBY_GPIO_Port, MOTOR_STBY_Pin, GPIO_PIN_RESET);
  HAL_GPIO_WritePin(GPIOB, dir_pins, GPIO_PIN_RESET);
  HAL_Delay(2U);

  /* 图案 1：AIN1=1, AIN2=0, BIN1=1, BIN2=0 */
  HAL_GPIO_WritePin(GPIOB, MOTOR_AIN1_Pin | MOTOR_BIN1_Pin, GPIO_PIN_SET);
  HAL_Delay(2U);
  if (HAL_GPIO_ReadPin(MOTOR_AIN1_GPIO_Port, MOTOR_AIN1_Pin) != GPIO_PIN_SET) dir_ok = 0;
  if (HAL_GPIO_ReadPin(MOTOR_AIN2_GPIO_Port, MOTOR_AIN2_Pin) != GPIO_PIN_RESET) dir_ok = 0;
  if (HAL_GPIO_ReadPin(MOTOR_BIN1_GPIO_Port, MOTOR_BIN1_Pin) != GPIO_PIN_SET) dir_ok = 0;
  if (HAL_GPIO_ReadPin(MOTOR_BIN2_GPIO_Port, MOTOR_BIN2_Pin) != GPIO_PIN_RESET) dir_ok = 0;

  /* 图案 2：取反 */
  HAL_GPIO_WritePin(GPIOB, MOTOR_AIN1_Pin | MOTOR_BIN1_Pin, GPIO_PIN_RESET);
  HAL_GPIO_WritePin(GPIOB, MOTOR_AIN2_Pin | MOTOR_BIN2_Pin, GPIO_PIN_SET);
  HAL_Delay(2U);
  if (HAL_GPIO_ReadPin(MOTOR_AIN1_GPIO_Port, MOTOR_AIN1_Pin) != GPIO_PIN_RESET) dir_ok = 0;
  if (HAL_GPIO_ReadPin(MOTOR_AIN2_GPIO_Port, MOTOR_AIN2_Pin) != GPIO_PIN_SET) dir_ok = 0;
  if (HAL_GPIO_ReadPin(MOTOR_BIN1_GPIO_Port, MOTOR_BIN1_Pin) != GPIO_PIN_RESET) dir_ok = 0;
  if (HAL_GPIO_ReadPin(MOTOR_BIN2_GPIO_Port, MOTOR_BIN2_Pin) != GPIO_PIN_SET) dir_ok = 0;

  /* 方向脚全部归零后，短暂拉高 STBY 验证回读，再恢复待机 */
  HAL_GPIO_WritePin(GPIOB, dir_pins, GPIO_PIN_RESET);
  HAL_GPIO_WritePin(MOTOR_STBY_GPIO_Port, MOTOR_STBY_Pin, GPIO_PIN_SET);
  HAL_Delay(2U);
  if (HAL_GPIO_ReadPin(MOTOR_STBY_GPIO_Port, MOTOR_STBY_Pin) != GPIO_PIN_SET) stby_ok = 0;
  HAL_GPIO_WritePin(MOTOR_STBY_GPIO_Port, MOTOR_STBY_Pin, GPIO_PIN_RESET);
  HAL_Delay(2U);
  if (HAL_GPIO_ReadPin(MOTOR_STBY_GPIO_Port, MOTOR_STBY_Pin) != GPIO_PIN_RESET) stby_ok = 0;

  st_begin("MOTOR_GPIO", dir_ok && stby_ok);
  st_kv_str("AIN1/AIN2/BIN1/BIN2", dir_ok ? "TOGGLE_OK" : "MISMATCH");
  st_kv_str("STBY", stby_ok ? "HIGH_LOW_OK" : "MISMATCH");
  st_end();
}

/* ------------------------------------------------------------------------- */
/* 4. ADC 自检：PB0 / ADC1_IN8，校准 + 8 次软件单次转换                        */
/*    判据：校准成功；8 次转换均完成；均值在 [16, 4080]（非饱和）；            */
/*          8 次采样极差 <= 64 LSB（信号稳定，判据见 README）                  */
/* ------------------------------------------------------------------------- */
static void st_test_adc(void)
{
  static const uint32_t full_scale = 4095U;
  uint32_t sum = 0U;
  uint32_t vmin = 4095U;
  uint32_t vmax = 0U;
  uint32_t n = 0U;
  uint32_t i;
  int cal_ok = (HAL_ADCEx_Calibration_Start(&hadc1) == HAL_OK) ? 1 : 0;
  int conv_ok = 1;

  for (i = 0U; i < ST_ADC_SAMPLES; i++)
  {
    uint32_t raw;
    if (HAL_ADC_Start(&hadc1) != HAL_OK)
    {
      conv_ok = 0;
      break;
    }
    if (HAL_ADC_PollForConversion(&hadc1, 5U) != HAL_OK)
    {
      conv_ok = 0;
      (void)HAL_ADC_Stop(&hadc1);
      break;
    }
    raw = HAL_ADC_GetValue(&hadc1);
    if (raw > full_scale)
    {
      raw = full_scale;
    }
    sum += raw;
    if (raw < vmin)
    {
      vmin = raw;
    }
    if (raw > vmax)
    {
      vmax = raw;
    }
    n++;
    (void)HAL_ADC_Stop(&hadc1);
  }

  {
    uint32_t avg = (n > 0U) ? (sum / n) : 0U;
    uint32_t spread = (n > 0U) ? (vmax - vmin) : 0U;
    int range_ok = ((avg >= ST_ADC_RAW_MIN) && (avg <= ST_ADC_RAW_MAX)) ? 1 : 0;
    int stable_ok = ((n == ST_ADC_SAMPLES) && (spread <= ST_ADC_MAX_SPREAD)) ? 1 : 0;
    int ok = cal_ok && conv_ok && (n == ST_ADC_SAMPLES) && range_ok && stable_ok;
    /* 分压比 R1=33k / R2=10k => VBAT = Vpin * (33+10)/10 = Vpin * 4.3 */
    uint32_t pin_mv = (avg * 3300U + (full_scale / 2U)) / full_scale;
    uint32_t vbat_mv = (pin_mv * 43U + 5U) / 10U;

    st_begin("ADC", ok);
    st_kv_str("CAL", cal_ok ? "OK" : "ERR");
    st_kv_u32("N", n);
    st_kv_u32("RAW_AVG", avg);
    st_kv_u32("RAW_MIN", vmin);
    st_kv_u32("RAW_MAX", vmax);
    st_kv_u32("PIN_MV", pin_mv);
    st_kv_u32("VBAT_MV", vbat_mv);
    st_end();
  }
}

/* ------------------------------------------------------------------------- */
/* 5. USART1 自检：PA9/PA10，115200 8N1                                        */
/*    判据：BRR 对应 115200（PCLK2/BRR == 115200）；CR1 的 UE/TE/RE 均置位；   */
/*          发送固定标记串返回 HAL_OK；TC 置位；发送完成后 PA9(TX) 空闲为高。  */
/*    注：是否真正被对端收到需由操作者观察串口输出确认。                       */
/* ------------------------------------------------------------------------- */
static void st_test_usart(void)
{
  static const char marker[] = "USART1 TX MARKER 0123456789\r\n";
  uint32_t pclk2 = HAL_RCC_GetPCLK2Freq();
  uint32_t brr = huart1.Instance->BRR;
  uint32_t baud = (brr != 0U) ? (pclk2 / brr) : 0U;
  int brr_ok = (brr == (pclk2 / 115200U)) ? 1 : 0;
  int reg_ok = ((huart1.Instance->CR1 & (USART_CR1_UE | USART_CR1_TE | USART_CR1_RE)) ==
                (USART_CR1_UE | USART_CR1_TE | USART_CR1_RE)) ? 1 : 0;
  int tx_ok = (HAL_UART_Transmit(&huart1, (uint8_t *)marker,
                                 (uint16_t)(sizeof(marker) - 1U), 100U) == HAL_OK) ? 1 : 0;
  uint32_t i;
  int tc_ok = 0;
  int idle_ok;

  for (i = 0U; i < 5U; i++)
  {
    if (__HAL_UART_GET_FLAG(&huart1, UART_FLAG_TC))
    {
      tc_ok = 1;
      break;
    }
    HAL_Delay(1U);
  }
  idle_ok = (HAL_GPIO_ReadPin(BT_TX_GPIO_Port, BT_TX_Pin) == GPIO_PIN_SET) ? 1 : 0;

  st_begin("USART1", brr_ok && reg_ok && tx_ok && tc_ok && idle_ok);
  st_kv_u32("BAUD", baud);
  st_kv_u32("BRR", brr);
  st_kv_str("CTRL", reg_ok ? "UE_TE_RE" : "BAD");
  st_kv_str("TX", tx_ok ? "OK" : "ERR");
  st_kv_str("TC", tc_ok ? "SET" : "CLR");
  st_kv_str("TX_IDLE", idle_ok ? "HIGH" : "LOW");
  st_end();
}

/* ------------------------------------------------------------------------- */
/* 6. I2C 自检：I2C1(PB6/PB7, OLED 0x3C)、I2C2(PB10/PB11, MPU6050 0x68、      */
/*    循迹 0x4C 或 0x12)，400kHz 快速模式。ACK 才算通过。                     */
/* ------------------------------------------------------------------------- */
static char st_i2c_ready(I2C_HandleTypeDef *hi2c, uint16_t addr7)
{
  return (HAL_I2C_IsDeviceReady(hi2c, (uint16_t)(addr7 << 1U), 2U, 20U) == HAL_OK) ? 1 : 0;
}

static void st_test_i2c(void)
{
  char ack_oled;
  char ack_mpu;
  char ack_4c;
  char ack_12;
  int speed1_ok;
  int speed2_ok;

  /* I2C1：OLED SSD1306，7bit 地址 0x3C */
  ack_oled = st_i2c_ready(&hi2c1, 0x3CU);
  speed1_ok = (hi2c1.Init.ClockSpeed == 400000U) ? 1 : 0;
  st_begin("I2C1_OLED", ack_oled && speed1_ok);
  st_kv_str("ADDR", "0x3C");
  st_kv_str("ACK", ack_oled ? "YES" : "NO");
  st_kv_u32("SPEED", hi2c1.Init.ClockSpeed);
  st_end();

  /* I2C2：MPU6050 (AD0=GND) 0x68；循迹模块 0x4C 或 0x12（HTML 未确定具体值） */
  ack_mpu = st_i2c_ready(&hi2c2, 0x68U);
  ack_4c = st_i2c_ready(&hi2c2, 0x4CU);
  ack_12 = st_i2c_ready(&hi2c2, 0x12U);
  speed2_ok = (hi2c2.Init.ClockSpeed == 400000U) ? 1 : 0;

  st_begin("I2C2_MPU6050", ack_mpu && speed2_ok);
  st_kv_str("ADDR", "0x68");
  st_kv_str("ACK", ack_mpu ? "YES" : "NO");
  st_kv_u32("SPEED", hi2c2.Init.ClockSpeed);
  st_end();

  st_begin("I2C2_TRACK", (ack_4c || ack_12) && speed2_ok);
  st_kv_str("ADDR_4C", ack_4c ? "ACK" : "NAK");
  st_kv_str("ADDR_12", ack_12 ? "ACK" : "NAK");
  st_end();
}

/* ------------------------------------------------------------------------- */
/* 7. TIM4 PWM 自检：PB8/PB9 (CH3/CH4)，PSC=0, ARR=3599 => 20kHz，            */
/*    临时设 50% 占空比（CCR=1800），回读 CCR；计数器在走；PB8/PB9 引脚电平   */
/*    在采样窗口内同时出现高、低（真实翻转）。测试后占空比清零并恢复安全状态。 */
/* ------------------------------------------------------------------------- */
static void st_test_pwm(void)
{
  uint32_t pclk1 = HAL_RCC_GetPCLK1Freq();
  uint32_t timclk = ((RCC->CFGR & RCC_CFGR_PPRE1) == RCC_CFGR_PPRE1_DIV1) ? pclk1 : (pclk1 * 2U);
  uint32_t pwm_hz;
  uint32_t cnt0;
  uint32_t cnt1;
  uint32_t i;
  uint32_t hi8 = 0U;
  uint32_t lo8 = 0U;
  uint32_t hi9 = 0U;
  uint32_t lo9 = 0U;
  int start_ok;
  int cfg_ok;
  int ccr_ok;
  int running;
  int toggling;

  start_ok = ((HAL_TIM_PWM_Start(&htim4, TIM_CHANNEL_3) == HAL_OK) &&
              (HAL_TIM_PWM_Start(&htim4, TIM_CHANNEL_4) == HAL_OK)) ? 1 : 0;
  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_3, ST_PWM_HALF_DUTY);
  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_4, ST_PWM_HALF_DUTY);
  HAL_Delay(2U);
  cnt0 = __HAL_TIM_GET_COUNTER(&htim4);
  HAL_Delay(2U);
  cnt1 = __HAL_TIM_GET_COUNTER(&htim4);

  pwm_hz = timclk / (((uint32_t)htim4.Instance->PSC + 1U) * ((uint32_t)htim4.Instance->ARR + 1U));
  cfg_ok = ((htim4.Instance->PSC == 0U) && (htim4.Instance->ARR == 3599U) &&
            ((htim4.Instance->CR1 & TIM_CR1_CEN) != 0U)) ? 1 : 0;
  ccr_ok = ((__HAL_TIM_GET_COMPARE(&htim4, TIM_CHANNEL_3) == ST_PWM_HALF_DUTY) &&
            (__HAL_TIM_GET_COMPARE(&htim4, TIM_CHANNEL_4) == ST_PWM_HALF_DUTY)) ? 1 : 0;
  running = (cnt1 != cnt0) ? 1 : 0;

  /* 20kHz 周期 50us，400 次紧密回读足以覆盖多个周期；观察 PB8/PB9 是否 0/1 都出现 */
  for (i = 0U; i < 400U; i++)
  {
    if (HAL_GPIO_ReadPin(MOTOR_PWMA_GPIO_Port, MOTOR_PWMA_Pin) == GPIO_PIN_SET) { hi8++; } else { lo8++; }
    if (HAL_GPIO_ReadPin(MOTOR_PWMB_GPIO_Port, MOTOR_PWMB_Pin) == GPIO_PIN_SET) { hi9++; } else { lo9++; }
  }
  toggling = ((hi8 > 0U) && (lo8 > 0U) && (hi9 > 0U) && (lo9 > 0U)) ? 1 : 0;

  st_begin("PWM_TIM4", start_ok && cfg_ok && ccr_ok && running && toggling && (pwm_hz == 20000U));
  st_kv_u32("PSC", htim4.Instance->PSC);
  st_kv_u32("ARR", htim4.Instance->ARR);
  st_kv_u32("PWM_HZ", pwm_hz);
  st_kv_u32("CCR3", __HAL_TIM_GET_COMPARE(&htim4, TIM_CHANNEL_3));
  st_kv_u32("CCR4", __HAL_TIM_GET_COMPARE(&htim4, TIM_CHANNEL_4));
  st_kv_str("PB8", ((hi8 > 0U) && (lo8 > 0U)) ? "TOGGLE" : "STUCK");
  st_kv_str("PB9", ((hi9 > 0U) && (lo9 > 0U)) ? "TOGGLE" : "STUCK");
  st_kv_u32("CNT_DELTA", (cnt1 - cnt0) & 0xFFFFU);
  st_end();

  /* 安全收尾：占空比清零 -> 停 PWM -> PB8/PB9 切回普通输出低电平，避免误驱动 */
  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_3, 0U);
  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_4, 0U);
  (void)HAL_TIM_PWM_Stop(&htim4, TIM_CHANNEL_3);
  (void)HAL_TIM_PWM_Stop(&htim4, TIM_CHANNEL_4);
  (void)HAL_TIM_Base_Stop(&htim4);
  HAL_GPIO_WritePin(GPIOB, MOTOR_PWMA_Pin | MOTOR_PWMB_Pin, GPIO_PIN_RESET);
  {
    GPIO_InitTypeDef GPIO_InitStruct = {0};
    GPIO_InitStruct.Pin = MOTOR_PWMA_Pin | MOTOR_PWMB_Pin;
    GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);
  }
}

/* ------------------------------------------------------------------------- */
/* 8. TIM1 时基自检：PSC=71, ARR=4999 => 5ms (200Hz) 更新中断                  */
/*    判据：PSC/ARR 正确；从启动到累计 10 次更新中断的实际耗时在 46..56ms      */
/*          （理论 50ms，SysTick 分辨率 1ms）                                  */
/* ------------------------------------------------------------------------- */
static void st_test_tim1(void)
{
  uint32_t t0;
  uint32_t t1;
  uint32_t ticks;
  uint32_t elapsed;
  uint32_t guard = 0U;
  int start_ok;
  int cfg_ok;
  int period_ok;

  cfg_ok = ((htim1.Instance->PSC == 71U) && (htim1.Instance->ARR == 4999U)) ? 1 : 0;
  __HAL_TIM_CLEAR_FLAG(&htim1, TIM_FLAG_UPDATE);
  st_tim1_ticks = 0U;
  start_ok = (HAL_TIM_Base_Start_IT(&htim1) == HAL_OK) ? 1 : 0;
  t0 = HAL_GetTick();
  while ((st_tim1_ticks < 10U) && (guard < 200U))
  {
    HAL_Delay(1U);
    guard++;
  }
  t1 = HAL_GetTick();
  ticks = st_tim1_ticks;
  elapsed = t1 - t0;
  (void)HAL_TIM_Base_Stop_IT(&htim1);
  period_ok = ((ticks >= 10U) && (elapsed >= 46U) && (elapsed <= 56U)) ? 1 : 0;

  st_begin("TIM1_5MS", start_ok && cfg_ok && period_ok);
  st_kv_u32("PSC", htim1.Instance->PSC);
  st_kv_u32("ARR", htim1.Instance->ARR);
  st_kv_u32("TICKS", ticks);
  st_kv_u32("ELAPSED_MS", elapsed);
  st_end();
}

/* ------------------------------------------------------------------------- */
/* 9. EXTI5 自检：PB5(MPU_INT) 上升沿中断、下拉                               */
/*    判据：IMR5/RTSR5 置位且 FTSR5 清零；用 EXTI_SWIER 软件触发后中断计数>0。 */
/*    （只验证 EXTI 线/NVIC/回调链路，不验证 MPU6050 引脚真实电平跳变）        */
/* ------------------------------------------------------------------------- */
static void st_test_exti5(void)
{
  uint32_t i;
  int cfg_ok;
  int fired;

  cfg_ok = (((EXTI->IMR & EXTI_IMR_MR5) != 0U) &&
            ((EXTI->RTSR & EXTI_RTSR_TR5) != 0U) &&
            ((EXTI->FTSR & EXTI_FTSR_TR5) == 0U)) ? 1 : 0;
  st_exti5_events = 0U;
  __HAL_GPIO_EXTI_CLEAR_IT(MPU_INT_Pin);   /* 清 EXTI5 pending */
  EXTI->SWIER = EXTI_SWIER_SWIER5;         /* 软件触发 EXTI5 */
  for (i = 0U; (i < 5U) && (st_exti5_events == 0U); i++)
  {
    HAL_Delay(1U);
  }
  fired = (st_exti5_events != 0U) ? 1 : 0;

  st_begin("EXTI5", cfg_ok && fired);
  st_kv_str("CFG", cfg_ok ? "RISING_PULLDOWN" : "BAD");
  st_kv_str("TRIG", "SWIER");
  st_kv_u32("EVENTS", st_exti5_events);
  st_end();
}

/* ------------------------------------------------------------------------- */
/* 10. 按键自检：PA2..PA5 (KEY1..KEY4) 内部上拉输入、低电平有效               */
/*     KEY_IDLE：三连采均为高（无卡死/短路到地）                               */
/*     KEY_PRESS：交互项，8s 内按下任一键（消抖 20ms）并在 3s 内松开            */
/* ------------------------------------------------------------------------- */
static char st_key_down(uint32_t idx)
{
  static const uint16_t key_pins[4] = {KEY1_Pin, KEY2_Pin, KEY3_Pin, KEY4_Pin};

  if (idx >= 4U)
  {
    return 0;
  }
  return (HAL_GPIO_ReadPin(KEY1_GPIO_Port, key_pins[idx]) == GPIO_PIN_RESET) ? 1 : 0;
}

static const char *st_key_name(uint32_t idx)
{
  static const char *const names[4] = {"KEY1", "KEY2", "KEY3", "KEY4"};

  return (idx < 4U) ? names[idx] : "NONE";
}

static void st_test_keys(void)
{
  uint32_t k;
  uint32_t i;
  int idle_ok = 1;
  int32_t pressed = -1;
  int released = 0;
  int press_ok;

  /* 1) 空闲上拉检测 */
  for (k = 0U; k < 4U; k++)
  {
    for (i = 0U; i < 3U; i++)
    {
      if (st_key_down(k))
      {
        idle_ok = 0;
      }
      HAL_Delay(5U);
    }
  }
  st_begin("KEY_IDLE", idle_ok);
  st_kv_str("KEY1", st_key_down(0U) ? "LOW" : "HIGH");
  st_kv_str("KEY2", st_key_down(1U) ? "LOW" : "HIGH");
  st_kv_str("KEY3", st_key_down(2U) ? "LOW" : "HIGH");
  st_kv_str("KEY4", st_key_down(3U) ? "LOW" : "HIGH");
  st_end();

  /* 2) 交互：按下任意键 */
  st_uart_puts("SELFTEST KEY_PRESS WAIT press any of KEY1..KEY4 within 8000 ms\r\n");
  st_oled_line("KEY_PRESS ", "WAIT", NULL);
  st_oled_line("PRESS KEY1-4 8S", NULL, NULL);
  {
    uint32_t start = HAL_GetTick();
    while ((HAL_GetTick() - start) < ST_KEY_WAIT_MS)
    {
      for (k = 0U; k < 4U; k++)
      {
        if (st_key_down(k))
        {
          HAL_Delay(ST_DEBOUNCE_MS);
          if (st_key_down(k))
          {
            pressed = (int32_t)k;
            break;
          }
        }
      }
      if (pressed >= 0)
      {
        break;
      }
      HAL_Delay(2U);
    }
  }
  /* 等待松开（确认按键能回到高电平） */
  if (pressed >= 0)
  {
    uint32_t start = HAL_GetTick();
    while ((HAL_GetTick() - start) < ST_KEY_RELEASE_MS)
    {
      if (!st_key_down((uint32_t)pressed))
      {
        HAL_Delay(ST_DEBOUNCE_MS);
        if (!st_key_down((uint32_t)pressed))
        {
          released = 1;
          break;
        }
      }
      HAL_Delay(2U);
    }
  }
  press_ok = ((pressed >= 0) && released) ? 1 : 0;
  st_begin("KEY_PRESS", press_ok);
  st_kv_str("KEY", (pressed >= 0) ? st_key_name((uint32_t)pressed) : "NONE");
  st_kv_str("RELEASED", released ? "YES" : "NO");
  st_end();
}

/* ------------------------------------------------------------------------- */
/* 11. 编码器自检：TIM2(PA0/PA1, ENC1) 与 TIM3(PA6/PA7, ENC2) 正交编码模式     */
/*     判据：两定时器均为 TI1&TI2 编码器模式、CEN=1、PSC=0、ARR=65535、        */
/*           IC1F=IC2F=6；交互项，10s 内用手转动两轮，TIM2 与 TIM3 计数均变化。 */
/*     只验证计数变化，不验证方向与 4 倍频倍率。                              */
/* ------------------------------------------------------------------------- */
static char st_enc_cfg_ok(TIM_TypeDef *tim)
{
  return (((tim->SMCR & TIM_SMCR_SMS) == TIM_ENCODERMODE_TI12) &&
          ((tim->CR1 & TIM_CR1_CEN) != 0U) &&
          (tim->PSC == 0U) && (tim->ARR == 65535U) &&
          ((tim->CCMR1 & TIM_CCMR1_IC1F) == (6U << 4U)) &&
          ((tim->CCMR1 & TIM_CCMR1_IC2F) == (6U << 12U))) ? 1 : 0;
}

static void st_test_encoder(void)
{
  int start_ok;
  int cfg_ok;
  int moved2 = 0;
  int moved3 = 0;
  uint32_t start2;
  uint32_t start3;
  uint32_t end2;
  uint32_t end3;
  uint32_t t0;

  start_ok = ((HAL_TIM_Encoder_Start(&htim2, TIM_CHANNEL_ALL) == HAL_OK) &&
              (HAL_TIM_Encoder_Start(&htim3, TIM_CHANNEL_ALL) == HAL_OK)) ? 1 : 0;
  cfg_ok = (st_enc_cfg_ok(htim2.Instance) && st_enc_cfg_ok(htim3.Instance)) ? 1 : 0;
  start2 = __HAL_TIM_GET_COUNTER(&htim2);
  start3 = __HAL_TIM_GET_COUNTER(&htim3);

  st_uart_puts("SELFTEST ENCODER WAIT rotate ENC1 and ENC2 wheels within 10000 ms\r\n");
  st_oled_line("ENCODER ", "WAIT", NULL);
  st_oled_line("ROTATE ENC1+ENC2", NULL, NULL);
  t0 = HAL_GetTick();
  while ((HAL_GetTick() - t0) < ST_ENC_WAIT_MS)
  {
    if (__HAL_TIM_GET_COUNTER(&htim2) != start2)
    {
      moved2 = 1;
    }
    if (__HAL_TIM_GET_COUNTER(&htim3) != start3)
    {
      moved3 = 1;
    }
    if (moved2 && moved3)
    {
      break;
    }
    HAL_Delay(2U);
  }
  end2 = __HAL_TIM_GET_COUNTER(&htim2);
  end3 = __HAL_TIM_GET_COUNTER(&htim3);
  (void)HAL_TIM_Encoder_Stop(&htim2, TIM_CHANNEL_ALL);
  (void)HAL_TIM_Encoder_Stop(&htim3, TIM_CHANNEL_ALL);

  st_begin("ENCODER", start_ok && cfg_ok && moved2 && moved3);
  st_kv_str("TIM2_ENC1", moved2 ? "COUNT_OK" : "NO_COUNT");
  st_kv_str("TIM3_ENC2", moved3 ? "COUNT_OK" : "NO_COUNT");
  st_kv_u32("CNT2_START", start2);
  st_kv_u32("CNT2_END", end2);
  st_kv_u32("CNT3_START", start3);
  st_kv_u32("CNT3_END", end3);
  st_end();
}

/* ------------------------------------------------------------------------- */
/* 自检总流程                                                                  */
/* ------------------------------------------------------------------------- */
static void st_run_all(void)
{
  st_pass = 0U;
  st_fail = 0U;

  HAL_Delay(50U);
  st_uart_puts("\r\n=== STM32F103C8T6 SELFTEST (HAL / CubeMX Makefile) ===\r\n");
  st_uart_puts("SELFTEST BEGIN USART1 115200 8N1\r\n");

  /* OLED 显示自检结果：初始化失败（未接/无应答）不阻塞，后面每行显示调用直接返回。
     OLED_Init 内部先延时 100ms，再关显示→配置→整屏清零→最后 0xAF 开显示。 */
  if (OLED_Init(&hi2c1) == HAL_OK)
  {
    st_uart_puts("OLED INIT OK\r\n");
  }
  else
  {
    st_uart_puts("OLED INIT FAIL\r\n");
  }
  st_oled_line("STM32F103 SELFTEST", NULL, NULL);

  st_test_clock();
  st_test_led("LED1", LED1_GPIO_Port, LED1_Pin);
  st_test_led("LED2", LED2_GPIO_Port, LED2_Pin);
  st_test_motor();
  st_test_adc();
  st_test_usart();
  st_test_i2c();
  st_test_pwm();
  st_test_tim1();
  st_test_exti5();
  st_test_keys();
  st_test_encoder();

  st_uart_puts("SELFTEST SUMMARY PASS=");
  st_uart_put_u32(st_pass);
  st_uart_puts(" FAIL=");
  st_uart_put_u32(st_fail);
  st_uart_puts((st_fail == 0U) ? " RESULT=PASS\r\n" : " RESULT=FAIL\r\n");

  /* OLED 汇总（3 行：PASS=<n> / FAIL=<m> / RESULT=PASS|FAIL；不改动 st_pass/st_fail） */
  st_oled_line("PASS=", st_u32_str(st_pass), NULL);
  st_oled_line("FAIL=", st_u32_str(st_fail), NULL);
  st_oled_line("RESULT=", (st_fail == 0U) ? "PASS" : "FAIL", NULL);

  /* OLED I2C 写失败次数（自初始化起累计；0 表示显示链路无传输错误） */
  st_uart_puts("OLED I2C ERR ");
  st_uart_put_u32(OLED_GetI2CErrorCount());
  st_uart_puts("\r\n");

  /* 自检与汇总显示完毕：OLED 切换为分页显示（先整页重绘第 1 页），随后启动电机运行阶段。
     电机状态机、翻页按键与 LED 指示都在主循环中轮询，不使用阻塞等待。 */
  st_page_show(st_page);
  st_motor_start();
}

/* ------------------------------------------------------------------------- */
/* 分页显示：8 行屏中前 ST_PAGE_ROWS(7) 行显示记录，末行固定显示当前电机状态；
   KEY1 上一页 / KEY2 下一页，到头循环。 */
/* ------------------------------------------------------------------------- */
static uint8_t st_page_count(void)
{
  uint8_t pages = (uint8_t)((st_log_count + ST_PAGE_ROWS - 1U) / ST_PAGE_ROWS);

  return (pages == 0U) ? 1U : pages;
}

/* 整页重绘第 page 页：前 7 行取记录的第 page*7 .. page*7+6 行（不足补空行），
   末行固定显示当前电机状态（MOTOR OFF/FWD/STOP/REV）；8 页全发 */
static void st_page_show(uint8_t page)
{
  const char *lines[OLED_PAGES];
  uint8_t i;

  for (i = 0U; i < ST_PAGE_ROWS; i++)
  {
    uint32_t idx = ((uint32_t)page * ST_PAGE_ROWS) + i;
    lines[i] = (idx < st_log_count) ? st_log[idx] : "";
  }
  /* 固定状态行：不参与分页，翻页与电机状态变化时都会保留/刷新 */
  lines[ST_PAGE_ROWS] = st_motor_state_name();
  OLED_ShowLines(lines, OLED_PAGES);
}

/* 翻页：dir < 0 上一页，dir >= 0 下一页；到头/到尾均循环 */
static void st_page_step(int dir)
{
  uint8_t pages = st_page_count();

  if (dir < 0)
  {
    st_page = (st_page == 0U) ? (uint8_t)(pages - 1U) : (uint8_t)(st_page - 1U);
  }
  else
  {
    st_page = (uint8_t)(st_page + 1U);
    if (st_page >= pages)
    {
      st_page = 0U;
    }
  }
  st_page_show(st_page);
}

/* 按键轮询（KEY1..KEY4 共用 ST_DEBOUNCE_MS 稳定消抖，动作均只触发一次）：
   KEY1=上一页，KEY2=下一页；
   KEY3：短按（长按阈值前松手）切换车轮 左→右→两轮→左（松手时生效）；长按（稳定按住 >= ST_KEY_LONG_MS）
         触发一次换向（正转↔反转），长按后松手不再切换车轮；自动阶段中短按→手动左轮(原方向)，长按→手动左轮(新方向)；
   KEY4=急停（立即关断；之后短按 KEY3 从左轮正转开始，长按 KEY3 从左轮反转开始） */
static void st_key_task(void)
{
  uint32_t k;

  for (k = 0U; k < 4U; k++)
  {
    uint32_t now = HAL_GetTick();
    uint8_t down = st_key_down(k) ? 1U : 0U;

    if (down != st_key_raw[k])
    {
      /* 原始电平变化：重新开始消抖计时 */
      st_key_raw[k] = down;
      st_key_tick[k] = now;
    }
    else if ((down != st_key_stable[k]) && ((now - st_key_tick[k]) >= ST_DEBOUNCE_MS))
    {
      /* 稳定达到消抖时间：更新稳定态 */
      st_key_stable[k] = down;
      if (k == ST_MOTOR_WHEEL_KEY)
      {
        if (down != 0U)
        {
          /* KEY3 按下：暂不动作，等松手（短按）或持续到长按阈值（换向） */
          st_k3_press_tick = now;
          st_k3_long_done = 0U;
        }
        else if (st_k3_long_done == 0U)
        {
          st_motor_wheel_next();   /* KEY3 短按（长按阈值前松手）：切换车轮 */
        }
      }
      else if (down != 0U)
      {
        if (k == ST_PAGE_PREV_KEY)
        {
          st_page_step(-1);
        }
        else if (k == ST_PAGE_NEXT_KEY)
        {
          st_page_step(1);
        }
        else
        {
          st_motor_estop();   /* KEY4：急停，立即关断并刷新显示 */
        }
      }
    }

    /* KEY3 长按检测：原始电平仍为按下且稳定按住达到 ST_KEY_LONG_MS 的瞬间触发一次换向（不重复），
       松手不再切换车轮；若在到达阈值前已松手（down==0），等松手消抖完成后按短按处理 */
    if ((k == ST_MOTOR_WHEEL_KEY) && (down != 0U) && (st_key_stable[k] != 0U) && (st_k3_long_done == 0U) &&
        ((now - st_k3_press_tick) >= ST_KEY_LONG_MS))
    {
      st_k3_long_done = 1U;
      st_motor_wheel_dir_toggle();
    }
  }
}

/* ------------------------------------------------------------------------- */
/* 电机运行阶段：                                                              */
/* - 自动阶段（自检汇总后执行一次）：两轮正转 -> 停 -> 反转 -> 停 -> 关 PWM、STBY 低；      */
/*   由 st_motor_start() 启动，st_motor_task() 按 HAL_GetTick() 非阻塞推进。               */
/* - 手动车轮模式（KEY3）：短按（松手时）在 左轮 → 右轮 → 两轮 → 左轮… 循环；长按（>=ST_KEY_LONG_MS）  */
/*   切换手动方向（正转↔反转），方向在后续短按切轮时保持，直到再次长按或 KEY4 急停/自动关闭复位为正转；  */
/*   选中轮 30% 转动并持续，未选中轮 CCR=0 且方向脚全低；先停上一组再启动新一组。自动阶段中按 KEY3 立即 */
/*   切入手动并从左轮开始（短按=原方向，长按=新方向）；KEY4 急停（st_motor_off，立即关断），急停后      */
/*   短按 KEY3 从左轮正转开始、长按 KEY3 从左轮反转开始。                                            */
/* 串口：自动启动回读 MOTOR PWM ...，状态切换 MOTOR FWD/STOP/REV；手动切换 MOTOR WHEEL LEFT/     */
/* RIGHT/BOTH；关断 MOTOR OFF [ESTOP] CR1/CCER/STBY 回读。OLED 末行固定显示当前状态。            */
/* ------------------------------------------------------------------------- */

/* 当前电机状态文字（OLED 固定状态行与串口 MOTOR 状态行共用） */
static const char *st_motor_state_name(void)
{
  switch (st_motor_state)
  {
    case ST_MOTOR_FWD:
      return "MOTOR FWD";
    case ST_MOTOR_STOP1:
    case ST_MOTOR_STOP2:
      return "MOTOR STOP";
    case ST_MOTOR_REV:
      return "MOTOR REV";
    case ST_MOTOR_WHEEL_LEFT:
      return (st_wheel_reverse != 0U) ? "MOTOR WHEEL LEFT REV" : "MOTOR WHEEL LEFT";
    case ST_MOTOR_WHEEL_RIGHT:
      return (st_wheel_reverse != 0U) ? "MOTOR WHEEL RIGHT REV" : "MOTOR WHEEL RIGHT";
    case ST_MOTOR_WHEEL_BOTH:
      return (st_wheel_reverse != 0U) ? "MOTOR WHEEL BOTH REV" : "MOTOR WHEEL BOTH";
    default:
      return "MOTOR OFF";
  }
}

/* 方向脚（PB12~PB15）：先全拉低再置位，避免换向瞬间同一通道 IN1/IN2 同时为高。
   正转：AIN1=BIN1=高、AIN2=BIN2=低；反转：AIN1=BIN1=低、AIN2=BIN2=高（两通道同向） */
static void st_motor_set_dir(int forward)
{
  const uint16_t dir_pins = MOTOR_AIN1_Pin | MOTOR_AIN2_Pin | MOTOR_BIN1_Pin | MOTOR_BIN2_Pin;

  HAL_GPIO_WritePin(GPIOB, dir_pins, GPIO_PIN_RESET);
  if (forward)
  {
    HAL_GPIO_WritePin(GPIOB, MOTOR_AIN1_Pin | MOTOR_BIN1_Pin, GPIO_PIN_SET);
  }
  else
  {
    HAL_GPIO_WritePin(GPIOB, MOTOR_AIN2_Pin | MOTOR_BIN2_Pin, GPIO_PIN_SET);
  }
}

/* 停止驱动（滑行）：方向脚全低；STBY 与 PWM 保持当前状态 */
static void st_motor_coast(void)
{
  HAL_GPIO_WritePin(GPIOB, MOTOR_AIN1_Pin | MOTOR_AIN2_Pin | MOTOR_BIN1_Pin | MOTOR_BIN2_Pin,
                    GPIO_PIN_RESET);
}

/* 启动回读（STBY 拉高后调用）：HAL_TIM_PWM_Start 返回值 + TIM4 的 CR1/CCER 原始值及
   CEN/CC3E/CC4E 位 + CCR3/CCR4 + STBY 引脚回读，一行串口输出，确认 PWM 真正启动 */
static void st_motor_pwm_report(int ok3, int ok4)
{
  uint32_t cr1 = htim4.Instance->CR1;
  uint32_t ccer = htim4.Instance->CCER;

  st_uart_puts("MOTOR PWM pwm3=");
  st_uart_puts(ok3 ? "OK" : "ERR");
  st_uart_puts(" pwm4=");
  st_uart_puts(ok4 ? "OK" : "ERR");
  st_uart_puts(" CR1=");
  st_uart_put_hex16(cr1);
  st_uart_puts(" CCER=");
  st_uart_put_hex16(ccer);
  st_uart_puts(" CEN=");
  st_uart_put_u32(((cr1 & TIM_CR1_CEN) != 0U) ? 1U : 0U);
  st_uart_puts(" CC3E=");
  st_uart_put_u32(((ccer & TIM_CCER_CC3E) != 0U) ? 1U : 0U);
  st_uart_puts(" CC4E=");
  st_uart_put_u32(((ccer & TIM_CCER_CC4E) != 0U) ? 1U : 0U);
  st_uart_puts(" CCR3=");
  st_uart_put_u32(__HAL_TIM_GET_COMPARE(&htim4, TIM_CHANNEL_3));
  st_uart_puts(" CCR4=");
  st_uart_put_u32(__HAL_TIM_GET_COMPARE(&htim4, TIM_CHANNEL_4));
  st_uart_puts(" STBY=");
  st_uart_put_u32((HAL_GPIO_ReadPin(MOTOR_STBY_GPIO_Port, MOTOR_STBY_Pin) == GPIO_PIN_SET) ? 1U : 0U);
  st_end();
}

/* 进入新状态：更新状态与计时起点，串口输出状态行，并刷新当前页（OLED 末行状态） */
static void st_motor_enter(st_motor_state_t next)
{
  st_motor_state = next;
  st_motor_t0 = HAL_GetTick();
  st_uart_puts(st_motor_state_name());
  st_end();
  st_page_show(st_page);
}

/* 自动电机阶段启动（仅自检汇总后 st_run_all() 调用一次）：先停两通道再恢复 PB8/PB9 为
   TIM4_CH3/CH4 复用推挽，设两轮 30% 占空比与正转方向，启动 PWM 后最后拉高 STBY；
   打印启动回读与 MOTOR FWD，刷新 OLED 状态行。KEY3 不再调用本函数（改为车轮切换）。 */
static void st_motor_start(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  HAL_StatusTypeDef s3;
  HAL_StatusTypeDef s4;

  /* 先停两通道（幂等）：确保 HAL 通道状态为 READY，随后的 HAL_TIM_PWM_Start 才会真正执行
     （PWM_TIM4 自检已停止两通道，这一步只做无害的 CCxE/CEN 清零）。 */
  (void)HAL_TIM_PWM_Stop(&htim4, TIM_CHANNEL_3);
  (void)HAL_TIM_PWM_Stop(&htim4, TIM_CHANNEL_4);

  /* PWM_TIM4 自检收尾把 PB8/PB9 切回了普通输出低电平，这里恢复 TIM4 复用功能 */
  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_3, MOTOR_RUN_DUTY_CCR);
  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_4, MOTOR_RUN_DUTY_CCR);
  GPIO_InitStruct.Pin = MOTOR_PWMA_Pin | MOTOR_PWMB_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  st_motor_set_dir(1);
  s3 = HAL_TIM_PWM_Start(&htim4, TIM_CHANNEL_3);
  s4 = HAL_TIM_PWM_Start(&htim4, TIM_CHANNEL_4);
  HAL_GPIO_WritePin(MOTOR_STBY_GPIO_Port, MOTOR_STBY_Pin, GPIO_PIN_SET);

  st_motor_state = ST_MOTOR_FWD;
  st_motor_t0 = HAL_GetTick();

  /* 启动回读 + 状态行 + OLED 末行刷新（状态与计时先就绪，打印/重绘耗时约几十 ms） */
  st_motor_pwm_report((s3 == HAL_OK) ? 1 : 0, (s4 == HAL_OK) ? 1 : 0);
  st_uart_puts(st_motor_state_name());
  st_end();
  st_page_show(st_page);
}

/* 关闭电机（幂等，只做硬件关断并置状态）：方向脚全低 -> STBY 拉低 -> CCR 清零并停 PWM
   -> PB8/PB9 恢复普通输出低。不打印、不重绘，由调用方统一报告。 */
static void st_motor_off(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  st_motor_coast();
  HAL_GPIO_WritePin(MOTOR_STBY_GPIO_Port, MOTOR_STBY_Pin, GPIO_PIN_RESET);
  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_3, 0U);
  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_4, 0U);
  (void)HAL_TIM_PWM_Stop(&htim4, TIM_CHANNEL_3);
  (void)HAL_TIM_PWM_Stop(&htim4, TIM_CHANNEL_4);
  HAL_GPIO_WritePin(GPIOB, MOTOR_PWMA_Pin | MOTOR_PWMB_Pin, GPIO_PIN_RESET);
  GPIO_InitStruct.Pin = MOTOR_PWMA_Pin | MOTOR_PWMB_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);
  st_motor_state = ST_MOTOR_OFF;
  st_wheel_reverse = 0U;   /* 关闭/急停后手动方向复位为正转（下次短按 KEY3 从左轮正转开始） */
}

/* 关断并报告：先执行 st_motor_off()（硬件立即关断），再串口输出
   "MOTOR OFF[ ESTOP] CR1/CCER/STBY" 回读，并刷新 OLED 状态行。estop != 0 表示 KEY4 急停。 */
static void st_motor_off_report(int estop)
{
  st_motor_off();
  st_uart_puts("MOTOR OFF");
  if (estop)
  {
    st_uart_puts(" ESTOP");
  }
  st_uart_puts(" CR1=");
  st_uart_put_hex16(htim4.Instance->CR1);
  st_uart_puts(" CCER=");
  st_uart_put_hex16(htim4.Instance->CCER);
  st_uart_puts(" STBY=");
  st_uart_put_u32((HAL_GPIO_ReadPin(MOTOR_STBY_GPIO_Port, MOTOR_STBY_Pin) == GPIO_PIN_SET) ? 1U : 0U);
  st_end();
  st_page_show(st_page);
}

/* KEY4 急停：立即执行 st_motor_off() 关断；已在 OFF 时也重新执行一次（幂等）并输出回读 */
static void st_motor_estop(void)
{
  st_motor_off_report(1);
}

/* 手动车轮模式启动/切换（KEY3 短按切轮 / 长按换向）：sel = WHEEL_LEFT / WHEEL_RIGHT / WHEEL_BOTH。
   方向由 st_wheel_reverse 决定：0=正转（AIN1/BIN1 高、AIN2/BIN2 低），1=反转（AIN2/BIN2 高、AIN1/BIN1 低），
   未选中轮方向脚保持全低。顺序：先停掉上一组（两通道 Stop、CCR 清零、方向脚全低）→ 恢复 PB8/PB9 的
   TIM4 复用推挽 → 仅选中轮按当前手动方向置位 → 选中轮 CCR=1080（30%）、未选中轮 CCR=0 → 两通道启动
   （未选中通道 CCR=0，PWM1 输出恒低）→ 最后拉高 STBY。状态置为对应手动状态，串口输出状态行
   （正转 MOTOR WHEEL LEFT/RIGHT/BOTH；反转 MOTOR WHEEL LEFT/RIGHT/BOTH REV），并刷新 OLED 末行状态。 */
static void st_motor_wheel_start(st_motor_state_t sel)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  int left = ((sel == ST_MOTOR_WHEEL_LEFT) || (sel == ST_MOTOR_WHEEL_BOTH)) ? 1 : 0;
  int right = ((sel == ST_MOTOR_WHEEL_RIGHT) || (sel == ST_MOTOR_WHEEL_BOTH)) ? 1 : 0;

  /* 1) 先停掉上一组：两通道 Stop → CCR 清零 → 方向脚全低（上一组不转、新一组尚未给方向） */
  (void)HAL_TIM_PWM_Stop(&htim4, TIM_CHANNEL_3);
  (void)HAL_TIM_PWM_Stop(&htim4, TIM_CHANNEL_4);
  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_3, 0U);
  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_4, 0U);
  st_motor_coast();

  /* 2) PB8/PB9 恢复 TIM4_CH3/CH4 复用推挽（自动阶段结束/急停后为普通输出低电平） */
  GPIO_InitStruct.Pin = MOTOR_PWMA_Pin | MOTOR_PWMB_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /* 3) 方向：仅选中轮按当前手动方向置位（A 路左轮：AIN1=PB12 / AIN2=PB13；B 路右轮：BIN1=PB14 / BIN2=PB15） */
  if (left != 0)
  {
    HAL_GPIO_WritePin(GPIOB, (st_wheel_reverse != 0U) ? MOTOR_AIN2_Pin : MOTOR_AIN1_Pin, GPIO_PIN_SET);
  }
  if (right != 0)
  {
    HAL_GPIO_WritePin(GPIOB, (st_wheel_reverse != 0U) ? MOTOR_BIN2_Pin : MOTOR_BIN1_Pin, GPIO_PIN_SET);
  }

  /* 4) 占空比：选中轮 CCR=1080（30%），未选中轮 CCR 保持 0 */
  if (left != 0)
  {
    __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_3, MOTOR_RUN_DUTY_CCR);
  }
  if (right != 0)
  {
    __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_4, MOTOR_RUN_DUTY_CCR);
  }

  /* 5) 两通道都启动（未选中通道 CCR=0，PWM1 模式输出恒低），最后拉高 STBY 使能驱动芯片 */
  (void)HAL_TIM_PWM_Start(&htim4, TIM_CHANNEL_3);
  (void)HAL_TIM_PWM_Start(&htim4, TIM_CHANNEL_4);
  HAL_GPIO_WritePin(MOTOR_STBY_GPIO_Port, MOTOR_STBY_Pin, GPIO_PIN_SET);

  st_motor_state = sel;
  st_motor_t0 = HAL_GetTick();

  /* 串口状态行（每次切换一行）+ OLED 末行状态 */
  st_uart_puts(st_motor_state_name());
  st_end();
  st_page_show(st_page);
}

/* KEY3 车轮切换：LEFT→RIGHT→BOTH→LEFT 循环；自动阶段任意状态（或 OFF，含急停后）按下 → 先停当前
   状态机/输出，再从左轮开始手动模式；手动模式中按下则切到下一组。 */
static void st_motor_wheel_next(void)
{
  st_motor_state_t next;

  if (st_motor_state == ST_MOTOR_WHEEL_LEFT)
  {
    next = ST_MOTOR_WHEEL_RIGHT;
  }
  else if (st_motor_state == ST_MOTOR_WHEEL_RIGHT)
  {
    next = ST_MOTOR_WHEEL_BOTH;
  }
  else
  {
    next = ST_MOTOR_WHEEL_LEFT;   /* BOTH→LEFT；OFF 与自动阶段(FWD/STOP1/REV/STOP2)→左轮 */
  }
  st_motor_wheel_start(next);
}

/* KEY3 长按换向（正转↔反转，并立即生效）：先翻转手动方向标志 st_wheel_reverse，再重设当前选择：
   当前为手动 WHEEL_LEFT/RIGHT/BOTH → 同组轮子以新方向重启（先停上一组再启动）；当前为 OFF 或自动阶段
   （FWD/STOP1/REV/STOP2）→ 先停当前输出，以新方向从左轮进入手动模式。串口/OLED 随 wheel_start 刷新
   （反转为 MOTOR WHEEL LEFT/RIGHT/BOTH REV）。长按只触发一次，松手不切换车轮；急停 st_motor_off 复位方向。 */
static void st_motor_wheel_dir_toggle(void)
{
  st_motor_state_t sel;

  st_wheel_reverse = (st_wheel_reverse == 0U) ? 1U : 0U;
  if ((st_motor_state == ST_MOTOR_WHEEL_LEFT) || (st_motor_state == ST_MOTOR_WHEEL_RIGHT) ||
      (st_motor_state == ST_MOTOR_WHEEL_BOTH))
  {
    sel = st_motor_state;
  }
  else
  {
    sel = ST_MOTOR_WHEEL_LEFT;
  }
  st_motor_wheel_start(sel);
}

/* 电机状态机单步（非阻塞）：进入新状态时以 HAL_GetTick() 重新计时 */
static void st_motor_task(void)
{
  uint32_t elapsed;

  if (st_motor_state == ST_MOTOR_OFF)
  {
    return;
  }
  elapsed = HAL_GetTick() - st_motor_t0;
  switch (st_motor_state)
  {
    case ST_MOTOR_FWD:
      if (elapsed >= MOTOR_RUN_FWD_MS)
      {
        st_motor_coast();
        st_motor_enter(ST_MOTOR_STOP1);
      }
      break;
    case ST_MOTOR_STOP1:
      if (elapsed >= MOTOR_RUN_STOP_MS)
      {
        st_motor_set_dir(0);
        st_motor_enter(ST_MOTOR_REV);
      }
      break;
    case ST_MOTOR_REV:
      if (elapsed >= MOTOR_RUN_REV_MS)
      {
        st_motor_coast();
        st_motor_enter(ST_MOTOR_STOP2);
      }
      break;
    case ST_MOTOR_STOP2:
      if (elapsed >= MOTOR_RUN_STOP_MS)
      {
        st_motor_off_report(0);
      }
      break;
    case ST_MOTOR_WHEEL_LEFT:
    case ST_MOTOR_WHEEL_RIGHT:
    case ST_MOTOR_WHEEL_BOTH:
      /* 手动车轮模式：持续运行，直到再按 KEY3 切换或 KEY4 急停 */
      break;
    default:
      st_motor_off_report(0);
      break;
  }
}

/* ------------------------------------------------------------------------- */
/* LED 指示（非阻塞，替代原主循环中的 HAL_Delay 阻塞）：                      */
/*   全部通过：LED2 灭，LED1 1Hz 心跳（亮 100ms / 灭 900ms）；                */
/*   存在失败：LED1 灭，LED2 常亮。                                           */
/* ------------------------------------------------------------------------- */
static void st_led_task(void)
{
  uint32_t now = HAL_GetTick();

  if (st_fail != 0U)
  {
    HAL_GPIO_WritePin(LED1_GPIO_Port, LED1_Pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(LED2_GPIO_Port, LED2_Pin, GPIO_PIN_RESET);
    return;
  }
  HAL_GPIO_WritePin(LED2_GPIO_Port, LED2_Pin, GPIO_PIN_SET);
  if ((now - st_led_tick) >= ((st_led_on != 0U) ? 100U : 900U))
  {
    st_led_tick = now;
    st_led_on = (st_led_on != 0U) ? 0U : 1U;
    HAL_GPIO_WritePin(LED1_GPIO_Port, LED1_Pin, (st_led_on != 0U) ? GPIO_PIN_RESET : GPIO_PIN_SET);
  }
}

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_ADC1_Init();
  MX_I2C1_Init();
  MX_I2C2_Init();
  MX_TIM1_Init();
  MX_TIM2_Init();
  MX_TIM3_Init();
  MX_TIM4_Init();
  MX_USART1_UART_Init();
  /* USER CODE BEGIN 2 */
  st_run_all();
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    /* 非阻塞主循环：电机状态机 + 按键（KEY1/2 翻页、KEY3 短按切轮/长按换向、KEY4 急停）+ LED 指示 */
    st_motor_task();
    st_key_task();
    st_led_task();
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};
  RCC_PeriphCLKInitTypeDef PeriphClkInit = {0};

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.HSEPredivValue = RCC_HSE_PREDIV_DIV1;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLMUL = RCC_PLL_MUL9;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2) != HAL_OK)
  {
    Error_Handler();
  }
  PeriphClkInit.PeriphClockSelection = RCC_PERIPHCLK_ADC;
  PeriphClkInit.AdcClockSelection = RCC_ADCPCLK2_DIV6;
  if (HAL_RCCEx_PeriphCLKConfig(&PeriphClkInit) != HAL_OK)
  {
    Error_Handler();
  }
}

/* USER CODE BEGIN 4 */
/**
  * @brief  TIM 更新中断回调：仅统计 TIM1 的 5ms 时基中断次数
  */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
  if (htim->Instance == TIM1)
  {
    st_tim1_ticks++;
  }
}

/**
  * @brief  EXTI 回调：仅统计 PB5(MPU_INT) 中断次数
  */
void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
  if (GPIO_Pin == MPU_INT_Pin)
  {
    st_exti5_events++;
  }
}
/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* 初始化失败（如 HSE 起振失败）：关闭中断并点亮 LED1(PC13, 低电平)常亮。
     此时 USART1 可能尚不可用，因此无法通过串口输出。 */
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  __disable_irq();
  __HAL_RCC_GPIOC_CLK_ENABLE();
  HAL_GPIO_WritePin(GPIOC, GPIO_PIN_13, GPIO_PIN_RESET);
  GPIO_InitStruct.Pin = GPIO_PIN_13;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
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
