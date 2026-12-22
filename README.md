# STM32F103C8T6 精简自检固件（HAL + CubeMX Makefile 工程结构）

> **项目简介**：本仓库是面向 STM32F103C8T6 最小系统板（LQFP48，64KB Flash / 20KB RAM）的裸机自检固件，基于 STM32F1xx HAL 库，采用 CubeMX 风格的 Makefile 工程结构，使用 `arm-none-eabi-gcc` + `make` 构建（`make` 生成 `build/selftest.elf/.hex/.bin/.map`）。固件通过 USART1（115200 8N1）逐项输出自检结果并在 0.96 寸 SSD1306 OLED 上显示，自检汇总后自动执行一次电机运行阶段；之后 KEY1/KEY2 翻页，KEY3 短按切换车轮（左轮→右轮→两轮）、长按换向，KEY4 急停。

依据附件 `STM32F103C8T6_CubeMX_Pinout_Config.html` 的引脚/外设配置编写的**裸机自检固件**，
并按用户新要求在 15 项自检汇总显示后增加一次**电机运行阶段**与 **OLED 分页翻页**（KEY3 短按手动切换车轮：左轮→右轮→两轮，长按换向：正转↔反转，KEY4 急停）：
不含小车闭环/业务逻辑（无 PID、无姿态解算；电机在自检结束后按固定状态机自动运行一次：两轮正转 2s→停 1s→反转 2s→停 1s→关闭，此后可用 KEY3 短按手动切换左轮/右轮/两轮持续转动、长按切换正转/反转方向，KEY4 随时急停；OLED 只用于显示自检结果与电机状态）。
- MCU：STM32F103C8T6（LQFP48，64KB Flash / 20KB RAM）
- 库：STM32F1xx HAL（FW_F1 V1.8.7），无 LL 直驱、无动态内存、无浮点 `printf`、无 RTOS
- 工具链：`arm-none-eabi-gcc`（GNU Tools for STM32 14.3.1）+ GNU Make
- 串口：USART1（PA9/PA10）115200 8N1，输出 `SELFTEST <项> PASS/FAIL ...`
- OLED：0.96 寸 SSD1306（128×64，I2C1 PB6/PB7，7 位地址 0x3C）。自检期间每完成一项显示一行、交互项显示等待提示、结束显示汇总（超过 8 行向上滚动）；**自检汇总后（电机运行阶段开始）切换为分页显示全部 23 行记录（每页前 7 行翻页、末行固定显示当前电机状态 `MOTOR OFF/FWD/STOP/REV` 或手动 `MOTOR WHEEL LEFT/RIGHT/BOTH`（反转加 ` REV`），共 4 页），KEY1 上一页 / KEY2 下一页循环翻页，直到复位**；KEY3 短按切轮/长按换向、KEY4 急停，不翻页
- 电机：自检阶段（除 `MOTOR_GPIO` 全方向低时的短暂回读外）STBY 保持低；自检汇总显示完成后才进入自动电机运行阶段：**两轮正转 2s → 停 1s → 反转 2s → 停 1s → 关 PWM 并把 STBY 拉低**（30% 占空比，CCR=1080，ARR=3599，20kHz），由主循环基于 `HAL_GetTick()` 的非阻塞状态机推进，期间及之后按键翻页可用；**自检结束后 KEY3 短按可在 左轮 → 右轮 → 两轮 间循环手动切换（选中轮 30% 持续转动，未选中轮 CCR=0 且方向脚全低），长按 ≥800ms 切换手动方向（正转↔反转，方向在短按切轮时保持，急停/自动关闭复位为正转）**，KEY4 随时急停（立即关 PWM、STBY 拉低）；自动启动/状态切换/关断与每次手动切换/换向/急停均输出 `MOTOR ...` 串口行（见第 2.1、3 节）
- 状态指示：LED1(PC13)、LED2(PA12)，低电平点亮

> **重要：** 本工程的工程骨架是**手写**的（CubeMX 无界面生成在本机环境失败，详见[第 9 节](#9-工程生成方式与手写部分说明)）。已用 `make` 实测编译通过（0 error / 0 warning），并已通过 ST-Link 烧录到真实 STM32F103C8T6 板实测自检、电机运行阶段、按键与 OLED 分页路径（见[第 7 节](#7-已验证与未验证)）。
>
> **烧录提醒：** 2026-12-19 排查用户“PWM 无输出、翻页无反应”时，用 ST-Link 读回板上 64KB Flash，发现其与 `tools/flash_on_board_20261217.bin`（2026-12-17 的旧自检镜像，无电机阶段/无分页代码）**逐字节一致**——板上跑的是旧固件，新功能从未上板。重新烧录本次构建后实测正常。若再次出现“只显示汇总、没有 `MOTOR ...` 串口行、按键无反应”，请先确认烧录的是最新 `build/selftest.elf`（或 `build/debug/selftest.elf`），并核对串口是否出现 `MOTOR PWM ...` / `MOTOR FWD`。

---

## 1. 引脚与外设配置（唯一依据：HTML）

| 引脚 | User Label | 配置（与 HTML 一致） | 用途/自检 |
|---|---|---|---|
| PC13 | LED1 | GPIO_Output，推挽，无上下拉，Low 速度，初始 High（灭） | 状态灯 1 / LED1 自检 |
| PA12 | LED2 | GPIO_Output，推挽，无上下拉，Low 速度，初始 High（灭） | 状态灯 2 / LED2 自检 |
| PA2~PA5 | KEY1~KEY4 | GPIO_Input，内部上拉（低电平有效） | 按键自检；自检结束进入主循环后：KEY1=上一页、KEY2=下一页、KEY3=短按切换车轮（左轮→右轮→两轮循环，手动持续转动）/长按≥800ms换向（正转↔反转）、KEY4=急停（立即关断并拉低 STBY） |
| PA0/PA1 | ENC1_A/ENC1_B | TIM2_CH1/TIM2_CH2，编码器模式 | 编码器 1 自检 |
| PA6/PA7 | ENC2_A/ENC2_B | TIM3_CH1/TIM3_CH2，编码器模式 | 编码器 2 自检 |
| PB0 | VBAT_ADC | ADC1_IN8（模拟输入） | 电池电压 ADC 自检 |
| PA9/PA10 | BT_TX/BT_RX | USART1_TX/RX，115200 8N1，无流控，开启 USART1 中断 | 自检结果输出 + USART1 自检 |
| PB6/PB7 | OLED_SCL/OLED_SDA | I2C1，Fast Mode 400kHz（`OLED_I2C_USE_100K=1` 可降为 100kHz），7-bit | OLED(0x3C) 探测 + 自检结果显示（SSD1306） |
| PB10/PB11 | SENS_SCL/SENS_SDA | I2C2，Fast Mode 400kHz，7-bit | MPU6050(0x68) / 循迹模块探测 |
| PB12~PB15 | MOTOR_AIN1/AIN2/BIN1/BIN2 | GPIO_Output，推挽，无上下拉，Medium 速度，初始 Low | 电机方向脚回读自检；电机运行阶段控制两轮正/反转方向 |
| PA8 | MOTOR_STBY | GPIO_Output，推挽，无上下拉，Low 速度，初始 Low | 待机脚回读自检；仅电机运行阶段拉高使能驱动芯片 |
| PB8/PB9 | MOTOR_PWMA/PWMB | TIM4_CH3/CH4，PWM 模式 1，PSC=0，ARR=3599（20kHz），Pulse=0，OC 预装载，极性 High | 20kHz PWM 自检；电机运行阶段输出 30% 占空比 PWM（CCR=1080） |
| PB5 | MPU_INT | GPIO_EXTI5，上升沿，下拉；EXTI9_5 中断使能 | EXTI5 中断链路自检 |
| PD0/PD1 | — | HSE 8MHz 晶振 | 时钟源 |
| PA13/PA14 | — | SWD（Serial Wire，释放 JTAG 引脚） | 下载调试 |

时钟树（HTML）：HSE 8MHz → PLL ×9 → SYSCLK/HCLK 72MHz；AHB /1；APB1 /2（PCLK1 36MHz，定时器 72MHz）；APB2 /1（PCLK2 72MHz）；ADC 预分频 /6 → ADCCLK 12MHz；Flash Latency 2；LSE 关闭；时基 SysTick。
NVIC：优先级分组 4；TIM1_UP、USART1、EXTI9_5 中断使能（优先级 0）；SysTick 优先级 15。

---

## 2. 自检项与通过/失败判据

每项均输出一行 `SELFTEST <ITEM> PASS|FAIL <KEY=VALUE>...`，末尾输出 `SELFTEST SUMMARY PASS=<n> FAIL=<m> RESULT=PASS|FAIL`；
同时在 OLED 上追加一行 `<ITEM> PASS|FAIL`，交互项等待时显示提示，结束显示 `PASS=<n>` / `FAIL=<m>` / `RESULT=PASS|FAIL`；自检汇总显示后进入电机运行阶段，OLED 改为分页显示（见第 2.1 节与第 3.1 节）。
共 15 项：`CLOCK`、`LED1`、`LED2`、`MOTOR_GPIO`、`ADC`、`USART1`、`I2C1_OLED`、`I2C2_MPU6050`、`I2C2_TRACK`、`PWM_TIM4`、`TIM1_5MS`、`EXTI5`、`KEY_IDLE`、`KEY_PRESS`、`ENCODER`。

| # | 自检项 | 外设/引脚 | 通过判据（全部满足才 PASS） | 依赖硬件/交互 |
|---|---|---|---|---|
| 1 | `CLOCK` | RCC/HSE/PLL/ADC 分频 | HSE 就绪；SYSCLK 源为 PLL；SYSCLK=HCLK=72MHz；PCLK1=36MHz；PCLK2=72MHz；ADCPRE=/6 且 ADCCLK=12MHz | 无（需 8MHz 晶振起振成功，否则进入 `Error_Handler`，LED1 常亮） |
| 2 | `LED1` | PC13 | 初始回读为高（灭）；写低后回读为低；写高后回读为高（真实引脚电平回读，可发现短路/卡死） | 板载 LED1 |
| 3 | `LED2` | PA12 | 同 LED1 | 外接 LED2（**按低电平点亮假设**，见第 6 节） |
| 4 | `MOTOR_GPIO` | PB12~PB15、PA8 | 方向脚两组互补图案（1010/0101）回读均一致；STBY 拉高回读高、拉低回读低。测试时 AIN/BIN 全低且 STBY 才短暂拉高，电机不会转 | 无（安全） |
| 5 | `ADC` | PB0 / ADC1_IN8 | 自校准返回 HAL_OK；8 次软件单次转换全部完成；均值在 `[16, 4080]`（非对地/对电源饱和）；8 次极差 `max-min ≤ 64 LSB`（信号稳定） | 需 PB0 接分压网络（33k/10k + 100nF）；未接/悬空可能 FAIL |
| 6 | `USART1` | PA9/PA10 | BRR 对应 115200（`PCLK2/BRR == 115200`）；CR1 的 UE/TE/RE 均置位；`HAL_UART_Transmit` 发送固定标记串返回 HAL_OK；TC 置位；发送完成后 PA9 空闲回读为高 | 需对端观察串口输出才能确认真正收到 |
| 7 | `I2C1_OLED` | PB6/PB7 | 0x3C ACK；I2C1 配置为 400000（改 100kHz 开关后为 100000） | 需 OLED 模块及上拉 |
| 8 | `I2C2_MPU6050` | PB10/PB11 | 0x68 ACK；I2C2 配置为 400000 | 需 MPU6050（AD0=GND）及上拉 |
| 9 | `I2C2_TRACK` | PB10/PB11 | 0x4C 或 0x12 **任一** ACK；I2C2 配置为 400000 | 需循迹模块（地址不确定，见第 6 节） |
| 10 | `PWM_TIM4` | PB8/PB9 / TIM4 | PSC=0、ARR=3599、CEN=1 → 计算频率 20000Hz；临时 CCR3=CCR4=1800 并回读一致；CNT 在 2ms 内变化；PB8、PB9 在 400 次紧密回读中均同时出现高/低电平（真实翻转） | 无（STBY 保持低，电机不转） |
| 11 | `TIM1_5MS` | TIM1 | PSC=71、ARR=4999；启动后累计 10 次更新中断所需时间在 `46..56ms`（理论 50ms，SysTick 1ms 分辨率） | 无 |
| 12 | `EXTI5` | PB5 / EXTI5 | IMR5=1、RTSR5=1、FTSR5=0；写 `EXTI_SWIER` 软件触发后回调计数 > 0 | 不依赖 MPU INT 真实电平（仅验证 EXTI/NVIC/回调链路） |
| 13 | `KEY_IDLE` | PA2~PA5 | 4 键各三连采均为高（上拉正常，无卡死/对地短路） | 无 |
| 14 | `KEY_PRESS` | PA2~PA5 | **交互项**：8s 内按下任一键（20ms 消抖稳定为低），并在 3s 内松开（20ms 稳定为高） | 操作者在 8s 内按键 |
| 15 | `ENCODER` | TIM2/TIM3 | **交互项**：两定时器均为 TI1&TI2 编码器模式、CEN=1、PSC=0、ARR=65535、IC1F=IC2F=6；10s 内转动两轮后 TIM2、TIM3 计数均相对初值变化 | 操作者在 10s 内用手转动两路轮子（方向与 4 倍频倍率不校验） |

**测试顺序**：CLOCK → LED1 → LED2 → MOTOR_GPIO → ADC → USART1 → I2C1_OLED → I2C2_MPU6050 → I2C2_TRACK → PWM_TIM4 → TIM1_5MS → EXTI5 → KEY_IDLE → KEY_PRESS → ENCODER → SUMMARY →（OLED 汇总 3 行）→ **电机运行阶段 + 分页显示**。
被动项约 1 秒内完成；`KEY_PRESS` 与 `ENCODER` 为交互项，超时即判 FAIL（表示该项未被验证）。

### 2.1 电机运行阶段：自动流程 + KEY3 手动车轮模式（自检汇总之后，用户新要求）

触发时机：15 项自检全部完成、串口 `SELFTEST SUMMARY ...` 与 OLED 汇总 3 行已显示、串口 `OLED I2C ERR <n>` 已输出之后，`st_run_all()` 末尾先整页重绘 OLED 第 1 页，再调用 `st_motor_start()` 启动自动电机阶段。**15 项自检项的逻辑、判据与原有串口行均未改动；电机阶段在启动、状态切换、手动切换和关断时追加 `MOTOR ...` 串口行（见下）。**

**触发时刻不是固定 20s：** 若完全不操作，KEY_PRESS 等满 8s、ENCODER 等满 10s，加上其他项约 1s，自动电机阶段约在上电后 **19s** 开始，持续 6s 后结束（约 25s 关断）；若在交互项中及时按键并转动轮子，自动阶段会明显提前（最快约 2~3s 即可开始）；手动车轮模式（KEY3）只在自检结束进入主循环后才生效。因此示波器/逻辑分析仪测量应以串口 `MOTOR PWM ...` / `MOTOR FWD` 行为时间基准，或按 KEY3 切到手动车轮模式，不要只按固定秒数去测。

#### A. 自动运行阶段（自检汇总后自动执行一次，保持不变）

主循环中用 `HAL_GetTick()` 驱动的非阻塞状态机（`st_motor_task()`，不使用 `HAL_Delay`）：

| 状态 | 时长宏（默认） | PA8 STBY | PB8/PB9 PWM | PB12~PB15 方向（AIN1/AIN2/BIN1/BIN2） | 车轮 |
|---|---|---|---|---|---|
| `ST_MOTOR_FWD` 正转 | `MOTOR_RUN_FWD_MS`（2000 ms） | 高 | 20kHz，30%（CCR=1080） | 1 / 0 / 1 / 0 | 两轮正转 |
| `ST_MOTOR_STOP1` 停 | `MOTOR_RUN_STOP_MS`（1000 ms） | 高 | 保持 30% | 0 / 0 / 0 / 0（滑行） | 停 |
| `ST_MOTOR_REV` 反转 | `MOTOR_RUN_REV_MS`（2000 ms） | 高 | 20kHz，30%（CCR=1080） | 0 / 1 / 0 / 1 | 两轮反转 |
| `ST_MOTOR_STOP2` 停 | `MOTOR_RUN_STOP_MS`（1000 ms） | 高 | 保持 30% | 0 / 0 / 0 / 0（滑行） | 停 |
| `ST_MOTOR_OFF` 关闭 | — | **低** | **停止**（CCR 清零、两通道 Stop、TIM4 CEN 清 0） | 0 / 0 / 0 / 0 | 停 |

- 总时长约 `2000 + 1000 + 2000 + 1000 = 6000 ms`（实际受主循环轮询粒度影响，仅有 1ms SysTick 分辨率），顺序为：正转 2s → 停 1s → 反转 2s → 停 1s → 关闭。
- 自动阶段启动时先 `HAL_TIM_PWM_Stop()` 两通道（幂等：让 HAL 通道状态回到 READY，保证 `PWM_TIM4` 自检停止后 `HAL_TIM_PWM_Start()` 真正执行而不是返回 `HAL_ERROR`），再设 CCR3=CCR4=`MOTOR_RUN_DUTY_CCR`（1080，占空比 1080/3600 = 30%）并把 PB8/PB9 从 `PWM_TIM4` 自检收尾后的普通输出低恢复为 `AF_PP`（TIM4_CH3/CH4）；方向先设正转，随后 `HAL_TIM_PWM_Start()` 两通道（HAL 会置 TIM4 CEN），**最后**拉高 PA8 STBY；随后输出启动回读行并刷新 OLED 状态行。**KEY3 不再调用 `st_motor_start()`，不会重跑本自动时序。**
- 方向切换统一经 `st_motor_set_dir()`：先把四路方向脚全部拉低（停止/断开），再置位当前方向的高电平脚；两个通道同向（正转 AIN1=BIN1=高、AIN2=BIN2=低；反转相反）。
- 关闭顺序（`st_motor_off()`）：方向脚全低 → STBY 拉低 → CCR3/CCR4 清零 → `HAL_TIM_PWM_Stop()` CH3/CH4 → PB8/PB9 写低并恢复普通推挽输出（与 `PWM_TIM4` 自检收尾一致），状态置 `ST_MOTOR_OFF`。`st_motor_off()` 为幂等纯硬件关断，可在任意状态重复调用；自动阶段正常结束（`st_motor_off_report(0)`）与 KEY4 急停（`st_motor_off_report(1)`）都走它，之后输出 `MOTOR OFF ...` 回读并刷新 OLED 状态行。之后状态保持 `ST_MOTOR_OFF`，主循环继续轮询按键与 LED 指示，直到复位或 KEY3 进入手动车轮模式。
- **自动阶段的串口状态输出**：`st_motor_start()` 先输出一行启动回读 `MOTOR PWM pwm3=OK pwm4=OK CR1=0x0081 CCER=0x1100 CEN=1 CC3E=1 CC4E=1 CCR3=1080 CCR4=1080 STBY=1`（`pwm3`/`pwm4` 为 `HAL_TIM_PWM_Start()` 返回值；`CR1` 为 TIM4->CR1 原值，含 CEN 与 ARPE；`CCER` 为 TIM4->CCER 原值，含 CC3E/CC4E；`CCR3`/`CCR4` 为通道比较值；`STBY` 为 PA8 回读），再输出状态行 `MOTOR FWD`。此后每次状态切换输出一行：`MOTOR STOP`（正转后滑行）、`MOTOR REV`、`MOTOR STOP`（反转后滑行）；正常结束输出 `MOTOR OFF CR1=0x0080 CCER=0x0000 STBY=0`。串口是主要诊断通道：只要看到 `MOTOR PWM` 与 `MOTOR FWD`，就说明固件确实进入了自动电机阶段并已启动 TIM4 两通道。

#### B. KEY3 手动车轮模式（短按切轮：左轮 → 右轮 → 两轮 → 左轮…；长按换向：正转 ↔ 反转；持续转动）

- **轮子与引脚对应（对照 HTML 引脚表确认）**：**A 路 = 左轮**（PWMA = PB8 / TIM4_CH3，AIN1 = PB12，AIN2 = PB13）；**B 路 = 右轮**（PWMB = PB9 / TIM4_CH4，BIN1 = PB14，BIN2 = PB15）；HTML 中 ENC1 标注“左轮/A 路”、ENC2 标注“右轮/B 路”。
- **短按切轮（松手时生效）**：KEY3（PA4，宏 `ST_MOTOR_WHEEL_KEY=2`）短按＝按下并在 `ST_KEY_LONG_MS`（800ms）前松手 → 松手时 `st_motor_wheel_next()` → `st_motor_wheel_start(sel)`。每次短按在 **左轮 → 右轮 → 两轮 → 左轮…** 循环；被选中轮以 30% 占空比（CCR=1080）按当前手动方向（默认正转）**持续转动**，直到再按 KEY3 切换/换向或按 KEY4 急停；未选中轮 PWM 为 0（CCR=0）且方向脚全低。**每次切换先停掉上一组再启动新一组**：`HAL_TIM_PWM_Stop()` 两通道 → CCR3=CCR4=0 → 方向脚全低（`st_motor_coast()`）→ 恢复 PB8/PB9 为 `AF_PP`（自动阶段结束/急停后为普通输出低）→ 仅选中轮按当前方向置位（正转：AIN1/BIN1 高、AIN2/BIN2 低；反转：AIN2/BIN2 高、AIN1/BIN1 低）→ 选中轮 CCR=1080、未选中轮 CCR=0 → `HAL_TIM_PWM_Start()` 两通道（未选中通道 CCR=0，PWM 模式 1 输出恒低）→ 最后拉高 STBY；状态置对应手动状态。**短按在按下瞬间不动作**（仅开始计时），等待与长按区分；松手早于 800ms 才执行切轮。
- **长按换向（新要求；稳定按住 ≥800ms 触发一次）**：KEY3 稳定按住达到 `ST_KEY_LONG_MS=800ms` → `st_motor_wheel_dir_toggle()`：翻转手动方向 `st_wheel_reverse`（`0`=正转 ↔ `1`=反转）并**立即**按当前选择重启：当前为手动 `LEFT/RIGHT/BOTH` → 同组轮子以新方向重启（先停上一组再启动）；当前为 `OFF` 或自动阶段 → 先停当前输出，以新方向从左轮进入手动模式。长按触发后松手**不再**切换车轮；按住不放只换向一次（不重复）。**反转方向在之后短按切轮时保持**（如 LEFT 反转 → 短按 RIGHT 仍为反转 → 短按 BOTH 仍为反转 → 短按回 LEFT 仍为反转）；再长按一次切回正转。**`st_motor_off()`（自动阶段正常结束 / KEY4 急停）会把手动方向复位为正转**（`st_wheel_reverse=0`），因此急停后短按 KEY3 = 左轮正转，长按 KEY3 = 左轮反转。
- **方向与 PWM 状态表**：

| 手动状态（短按循环） | CCR3 / CCR4（PWMA / PWMB） | 正转方向 PB12/PB13/PB14/PB15（AIN1/AIN2/BIN1/BIN2） | 反转方向 PB12/PB13/PB14/PB15 | STBY | 驱动车轮 |
|---|---|---|---|---|---|
| `ST_MOTOR_WHEEL_LEFT`（左轮；OFF/急停/自动阶段后第 1 次短按，或 BOTH 后再短按） | 1080 / 0 | 1 / 0 / 0 / 0 | 0 / 1 / 0 / 0 | 高 | 仅左轮（A 路）30% 正转/反转 |
| `ST_MOTOR_WHEEL_RIGHT`（右轮；第 2 次短按） | 0 / 1080 | 0 / 0 / 1 / 0 | 0 / 0 / 0 / 1 | 高 | 仅右轮（B 路）30% 正转/反转 |
| `ST_MOTOR_WHEEL_BOTH`（两轮；第 3 次短按） | 1080 / 1080 | 1 / 0 / 1 / 0 | 0 / 1 / 0 / 1 | 高 | 两轮 30% 正转/反转 |

  三个手动状态无论正/反转，TIM4 均为 `PSC=0`、`ARR=3599`（20kHz）、`CR1=0x0081`（CEN=1、ARPE=1）、`CCER=0x1100`（两通道使能；未选中轮 CCR=0 故输出恒低）、`GPIOB->CRH` 低字节 `0xAA`（PB8/PB9 复用推挽）；`STBY=1`。换向只改变 PB12~PB15 方向脚，不改变 CCR/PWM 脚。`ST_MOTOR_OFF` 时 `CR1=0x0080`、`CCER=0x0000`、`CCR3=CCR4=0`、`STBY=0`、方向脚全低、`GPIOB->CRH` 低字节 `0x22`（PB8/PB9 普通推挽输出低）。
- **KEY3 与自动阶段/急停的关系**：自动阶段进行中（`FWD/STOP1/REV/STOP2` 任一）**短按** KEY3（松手时）→ 立即中止自动状态机并切入手动模式，从左轮按当前方向（默认正转）开始（状态直接变为 `ST_MOTOR_WHEEL_LEFT`，先停两通道再按左轮启动，不会继续自动时序残余）；自动阶段中**长按** KEY3 → 按住达 800ms 时中止自动阶段并进入手动左轮、方向翻转（默认变为反转）。自动阶段已结束（`OFF`）：短按→左轮正转；长按→左轮反转。手动模式中：短按→下一组（方向保持）；长按→同组换向。**KEY4 急停后**：短按 KEY3→左轮正转；长按 KEY3→左轮反转。KEY3 短按在松手时生效、长按在按住达阈值时生效，二者互斥。
- **KEY4 急停**：KEY4（PA5，宏 `ST_MOTOR_ESTOP_KEY=3`）按下沿 → `st_motor_estop()` → `st_motor_off()`：**立即**方向脚全低、STBY 拉低、CCR3/CCR4 清零、两通道 Stop、PB8/PB9 恢复普通输出低，同时复位手动方向为正转（`st_wheel_reverse=0`），随后才打印 `MOTOR OFF ESTOP CR1=0x0080 CCER=0x0000 STBY=0` 并刷新 OLED。自动阶段、任意手动状态、已 OFF 时都幂等执行；急停后状态 `ST_MOTOR_OFF`，不会自行再启动，直到再按 KEY3（短按从左轮正转开始、长按从左轮反转开始）或复位。
- **手动模式串口输出**：每次 KEY3 短按切轮/长按换向动作输出一行：正转 `MOTOR WHEEL LEFT` / `MOTOR WHEEL RIGHT` / `MOTOR WHEEL BOTH`；反转 `MOTOR WHEEL LEFT REV` / `MOTOR WHEEL RIGHT REV` / `MOTOR WHEEL BOTH REV`（仅这一行状态，不打印自动阶段的 `MOTOR PWM` 回读）；KEY4 输出 `MOTOR OFF ESTOP CR1=0x0080 CCER=0x0000 STBY=0`；翻页（KEY1/KEY2）不输出串口行。
- **OLED 固定状态行**：8 行屏末行固定显示当前状态（`st_motor_state_name()`）：自动阶段 `MOTOR FWD` / `MOTOR STOP` / `MOTOR REV`；手动 `MOTOR WHEEL LEFT` / `MOTOR WHEEL RIGHT` / `MOTOR WHEEL BOTH`（反转追加 ` REV`，最长 `MOTOR WHEEL RIGHT REV` 正好 21 字符不截断）；关闭/急停 `MOTOR OFF`。翻页时保留，每次状态切换/翻页整页重绘刷新；所在当前页不变。
- **可调宏**（均在 `Core/Src/main.c` 的 `USER CODE BEGIN PD` 顶部，改速度/时长只需改这一组；PSC=0、ARR=3599 仍由 CubeMX 的 TIM4 初始化固定，20kHz 不变）：
  `MOTOR_RUN_DUTY_CCR=1080`（占空比，自动阶段与 KEY3 手动选中轮共用，30%）、`MOTOR_RUN_FWD_MS=2000`、`MOTOR_RUN_STOP_MS=1000`、`MOTOR_RUN_REV_MS=2000`（仅为自动阶段时长/顺序；KEY3 手动车轮模式持续运行，靠再按 KEY3 或 KEY4 停止，无时长宏）、`ST_KEY_LONG_MS=800`（KEY3 长按阈值 ms：稳定按住达到该时长触发换向；短按须在此前松手）。
- **正转/反转方向定义**：正转以 AIN1=BIN1=高、AIN2=BIN2=低（与 `MOTOR_GPIO` 自检图案 1 相同），反转以 AIN2=BIN2=高、AIN1=BIN1=低；两通道采用同一方向。实际车轮转向还取决于 TB6612 与电机接线；若某一侧车轮转向相反，对调该侧电机线或修改 `st_motor_wheel_start()` 中对应方向的置位脚/取反该路逻辑（方向脚电平已实测，车轮实际转向未验证）。
- 主循环（`USER CODE BEGIN 3`）为 `st_motor_task(); st_key_task(); st_led_task();` 的轮询结构；`st_key_task()` 用 20ms 稳定消抖扫描 KEY1~KEY4（KEY1 上一页、KEY2 下一页；KEY3 短按在松手时切轮、长按在按住 ≥`ST_KEY_LONG_MS` 时换向；KEY4 急停）；`st_motor_task()` 只推进自动阶段（FWD→STOP1→REV→STOP2→OFF），对三个手动车轮状态直接返回（不自动结束）；原主循环里的 `HAL_Delay(100)/HAL_Delay(900)/HAL_Delay(1000)` 改为 `st_led_task()` 中用 `HAL_GetTick()` 计时，LED 现象保持不变（全过：LED2 灭、LED1 亮 100ms/灭 900ms 心跳；有失败：LED1 灭、LED2 常亮）。

### 安全设计
- 上电初始状态：LED1/LED2 高（灭）；MOTOR_AIN1/2、BIN1/2 = 低；MOTOR_STBY = 低；TIM4 占空比 0。
- `MOTOR_GPIO`：STBY 保持低时翻转方向脚；仅在方向脚全低（TB6612 停止态）时短暂拉高 STBY。
- `PWM_TIM4`：全程 STBY=低；结束后 CCR 清零、停止 PWM，并把 PB8/PB9 切回普通推挽输出低电平。
- 自检阶段（15 项及 OLED 汇总显示）不使用电机驱动输出：除 `MOTOR_GPIO` 中方向脚全低时的短暂回读外，STBY 始终为低；**只有**汇总完成后的 `st_motor_start()`（自动阶段）与之后 KEY3 的 `st_motor_wheel_start()`（手动车轮模式）会在方向/占空比已就绪后拉高 STBY。
- 自动阶段只在 `ST_MOTOR_FWD/REV` 两轮转动；两个"停"状态方向脚全低（滑行）；`ST_MOTOR_STOP2` 结束后 `st_motor_off()` 关闭 PWM（CCR=0、两通道 Stop）、STBY 拉低、PB8/PB9 恢复普通输出低电平。手动模式（KEY3）只在选中轮施加 30% 正转或反转（KEY3 长按切换方向）：未选中轮 CCR=0 且方向脚全低；两轮同时转动仅出现在自动 FWD/REV 与手动 `WHEEL_BOTH`。
- **急停（KEY4）**：`st_motor_estop()` 第一句即调用 `st_motor_off()`，方向脚全低、STBY 拉低、CCR 清零、停两通道、PB8/PB9 恢复普通输出低，全部在串口打印/OLED 重绘之前完成；同时手动方向复位为正转（`st_wheel_reverse=0`）。自动阶段/手动状态/已 OFF 时重复执行同样安全。急停后状态停在 `ST_MOTOR_OFF`，不会自行再启动；只有再按 KEY3（短按：从左轮正转开始；长按：从左轮反转开始）或复位才会重新驱动电机。KEY3 动作每次按下只触发一次：短按在松手时切下一组轮子、长按在按住达 `ST_KEY_LONG_MS`（800ms）时换向且之后松手不再切轮；短按切轮/长按换向都先停两通道并清 CCR/方向脚，再设新方向/CCR 并启动 PWM，最后拉高 STBY。
- 自检结束后主循环只做非阻塞的按键扫描（KEY1/KEY2 翻页、KEY3 短按切轮/长按换向、KEY4 急停）、LED 指示与自动状态机推进（`ST_MOTOR_OFF` 与三个手动状态直接返回）；翻页不影响 STBY/PWM 状态；KEY3 是唯一会再次拉高 STBY（进入手动模式）的按键，KEY4 是唯一会随时强制拉低 STBY 的按键。
- 初始化失败（如 HSE 起振失败到 100ms 超时）：`Error_Handler()` 关闭中断并点亮 LED1（PC13 低）常亮，此时串口可能不可用。

---

## 3. 串口输出格式

- 接口：USART1，PA9=TX，PA10=RX，**115200 8N1**，无流控。
- 接线：PA9 接蓝牙模块 RXD（或 USB-TTL 的 RXD），PA10 接蓝牙模块 TXD，共地。
- 输出示例（数值随硬件状态变化）：

```text
=== STM32F103C8T6 SELFTEST (HAL / CubeMX Makefile) ===
SELFTEST BEGIN USART1 115200 8N1
SELFTEST CLOCK PASS HSE=READY SYSCLK_SRC=PLL SYSCLK=72000000 HCLK=72000000 PCLK1=36000000 PCLK2=72000000 ADCCLK=12000000
SELFTEST LED1 PASS INIT=HIGH_OFF DRIVE_LOW=READ_LOW DRIVE_HIGH=READ_HIGH
SELFTEST LED2 PASS INIT=HIGH_OFF DRIVE_LOW=READ_LOW DRIVE_HIGH=READ_HIGH
SELFTEST MOTOR_GPIO PASS AIN1/AIN2/BIN1/BIN2=TOGGLE_OK STBY=HIGH_LOW_OK
SELFTEST ADC PASS CAL=OK N=8 RAW_AVG=2470 RAW_MIN=2469 RAW_MAX=2472 PIN_MV=1990 VBAT_MV=8557
USART1 TX MARKER 0123456789
SELFTEST USART1 PASS BAUD=115200 BRR=625 CTRL=UE_TE_RE TX=OK TC=SET TX_IDLE=HIGH
SELFTEST I2C1_OLED PASS ADDR=0x3C ACK=YES SPEED=400000
SELFTEST I2C2_MPU6050 PASS ADDR=0x68 ACK=YES SPEED=400000
SELFTEST I2C2_TRACK PASS ADDR_4C=ACK ADDR_12=NAK
SELFTEST PWM_TIM4 PASS PSC=0 ARR=3599 PWM_HZ=20000 CCR3=1800 CCR4=1800 PB8=TOGGLE PB9=TOGGLE CNT_DELTA=50
SELFTEST TIM1_5MS PASS PSC=71 ARR=4999 TICKS=10 ELAPSED_MS=50
SELFTEST EXTI5 PASS CFG=RISING_PULLDOWN TRIG=SWIER EVENTS=1
SELFTEST KEY_IDLE PASS KEY1=HIGH KEY2=HIGH KEY3=HIGH KEY4=HIGH
SELFTEST KEY_PRESS WAIT press any of KEY1..KEY4 within 8000 ms
SELFTEST KEY_PRESS PASS KEY=KEY2 RELEASED=YES
SELFTEST ENCODER WAIT rotate ENC1 and ENC2 wheels within 10000 ms
SELFTEST ENCODER PASS TIM2_ENC1=COUNT_OK TIM3_ENC2=COUNT_OK CNT2_START=0 CNT2_END=124 CNT3_START=0 CNT3_END=65458
SELFTEST SUMMARY PASS=15 FAIL=0 RESULT=PASS
MOTOR PWM pwm3=OK pwm4=OK CR1=0x0081 CCER=0x1100 CEN=1 CC3E=1 CC4E=1 CCR3=1080 CCR4=1080 STBY=1
MOTOR FWD
MOTOR STOP
MOTOR REV
MOTOR STOP
MOTOR OFF CR1=0x0080 CCER=0x0000 STBY=0

（以下为自检结束进入主循环后，KEY3 短按切轮 / 长按换向 / KEY4 急停的串口行示例，可随时操作）
MOTOR WHEEL LEFT
MOTOR WHEEL RIGHT
MOTOR WHEEL BOTH
MOTOR WHEEL LEFT
MOTOR WHEEL LEFT REV
MOTOR WHEEL RIGHT REV
MOTOR WHEEL BOTH REV
MOTOR OFF ESTOP CR1=0x0080 CCER=0x0000 STBY=0
MOTOR WHEEL LEFT
```

> 上表为一次全部通过场景的完整串口输出（实际运行中各项数值随硬件状态变化，交互项超时则对应项 FAIL）。
>
> 手动段示例对应操作：短按 KEY3 ×4（左轮正转→右轮正转→两轮正转→左轮正转）→ 长按 KEY3 ≥800ms（左轮换向为反转，输出 `MOTOR WHEEL LEFT REV`）→ 短按 ×2（右轮反转→两轮反转，方向保持）→ KEY4 急停（方向复位正转）→ 短按 KEY3（左轮正转）。
>
> **电机阶段新增的串口行（`MOTOR ` 前缀）：**
> - `MOTOR PWM pwm3=OK pwm4=OK CR1=0x0081 CCER=0x1100 CEN=1 CC3E=1 CC4E=1 CCR3=1080 CCR4=1080 STBY=1`：自动阶段启动时打印一次（KEY3 不再重跑自动阶段，也不再打印此行）。`pwm3/pwm4` 是两次 `HAL_TIM_PWM_Start()` 的返回值（`OK`/`ERR`）；`CR1` 为 TIM4->CR1（`0x0081` = CEN=1 + ARPE=1）；`CCER=0x1100` = CC3E|CC4E；`CCR3/CCR4=1080`（30%）；`STBY=1` 为 PA8 回读高。若 PWM 无输出，先看这行的 `pwm3/pwm4`、`CEN`、`CC3E`、`CC4E`、`CCR3`、`STBY` 哪项不符。
> - `MOTOR FWD`：进入正转（PB12~15=1/0/1/0，STBY=1，PWM 输出中）。
> - `MOTOR STOP`：进入滑行停（方向脚全 0，STBY 与 PWM 仍保持；正转后、反转后各输出一次）。
> - `MOTOR REV`：进入反转（PB12~15=0/1/0/1，STBY=1，PWM 输出中）。
> - `MOTOR OFF CR1=0x0080 CCER=0x0000 STBY=0`：正常结束，关 PWM、STBY 拉低、PB8/PB9 恢复普通输出低。
> - `MOTOR OFF ESTOP CR1=0x0080 CCER=0x0000 STBY=0`：KEY4 急停触发（`st_motor_off()` 先执行，再输出此行）；自动阶段、手动车轮模式、已 OFF 时按 KEY4 都会输出。
> - `MOTOR WHEEL LEFT` / `MOTOR WHEEL RIGHT` / `MOTOR WHEEL BOTH`（正转）：KEY3 每次短按切轮（松手时）或长按换向（由反转切回正转）输出一行。`LEFT`＝仅左轮（A 路 PWMA/PB8/CH3，CCR3=1080、CCR4=0，PB12=1 其余方向脚 0）30% 正转并持续；`RIGHT`＝仅右轮（B 路 PWMB/PB9/CH4，CCR3=0、CCR4=1080，PB14=1 其余方向脚 0）；`BOTH`＝两轮（CCR3=CCR4=1080，PB12=1、PB14=1）；三者 STBY 均为高、正转方向（AIN1/BIN1 高、AIN2/BIN2 低）。自动阶段中短按 KEY3 输出 `MOTOR WHEEL LEFT`（先中止自动时序）；KEY4 急停后短按 KEY3 也输出 `MOTOR WHEEL LEFT`（方向已复位正转）。
> - `MOTOR WHEEL LEFT REV` / `MOTOR WHEEL RIGHT REV` / `MOTOR WHEEL BOTH REV`（反转）：KEY3 长按 ≥`ST_KEY_LONG_MS`（800ms）换向输出一行，或反转模式下短按切轮输出对应组。CCR/PWM 与正转完全相同（`REV` 只改方向脚）：`LEFT REV`＝PB13=1、其余方向脚 0，CCR3=1080/CCR4=0；`RIGHT REV`＝PB15=1、其余 0，CCR3=0/CCR4=1080；`BOTH REV`＝PB13=1、PB15=1、PB12=PB14=0，CCR3=CCR4=1080；STBY 均为高。反转方向在短按切轮时保持，直到再次长按切回正转或 KEY4/自动关闭复位为正转。
> - 翻页（KEY1/KEY2）不输出串口行；KEY3 不再输出 `MOTOR PWM ...` / `MOTOR FWD`（自动阶段行只在自检结束时出现一次）；KEY3 短按在**松手时**输出一行，长按在按住达 800ms 时输出一行、之后松手不再输出/切轮。
>
> **典型排查：** 若串口只到 `SELFTEST SUMMARY ...` / `OLED I2C ERR 0` 就停止、随后很久都没有 `MOTOR PWM ...`，说明固件卡在 `st_page_show()` 或其之前（或板上不是本次构建）；若 `MOTOR PWM` 行打印了但 `pwm3/pwm4=ERR` 或 `CEN=0`/`CC3E=0`/`CC4E=0`，说明 `HAL_TIM_PWM_Start()` 失败（看返回值）；若这一行全部正常而示波器无波形，则检查 PB8/PB9 接线、驱动芯片供电/STBY 以及测量时间是否落在 `MOTOR FWD`/`MOTOR REV` 期间。

### 3.1 OLED 显示（SSD1306 128×64，I2C1）

驱动位于 `Core/Src/oled.c` + `Core/Inc/oled.h`，只做文本行显示；`main.c` 只在 `USER CODE` 区间内调用。串口原有各行保持不变，仅额外增加 `OLED INIT OK|FAIL` 与 `OLED I2C ERR <n>` 两行诊断；OLED 只是并行增加显示，不影响任何判据。本次为分页显示在 `oled.c/.h` 增加整页重绘接口 `OLED_ShowLines()`（原有 `OLED_PrintLine()` 逐行追加/滚动语义不变）。

- 接口：I2C1（PB6=SCL，PB7=SDA），默认 400kHz，7 位地址 `0x3C`（8 位写地址 `0x78`）；使用 `HAL_I2C_Mem_Write`，**控制字节放在 `MemAddress`**（`0x00` 命令流 / `0x40` 数据流），`pData` 只放命令或 GDDRAM 数据本身，不能再带控制字节（SSD1306 没有寄存器地址；HAL 会先发 `MemAddress` 再发 `pData`，重复放控制字节会使整页数据被当成命令）。
- 分辨率/地址/超时/字符尺寸等均为 `Core/Inc/oled.h` 中的宏：`OLED_I2C_ADDR=0x78`、`OLED_WIDTH=128`、`OLED_HEIGHT=64`、`OLED_PAGES=8`、`OLED_CHAR_W=6`、`OLED_FONT_H=8`、`OLED_COLS=21`、`OLED_I2C_TIMEOUT=100`(ms)。另有两个编译期开关：`OLED_I2C_USE_100K`（默认 `0`=400kHz，置 `1` 把 I2C1/OLED 降为 100kHz，I2C2 不变，`i2c.c` 的 `MX_I2C1_Init()` 通过 `OLED_I2C_CLOCK_HZ` 读取）、`OLED_I2C_ERR_MAX`（`oled.c` 内，连续失败 8 次后停用 OLED）。
- 初始化顺序（`OLED_Init`）：先 `HAL_Delay(100)` → 关显示 `0xAE` 并配置（`0xD5 0x80`、`0xA8 0x3F`、`0xD3 0x00`、`0x40`、`0x8D 0x14` 电荷泵、`0x20 0x02` 页寻址、`0xA1`、`0xC8`、`0xDA 0x12`、`0x81 0xCF`、`0xD9 0xF1`、`0xDB 0x40`、`0xA4`、`0xA6`）→ 此时显示仍关，按页发 `0xB0|页`、`0x00`、`0x10` 后写 128 字节全 0，清完 8 页 GDDRAM → 最后才单发 `0xAF` 开显示。寻址采用页寻址模式：每页写数据前设置页地址与列地址（`0x00`/`0x10`），每页正好 128 字节。
- 字体：6×8（5×7 字形 + 1 列间隔），每行最多 21 字符；只覆盖 ASCII `0x20..0x5F`（64 个字形 × 5 字节 = 320 B Flash）；小写自动转大写，超出范围的字符显示 `@`。
- 屏幕布局（8 行 × 21 字符）：
  1. 首行标题：`STM32F103 SELFTEST`
  2. 每完成一项追加一行：`<项名> PASS` 或 `<项名> FAIL`（项名与串口一致，最长 `I2C2_MPU6050 PASS` = 17 字符，不截断）
  3. 交互项等待提示（两行）：
     - 按键：`KEY_PRESS WAIT` + `PRESS KEY1-4 8S`
     - 编码器：`ENCODER WAIT` + `ROTATE ENC1+ENC2`
  4. 结束汇总（3 行）：`PASS=<n>`、`FAIL=<m>`、`RESULT=PASS|FAIL`（与串口 `SUMMARY` 含义一致）
- 滚动（仅自检阶段，电机阶段开始前）：内容超过 8 行后，每次追加先向上滚动一行（整屏内容上移一行），新行显示在最底行。自检共输出 23 行（1 标题 + 15 结果 + 4 等待提示 + 3 汇总），在汇总 3 行显示完、电机阶段尚未开始的瞬间，屏幕保留最后 8 行：`PRESS KEY1-4 8S`、`KEY_PRESS PASS`、`ENCODER WAIT`、`ROTATE ENC1+ENC2`、`ENCODER PASS`、`PASS=15`、`FAIL=0`、`RESULT=PASS`（示例值）；随后立刻被分页显示第 1 页整页替换（见 3.1.1）。
- 刷新策略：自检阶段用脏页位图按需刷新（不整屏刷新）——显存 8 页 × 128 字节，1 行文本 = 1 页；追加一行通常只发送 1 页（128 数据字节 + 页地址命令，400kHz 下约 3 ms 量级，理论估算未实测）；初始化清屏、`OLED_Clear()` 和滚动时发送 8 页。进入分页显示后每次翻页调用 `OLED_ShowLines()` 整页重绘：重画 8 行（不足补空行）并把 8 页全部发送（约 24ms 量级理论估算，未实测；沿用同一 `oled_send_page`/超时/错误计数/连续失败停用机制）。
- 故障隔离与诊断：所有 I2C 调用带 100ms 超时；`OLED_Init()` 无应答/任一初始化步骤失败时返回 `HAL_ERROR` 并把句柄置空，之后所有显示调用（含 `OLED_ShowLines()`）立即返回、不再发起 I2C；运行中途某页写失败时保留脏页标记，下次调用重发该页，失败次数由 `OLED_GetI2CErrorCount()` 累计（`g_i2c_err`），连续失败 8 次后停用 OLED 以免反复等超时。因此 OLED 未接、无应答或总线卡死都不会阻塞自检、电机状态机或按键扫描（单次 I2C 传输以超时为上界）。串口额外输出诊断行：`OLED INIT OK` 或 `OLED INIT FAIL`（开始时）、`OLED I2C ERR <n>`（结束时，自初始化起的写失败次数，0 表示无传输错误）。
- 自检 `I2C1_OLED` 项的探测（`HAL_I2C_IsDeviceReady`，7 位 0x3C）保持不变；OLED 显示不参与该项 PASS/FAIL 判据。

显示序列示例（`PASS=15` 场景，屏幕按时间顺序依次显示以下各行，超过 8 行后向上滚动）：

```text
STM32F103 SELFTEST
CLOCK PASS
LED1 PASS
LED2 PASS
MOTOR_GPIO PASS
ADC PASS
USART1 PASS
I2C1_OLED PASS
I2C2_MPU6050 PASS
I2C2_TRACK PASS
PWM_TIM4 PASS
TIM1_5MS PASS
EXTI5 PASS
KEY_IDLE PASS
KEY_PRESS WAIT
PRESS KEY1-4 8S
KEY_PRESS PASS
ENCODER WAIT
ROTATE ENC1+ENC2
ENCODER PASS
PASS=15
FAIL=0
RESULT=PASS
```

#### 3.1.1 分页显示、按键与固定电机状态行（电机运行阶段开始直到复位）

- **记录哪些行**：每次 `st_oled_line()` 向 OLED 输出一行时，同时把该行（≤21 字符，不含换行）按顺序复制到静态缓冲 `st_log[ST_LOG_MAX][OLED_COLS+1]`（`ST_LOG_MAX=24`，实际写入 23 行）。因此分页内容是自检期间 OLED 出现过的完整行序列：**标题 1 行 + 15 项结果行 + 4 行交互等待提示 + 汇总 3 行 = 23 行**。串口输出不受影响；`st_log` 约 528 字节静态 RAM，无动态分配。
- **切换时机**：`st_run_all()` 末尾（OLED 汇总 3 行与串口 `OLED I2C ERR` 之后）调用 `st_page_show(0)` 整页重绘第 1 页，随后 `st_motor_start()` 启动自动电机阶段（之后 KEY3 可随时切入手动车轮模式）。**从这一刻起直到复位**，OLED 不再逐行追加/滚动，只由翻页/状态刷新整页重绘；默认显示第 1 页。
- **分页布局**（8 行屏：第 1~7 行显示分页记录，第 8 行固定显示当前电机状态；23 行记录按每页 7 行分 **4 页**；示例为全 PASS；表中第 8 行为进入电机阶段后的典型值）：

| 页 | 第 1~7 行（记录） | 第 8 行（固定状态行） |
|---|---|---|
| 第 1 页（默认） | `STM32F103 SELFTEST`、`CLOCK PASS`、`LED1 PASS`、`LED2 PASS`、`MOTOR_GPIO PASS`、`ADC PASS`、`USART1 PASS` | `MOTOR OFF`（进入电机阶段前）→ `MOTOR FWD`（启动后立即刷新） |
| 第 2 页 | `I2C1_OLED PASS`、`I2C2_MPU6050 PASS`、`I2C2_TRACK PASS`、`PWM_TIM4 PASS`、`TIM1_5MS PASS`、`EXTI5 PASS`、`KEY_IDLE PASS` | 随当前状态：`MOTOR FWD` / `MOTOR STOP` / `MOTOR REV` / `MOTOR OFF` |
| 第 3 页 | `KEY_PRESS WAIT`、`PRESS KEY1-4 8S`、`KEY_PRESS PASS`、`ENCODER WAIT`、`ROTATE ENC1+ENC2`、`ENCODER PASS`、`PASS=15` | 同上 |
| 第 4 页（第 3~7 行空） | `FAIL=0`、`RESULT=PASS` | 同上 |

  某自检项 FAIL 时，对应行显示 `<项名> FAIL`，汇总行为相应的 `PASS=<n>` / `FAIL=<m>` / `RESULT=FAIL`；分页只负责显示记录，不重新判分。页数由 `st_page_count()` 按记录行数计算（当前 23 行 ÷ 每页 7 行 = 4 页，若记录行数变化则自动增减）。
- **固定电机状态行**：`st_page_show(page)` 取完记录后令 `lines[ST_PAGE_ROWS] = st_motor_state_name()`（`ST_PAGE_ROWS = OLED_PAGES - 1 = 7`），屏幕第 8 行固定显示当前状态：自动阶段 `MOTOR OFF` / `MOTOR FWD` / `MOTOR STOP`（两个停状态）/ `MOTOR REV`；手动车轮模式正转 `MOTOR WHEEL LEFT` / `MOTOR WHEEL RIGHT` / `MOTOR WHEEL BOTH`，反转 `MOTOR WHEEL LEFT REV` / `MOTOR WHEEL RIGHT REV` / `MOTOR WHEEL BOTH REV`（最长 21 字符 `MOTOR WHEEL RIGHT REV` 正好占满 21 列，不截断）；关闭/急停 `MOTOR OFF`。翻页时随整页重绘保留；自动阶段每次状态切换后由 `st_motor_enter()` / `st_motor_off_report()` 立即重绘当前页刷新该行，手动切轮/换向由 `st_motor_wheel_start()` 末尾刷新，急停由 `st_motor_off_report(1)` 刷新；该行不随页码变化。
- **按键映射（4 键统一由 `st_key_task()` 扫描）**：
  - **KEY1（PA2）= 上一页**（`ST_PAGE_PREV_KEY=0`），**KEY2（PA3）= 下一页**（`ST_PAGE_NEXT_KEY=1`）。
  - **KEY3（PA4）= 短按切换车轮/进入手动模式（松手时生效），长按换向**（`ST_MOTOR_WHEEL_KEY=2`：短按 → `st_motor_wheel_next()` → `st_motor_wheel_start()`，左轮→右轮→两轮循环；长按 ≥`ST_KEY_LONG_MS`（800ms）→ `st_motor_wheel_dir_toggle()`，正转↔反转并重启当前选择）；**KEY4（PA5）= 急停**（`ST_MOTOR_ESTOP_KEY=3` → `st_motor_estop()` → `st_motor_off()`，方向复位正转）。KEY3/KEY4 不翻页。四个下标均为 `st_key_down()` 的 0..3 下标（0=KEY1..3=KEY4）。
  - **循环**：共 4 页；第 1 页按 KEY1 → 第 4 页；第 4 页按 KEY2 → 第 1 页；其余相邻翻页。
- **消抖与触发时机**：`st_key_task()` 在主循环中轮询 KEY1~KEY4（低电平有效）。每个键记录原始采样、稳定态和原始电平变化时刻；原始电平连续稳定 `ST_DEBOUNCE_MS`（20ms）才更新稳定态。KEY1/KEY2/KEY4 在稳定按下（高→低）瞬间触发一次（翻页/急停）；**KEY3 在稳定按下时不动作**：若在稳定按住达到 `ST_KEY_LONG_MS`（800ms）前松手（稳定为高），松手时触发一次短按切轮；若持续按住到 800ms，触发一次长按换向（`st_k3_long_done=1`），之后松手不再切轮；按住不放不会重复换向/切轮。KEY3 短按或长按均只触发一次动作。机械抖动/毛刺不会触发。
- **生效范围**：四键动作只在自检结束、进入主循环（自动电机阶段开始）后生效；自动阶段期间、手动车轮模式期间、关闭后均可用，直到复位。自检阶段的 KEY1~KEY4 仍只用于 `KEY_PRESS` 交互项，互不干扰（自检约 19s 未结束前按 KEY3/KEY4 不会触发车轮/急停）。
- **重绘与响应**：每次翻页或电机状态变化调用 `st_page_show(page)`：前 7 行取记录（记录不足处用空串）、第 8 行取当前电机状态，组成 8 个行指针 → `OLED_ShowLines(lines, 8)` 写满显存 8 页并整屏发送。翻页在按键动作时同步完成（KEY1/KEY2 按下沿；KEY3 短按松手或长按达阈值；8 页 I2C 发送；OLED 未接/失败时立即返回）；KEY1/KEY2 翻页不改变电机状态（状态机在主循环下一轮继续按 `HAL_GetTick()` 推进）。
- **与电机阶段的独立性**：翻页与电机状态机均由主循环轮询；KEY1/KEY2 翻页不会使 STBY/PWM 变化，电机启停/切换也不会重置当前页（只刷新第 8 行状态）；KEY3/KEY4 只影响电机，不改变当前页。
- **实机验证补充（2026-12-19，task-10 构建）**：用 ST-Link + GDB 在真实板上对 PA2~PA5 模拟按下（调试口把对应脚临时配成推挽输出低 + 复位该键消抖变量，非实物按键），观察到：手动左轮时按 KEY2 → `st_page_show(page=1)`（`state=5` 仍为 `WHEEL_LEFT`，TIM4 `CCR3=1080/CCR4=0`、STBY=1、方向 1/0/0/0 不变，`g_i2c_err=0`）；按 KEY1 → `st_page_show(page=0)`（电机状态不变）；KEY3 切换/KEY4 急停见第 7 节。整页重绘 I2C 写全部成功（`g_dirty=0x00`）。**注意：以上验证针对 task-10（短按切轮、无长按换向）构建；本次"长按换向"改动（短按改为松手生效、新增长按换向/REV 状态名）已编译通过但未能上板复测（ST-Link 打不开，见第 7 节），需烧录后实测。**

### LED 状态指示（自检结束后）
| 状态 | LED1 (PC13) | LED2 (PA12) | 含义 |
|---|---|---|---|
| 全部通过 | 1Hz 心跳（亮 100ms / 灭 900ms） | 灭 | `RESULT=PASS` |
| 存在失败项 | 灭 | 常亮 | `RESULT=FAIL`，看串口哪项 FAIL |
| 初始化失败 | 常亮 | — | `Error_Handler()`（如 HSE 起振失败） |

---

## 4. 构建

环境（本机已确认）：
- `D:\ST\STM32CubeCLT_1.22.0\GNU-tools-for-STM32\bin\arm-none-eabi-gcc.exe`（14.3.1）
- `D:\ST\STM32CubeCLT_1.22.0\Make\bin\make.exe`
- 两者所在目录已在本机 `PATH` 中。

```powershell
cd D:\Code\电赛24H\selftest
make              # 生成 build/selftest.elf / .hex / .bin / .map
make clean        # 清除 build/
```

若工具链不在 PATH，可用 CubeMX Makefile 支持的变量：
```powershell
make GCC_PATH=D:/ST/STM32CubeCLT_1.22.0/GNU-tools-for-STM32/bin
```

### 实测构建结果（2026-12-19，clean build；KEY3 增加长按 ≥800ms 换向/反转状态后）

```text
arm-none-eabi-size build/selftest.elf
   text    data     bss     dec     hex filename
  24200      12    3820   28032    6d80 build/selftest.elf
```

| 产物 | 大小 |
|---|---|
| `build/selftest.elf` | 425,144 字节 |
| `build/selftest.bin` | 24,212 字节 |
| `build/selftest.hex` | 68,196 字节 |
| `build/selftest.map` | 233,078 字节 |

- 编译：`make -s -C selftest clean` 后 `make -s -C selftest -j4`，`-Wall` 下 0 error / 0 warning；另用 `-Wall -Wextra -Wshadow` 单独编译 `main.c`、`oled.c` 亦 0 warning（`-Wextra` 仅作额外检查，未写入 Makefile）。
- 版本对比（同一工具链、`-Og`；旧镜像为 2026-12-19 从板上 dump 出的 2026-12-17 镜像，见第 7 节；task-8 为 `MOTOR` 状态输出/回读 + KEY3 重跑电机 + KEY4 急停 + OLED 固定状态行；task-10 为 KEY3 改手动切换车轮 左/右/两轮；当前为本次在 task-10 基础上增加 KEY3 长按换向后的 clean build）：

| 指标 | 旧镜像（2026-12-17 板上，dump） | task-8 | task-10 | 当前（长按换向） |
|---|---|---|---|---|
| text（Flash） | — | 23,528 B | 23,924 B | 24,200 B |
| data | — | 12 B | 12 B | 12 B |
| bss（RAM 静态） | — | 3,804 B | 3,812 B | 3,820 B |
| dec（text+data+bss） | — | 27,352 B | 27,748 B | 28,032 B |
| Flash 镜像（bin/非 0xFF 内容） | 21,848 B | 23,540 B | 23,936 B | 24,212 B |
| `build/selftest.elf` | —（板上当时为旧 `build/debug/selftest.elf`） | 423,020 B | 424,440 B | 425,144 B |
| `build/selftest.hex` | — | 66,293 B | 67,410 B | 68,196 B |
| `build/selftest.map` | — | 232,564 B | 232,725 B | 233,078 B |

  相对 task-10：Flash +276 B 为 KEY3 短按（松手生效）/长按（按住 ≥`ST_KEY_LONG_MS` 800ms 换向）判定、`st_motor_wheel_dir_toggle()`、反转方向脚与 `REV` 状态名等；RAM +8 B 为 `st_wheel_reverse`、`st_k3_long_done`、`st_k3_press_tick`。
  相对旧镜像（2026-12-17 无电机阶段/无分页）：Flash +2,364 B（含电机状态机、`OLED_ShowLines()` 整页重绘、分页/按键记录、`MOTOR` 状态输出、KEY3 手动车轮模式与长按换向等全部新功能）。
- 已检查 `.isr_vector`：初始 SP=0x20005000；`TIM1_UP_IRQHandler`、`USART1_IRQHandler`、`EXTI9_5_IRQHandler` 均位于正确向量槽。
- 资源：text+data = 24,212 B（Flash 总量 64KB，约 36.9%），data+bss = 3,832 B（RAM 20KB，约 18.7%），无 `malloc`/浮点软库/`printf` 依赖。
- VS Code 扩展构建（`make -f STM32Make.make -j4`，`-Og -g -gdwarf -ggdb`）同样可从当前源码生成 `build/debug/selftest.elf`（`-Wall` 0 warning）；两种构建代码等价，任选其中最新生成物烧录即可（注意 `make clean` 会清除整个 `build/`，包括 `build/debug/`）。

### 主机侧验证（无硬件）

OLED 新增代码在不接硬件的前提下做了两项主机验证，均可重复执行：

1. **字库自查**（`tools/font_preview.ps1`，PowerShell）：解析 `Core/Src/oled.c` 的 `g_font`，把字形按列优先（bit0=顶部像素）渲染成 `#`/`.` 字符画；输出主字符集（`0-9 A-Z`、空格、`:` `/` `-` `.` `=` `%`）与补充标点（`[ \ ] ^ _ @ ?`）的字符画并做结构断言（64 行 × 5 字节、bit7 为 0、空格全零、关键标点字节）。结果为 `OK: 64 字形结构检查通过（5x7 + 1 列间隔）`，逐字目视核对无错字形。
   ```powershell
   cd D:\Code\电赛24H\selftest
   pwsh -NoProfile -File tools\font_preview.ps1
   ```
2. **驱动行为测试**（`tools/oled_host_test.c` + `tools/mock/stm32f1xx_hal.h`，主机 gcc + 桩 `HAL_I2C_Mem_Write`）：桩按真实线序把 `MemAddress` 当控制字节、`pData` 当命令/数据；用 8×128 屏幕模型与事务记录，验证上电延时≥100ms、配置(显示关)→8 页清零→最后 `0xAF` 的顺序、控制字节只走 `MemAddress`、每页命令+128 字节数据、每行只发 1 页、第 9 行滚动重发 8 页、小写转大写/越界字符→`@`、21 字符截断、`NULL`/空串、`OLED_Clear`、OLED 无应答后不再发起 I2C、单页失败后下次重发、连续失败计数/停用/重新初始化恢复、地址/超时参数；**本次新增 M 组 29 项 `OLED_ShowLines()` 整页重绘检查**：8 行整页渲染、8 页按 0..7 顺序全发、只有 2 行时其余 6 行清空且仍重发 8 页、NULL 行/`lines=NULL` 安全清屏、`count>8` 截断、大小写转换、21 字符截断与尾部留白；共 **104 项检查全部通过**（`RESULT: 104 checks, 0 failures`）。
   ```powershell
   cd D:\Code\电赛24H\selftest
   gcc -std=c99 -Wall -Wextra -Werror -Itools/mock -ICore/Inc tools/oled_host_test.c Core/Src/oled.c -o build/oled_host_test.exe
   .\build\oled_host_test.exe
   ```

---

## 5. 烧录与运行

SWD 接线：PA13(SWDIO)、PA14(SWCLK)、GND（核心板独立供电时勿接 3.3V）；BOOT0=0。

```powershell
cd D:\Code\电赛24H\selftest
# 方式 A：STM32CubeProgrammer CLI（本机已在 PATH）
STM32_Programmer_CLI.exe -c port=SWD -w build/selftest.hex -v -rst

# 方式 B：bin 需指定地址 0x08000000
STM32_Programmer_CLI.exe -c port=SWD -w build/selftest.bin 0x08000000 -v -rst
```

运行步骤：
1. 先打开串口工具（115200 8N1）并确认接线正确。
2. 复位/上电，固件自动跑一次完整自检并打印结果（确认烧录的是本次最新 `build/selftest.elf`/`build/debug/selftest.elf`，而不是旧镜像；新固件在自检末尾一定会打印 `MOTOR PWM ...` / `MOTOR FWD`）。
3. 看到 `SELFTEST KEY_PRESS WAIT ...` 后 **8s 内按下任意 KEY1~KEY4 并松开**。
4. 看到 `SELFTEST ENCODER WAIT ...` 后 **10s 内用手转动两路轮子**（此时 STBY 仍为低，电机不会自转，请手转轮子让编码器计数）。
5. 观察 `SUMMARY` 与 LED：PASS → LED1 1Hz 心跳；FAIL → LED2 常亮；自检期间 OLED 逐行/滚动显示每项结果与 `PASS=<n>` / `FAIL=<m>` / `RESULT=PASS|FAIL`。
6. **自动电机阶段**：自检汇总显示完成后，OLED 立即整页切换为分页第 1 页（末行固定显示 `MOTOR OFF`/`MOTOR FWD` 等状态），串口先输出 `MOTOR PWM pwm3=OK pwm4=OK CR1=0x0081 CCER=0x1100 CEN=1 CC3E=1 CC4E=1 CCR3=1080 CCR4=1080 STBY=1` 再输出 `MOTOR FWD`，同时两轮按 **正转 2000ms → 停 1000ms → 反转 2000ms → 停 1000ms** 运行（依次打印 `MOTOR FWD`、`MOTOR STOP`、`MOTOR REV`、`MOTOR STOP`），随后 `MOTOR OFF CR1=0x0080 CCER=0x0000 STBY=0` 关闭 PWM、STBY 拉低（约 6s）。**触发时刻取决于交互：不操作按键/轮子时约上电后 19s 才开始；若在交互项中及时按键并转轮，则明显提前（最快约 2~3s）**——测量请以串口 `MOTOR PWM`/`MOTOR FWD` 行为准，或待自检结束后按 KEY3 切到手动车轮模式。首次实机验证请把车轮架空、远离障碍物，并注意供电与驱动芯片温升。
7. **按键（自检结束进入主循环后直到复位；4 键均 20ms 稳定消抖；KEY1/KEY2/KEY4 按下沿触发一次，KEY3 短按松手时触发一次、长按按住达 800ms 触发一次，按住不连发）**：
   - **KEY1（PA2）= 上一页、KEY2（PA3）= 下一页**（4 页循环：第 1 页按 KEY1 → 第 4 页，第 4 页按 KEY2 → 第 1 页）；可查看全部 15 项结果、交互提示与汇总，屏幕末行始终保留当前电机状态。翻页不会启停电机。
   - **KEY3（PA4）= 短按切换车轮 / 长按换向（手动模式）**：
     - **短按（按下后 800ms 内松手，松手时生效）**：在 **左轮 → 右轮 → 两轮 → 左轮…** 循环；选中轮以 30% 占空比（CCR=1080）按当前手动方向**持续转动**，直到再按 KEY3 或按 KEY4；未选中轮 PWM 为 0（CCR=0）、方向脚全低。每次切换先停上一组再启动新一组，串口输出一行 `MOTOR WHEEL LEFT` / `MOTOR WHEEL RIGHT` / `MOTOR WHEEL BOTH`（正转）或 `… REV`（反转），OLED 末行同步显示。
     - **长按（稳定按住 ≥800ms，达到阈值即触发一次）**：**换向**（正转 ↔ 反转），对当前选中的同一组轮子立即生效（先停上一组再按新方向启动）：如 LEFT 正转时输出 `MOTOR WHEEL LEFT REV`；OFF 或自动阶段中长按则先停当前输出、从左轮以新方向进入手动模式。换向只在达阈值时触发一次，之后松手不再切换车轮；**反转方向在之后短按切轮时保持**（LEFT REV → RIGHT REV → BOTH REV → LEFT REV），再次长按切回正转。**KEY4 急停或自动阶段正常关闭会把方向复位为正转。**
     - 自动阶段进行中短按 KEY3（松手时）→ 立即中止自动时序并进入手动左轮（当前方向，默认正转）；自动阶段已结束（OFF）后短按 → 左轮正转；KEY4 急停后短按 → 左轮正转、长按 → 左轮反转。KEY3 不再重跑自动阶段。
   - **KEY4（PA5）= 急停**：按下立即执行 `st_motor_off()`（方向脚全低 → STBY 拉低 → CCR 清零 → 停 PWM → PB8/PB9 普通输出低，并把手动方向复位为正转），随后串口输出 `MOTOR OFF ESTOP CR1=0x0080 CCER=0x0000 STBY=0`；自动阶段/手动车轮模式/已 OFF 时都有效，急停后不会自行再启动（再按 KEY3 从左轮开始：短按正转 / 长按反转，或复位）。
8. 自动自检与自动电机阶段只在上电/复位时各执行一次；自检结束进入主循环后，翻页、KEY3 短按切轮/长按换向（持续运行）、KEY4 急停、LED 指示均有效直到复位。分页记录由本次自检生成，复位后清空重来。**手动车轮模式会持续驱动选中轮，测试时请架空车轮，结束请按 KEY4 或复位。**

> 建议全系统按 HTML 接好（OLED、MPU6050、循迹模块、编码器、按键、电池分压）后再跑，否则对应项会按设计判 FAIL。
>
> OLED 即使不接，自检也会正常跑完并输出串口结果（`I2C1_OLED` 项按设计 FAIL，屏幕无显示，串口有 `OLED INIT FAIL`）；驱动对每次 I2C 都设了 100ms 超时并在初始化失败后停止后续 I2C 访问，不会阻塞自检（见第 3.1 节）。
>
> 电机阶段不依赖 OLED：OLED 未接/失败时仍会按固定状态机运行与关闭、手动车轮模式照常，按键扫描照常（只是屏幕无显示）。电机运行阶段的启用是用户新要求，**首次上电前请确认车轮悬空**；若转向/时长不符预期，按第 2.1 节调整宏或接线（KEY3 手动车轮模式在选中轮上持续输出 30% 正转或反转，直到按 KEY3 切走/换向或 KEY4 急停）。

---

## 6. 与 HTML 的差异、假设与不确定项

| 项 | 说明 |
|---|---|
| **蜂鸣器** | HTML **没有**配置蜂鸣器；且明确写 `PC13` 仅可驱动 LED、严禁驱动蜂鸣器。故本固件**不含**蜂鸣器自检（任务说明中的"蜂鸣器"仅为举例）。 |
| **LED2 极性** | HTML 仅说明 LED1 低电平点亮；LED2 描述为"外接 LED"。本固件**假设 LED2 与 LED1 相同，低电平点亮**（初始 High=灭）。若实际为高电平点亮，`LED2` 项会 FAIL 且最终 LED2 指示含义相反。 |
| **循迹模块 I2C 地址** | HTML 写"常见默认 `0x4C` 或 `0x12`"，未确定。自检对 0x4C、0x12 都探测，**任一 ACK 即 PASS**。 |
| **PB5 / MPU_INT** | HTML 标注该脚为可选（若用 TIM1 轮询可悬空）。本固件仍按引脚表配置为 EXTI5 上升沿+下拉，并使能 EXTI9_5 中断；自检通过 `EXTI_SWIER` 软件触发验证中断链路，**不检查 PB5 实际电平**，避免 MPU INT 悬空/常高造成误判。 |
| **编码器滤波** | HTML 给 `Input Filter = 6~10`；本固件取 **6**（TIM2/TIM3 的 IC1F/IC2F=6）。 |
| **编码器方向/倍频** | 自检只判"计数发生变化"，不判方向、不判 4 倍频倍率；需在实机上另行确认。 |
| **TIM4 引脚速度** | HTML 未指定 PB8/PB9 速度；采用 CubeMX 默认 `GPIO_SPEED_FREQ_LOW`（20kHz 足够）。方向脚按 HTML 用 `Medium`。 |
| **电机运行阶段与 KEY3 手动车轮/长按换向（用户新要求）** | HTML 只定义引脚，不含"自检后转轮/按键切轮/换向"行为。本固件按用户新要求实现：①自动阶段（自检汇总后一次）：PA8 STBY 拉高、PB8/PB9 输出 30% PWM（CCR=1080，20kHz）、PB12~15 设方向，两轮正转 2s→停 1s→反转 2s→停 1s 后关 PWM/STBY 拉低；②手动车轮（KEY3，自检结束进入主循环后随时）：短按（松手时）左轮→右轮→两轮循环，选中轮 30% 持续转动，未选中轮 CCR=0 且方向脚全低；长按 ≥800ms 换向（正转↔反转，同组立即生效；反转方向在短按切轮时保持）；自动阶段中短按→手动左轮（原方向）、长按→手动左轮反转；KEY4 急停后方向复位正转，短按 KEY3→左轮正转、长按→左轮反转。轮子映射按 HTML：A 路=左轮（PWMA=PB8/CH3，AIN1/AIN2=PB12/13），B 路=右轮（PWMB=PB9/CH4，BIN1/BIN2=PB14/15）。正转按"AIN1/BIN1=高、AIN2/BIN2=低"、反转相反（若某侧实际转向相反，对调电机线或改方向逻辑）。**2026-12-19 已用 ST-Link + GDB 实测 task-10 构建（短按切轮）**：自动阶段时序/寄存器/方向电平，手动 LEFT/RIGHT/BOTH 的 CCR3/CCR4 与 PB12~15/PB8/PB9 翻转、KEY4 急停全关、KEY3 各场景切换均符合设计；**本次长按换向改动编译通过但未上板复测（ST-Link 打不开）**；实际车轮转向、持续转动时的带载转速/电流/温升未测。 |
| **翻页/控制按键（用户新要求）** | 自检结束进入主循环后至复位：KEY1=上一页、KEY2=下一页（每页前 7 行翻页 + 第 8 行固定电机状态，共 4 页循环）；KEY3=短按切换车轮/手动模式（松手时生效，左轮→右轮→两轮循环，持续 30% 转动）、长按 ≥800ms 换向（正转↔反转）；KEY4=急停（立即 `st_motor_off()` 并复位方向正转；自动/手动/已 OFF 均有效）。KEY1/2/4 与短按 KEY3 均 20ms 稳定消抖；KEY3 每次按下只触发一次（短按或长按互斥），按住不连发。自检阶段的按键交互逻辑不变（自检约 19s 未结束前按 KEY3/KEY4 不会触发车轮/急停）。 |
| **USART1 接收** | 未实现接收业务，仅使能 USART1 中断与 RX 引脚；`USART1` 自检只验证发送侧（BRR/UE/TE/RE/TC/TX 空闲高），实际接收需看串口输出。 |
| **ADC 判据** | 依赖 `PB0` 接 33k/10k 分压与 100nF；判据为"非饱和 + 稳定"，不校验电压绝对值；`VBAT_MV` 按 43/10 分压比整数换算后仅显示，不参与 PASS/FAIL。 |
| **工程路径含中文** | 工作区为 `D:\Code\电赛24H`（含中文）。手写工程与 Makefile 只用相对路径，本机编译正常；HTML 建议 CubeMX 工程路径不含中文，若用 CubeMX GUI 打开/重新生成 `selftest.ioc`，建议先复制到纯 ASCII 路径。 |
| **链接脚本命名** | 任务书期望 `STM32F103C8Tx_FLASH.ld`；但本机 CubeMX 6.18.1 的 Makefile 生成器实际输出命名为 **`STM32F103xx_FLASH.ld`**（同版本本机工程 `D:\Code\STM32_learn\Hal_PWM` 可证）。本工程按 6.18.1 实际行为命名，`Makefile` 中 `LDSCRIPT = STM32F103xx_FLASH.ld`。内容为 64K Flash / 20K RAM。 |
| **外设初始化文件拆分** | HTML 建议勾选"per-peripheral .c/.h"；本工程按此布局（`gpio.c`、`adc.c`、`tim.c`、`i2c.c`、`usart.c` + 对应 `.h`），与 CubeMX 6.18.1 `CoupleFile=true` 输出一致。 |
| **LSE** | HTML 要求 LSE Disable；本机旧工程示例中出现过 LSE 启用（PC14/PC15），本工程**未**按旧示例启用 LSE。 |

---

## 7. 已验证与未验证

**已验证（本机实际执行）**
- `make clean && make -j4` 成功，0 error / 0 warning；生成 `.elf/.hex/.bin/.map`。
- 链接结果尺寸（见上）与 RAM/Flash 余量合理。
- 向量表布局正确（Reset、TIM1_UP、USART1、EXTI9_5）；关键符号已链接。
- 源码走查：引脚/外设配置与 HTML 对齐；寄存器级判据与 HAL 实现一致（如编码器 `IC1Filter<<4`、UART BRR=625、ADC 校准流程）。
- 源码走查（本次更新：KEY3 长按换向）：15 项自检函数与判据未改动；自动阶段不变（`st_motor_start()` 仅 `st_run_all()` 末尾调用一次，`st_motor_task()` 推进 `FWD→STOP1→REV→STOP2→OFF`）；`st_key_task()` 中 KEY3 改为：稳定按下（20ms）只记录 `st_k3_press_tick` 并清 `st_k3_long_done`，不动作；稳定松手（20ms）且 `st_k3_long_done==0` → `st_motor_wheel_next()`（短按切轮）；每次循环对 KEY3 检查 `stable!=0 && long_done==0 && (now-press_tick)>=ST_KEY_LONG_MS(800ms)` → 置 `long_done=1` 并调用 `st_motor_wheel_dir_toggle()`（长按换向一次，之后松手因 `long_done==1` 不再切轮）；`st_motor_wheel_dir_toggle()` 翻转 `st_wheel_reverse`，若当前为手动 `WHEEL_LEFT/RIGHT/BOTH` 则同组重调 `st_motor_wheel_start()`，否则（OFF/自动阶段）以 `WHEEL_LEFT` 进入手动；`st_motor_wheel_start()` 按 `st_wheel_reverse` 置方向脚（0：AIN1/BIN1 高；1：AIN2/BIN2 高），CCR/STBY/先停后启顺序不变；`st_motor_off()` 末尾复位 `st_wheel_reverse=0`；`st_motor_state_name()` 对手动状态在反转时追加 `" REV"`（`MOTOR WHEEL RIGHT REV`=21 字符）。KEY1/KEY2/KEY4 逻辑不变。
- OLED 字库：主机 PowerShell 渲染 64 个字形（`0-9 A-Z`、空格与常用标点、`[ \ ] ^ _ @ ?`），结构断言通过，逐字目视无错字形（第 4 节）。
- OLED 驱动逻辑：主机桩测试 104 项检查全部通过——原 75 项（初始化顺序与延时、控制字节走 `MemAddress`、逐页按需发送、8 行滚动、大小写/非法字符、21 字符截断、`OLED_Clear`、无应答不阻塞不重试、失败页重发、连续失败计数/停用、地址与超时参数）+ 新增 29 项 `OLED_ShowLines()` 整页重绘（8 页全发、8 行渲染、不足 8 行补空、NULL/超界 count 安全、截断）（第 4 节）。
- 严格告警检查：`arm-none-eabi-gcc` 加 `-Wall -Wextra -Wshadow -Werror -fsyntax-only` 分别检查 `Core/Src/main.c`、`Core/Src/oled.c`，均 0 warning 通过。

- **实机验证（2026-12-19，ST-Link V2 + OpenOCD 0.12 + arm-none-eabi-gdb 14.3，真实 STM32F103C8T6 板；以下为 task-8 / task-10 构建的实测记录；本次长按换向的 task-11 构建未能上板，见本段末条）**：
  - **根因定位（task-8）**：只读 attach 后 dump 板上 64KB Flash，SHA256=`350A70DF…B3433D`，与 `tools/flash_on_board_20261217.bin`（2026-12-17 旧自检镜像）**逐字节一致**，末尾 `0x5557` 后全 `0xFF`（有效内容 21,848 B）。即当时板上跑的是不含电机阶段/分页代码的旧固件；新代码没有卡死或 HardFault（CFSR/HFSR 均为 0）。这解释了当时“示波器全程无波形、翻页无反应、屏幕只显示旧汇总”。
  - **烧录与自检（task-10）**：写入 task-10 的 `build/selftest.elf`（`compare-sections` 的 `.isr_vector/.text/.rodata/.ARM/.init_array/.fini_array/.data` 全部 matched）；GDB dump 全 64KB，前 23,936 字节与 task-10 的 `build/selftest.bin` 逐字节一致（其余全 `0xFF`；bin SHA256=`3480C22B…DC4ABF`）——当时板上为 task-10 构建。无人值守自检 `PASS=10 FAIL=5`，FAIL 行为 `ADC`、`I2C2_MPU6050`、`I2C2_TRACK`（硬件相关 3 项，与此前用户实测的 FAIL=3 对应）＋`KEY_PRESS`、`ENCODER`（本次无人操作，按 8s/10s 超时 FAIL）；其余 `CLOCK/LED1/LED2/MOTOR_GPIO/USART1/I2C1_OLED/PWM_TIM4/TIM1_5MS/EXTI5/KEY_IDLE` 等 PASS。
  - **自动阶段保持不变（task-10 复测）**：watch `st_motor_state` 实测 `uwTick`：`ST_MOTOR_FWD`@18992 → `ST_MOTOR_STOP1`@20992（+2000ms）→ `ST_MOTOR_REV`@21992（+1000ms）→ `ST_MOTOR_STOP2`@23992（+2000ms）→ `ST_MOTOR_OFF`@24992（+1000ms）。FWD 时 TIM4 `CR1=0x0081`、`CCER=0x1100`、`CCR3=CCR4=1080`、`PSC=0`、`ARR=3599`，STBY=1、PB12~15=1/0/1/0、`GPIOB->CRH` 低字节 `0xAA`；STOP1/STOP2 方向全 0、STBY=1、PWM 保持；REV 方向 0/1/0/1；OFF 时 `CR1=0x0080`、`CCER=0`、`CCR3=CCR4=0`、STBY=0、方向全 0、`GPIOB->CRH` 低字节 `0x22`、PB8/PB9 IDR 全 0。自动启动回读 `pwm3=OK pwm4=OK`。全程 `g_i2c_err=0`、`g_dirty=0x00`、`g_row=8`。
  - **KEY3 手动车轮模式（task-10）**：GDB 把 PA4 临时配成推挽输出低并复位该键消抖变量，走真实 `st_key_task()` 路径，依次采样（括号内为 `st_motor_state` 枚举值）：
    - 第 1 次（自动 OFF 后）→ `WHEEL_LEFT`(5)：`CR1=0x0081`、`CCER=0x1100`、**CCR3=1080、CCR4=0**、STBY=1、**PB12=1/PB13=0/PB14=0/PB15=0**、`CRH` 低字节 `0xAA`；PB8/PB9 IDR 2-bit 采样只有 0/1（PB8 翻转、PB9 恒 0）。
    - 第 2 次 → `WHEEL_RIGHT`(6)：**CCR3=0、CCR4=1080**、STBY=1、**PB12=0/PB13=0/PB14=1/PB15=0**；IDR 采样只有 0/2（PB9 翻转、PB8 恒 0）。
    - 第 3 次 → `WHEEL_BOTH`(7)：**CCR3=1080、CCR4=1080**、STBY=1、**PB12=1/PB13=0/PB14=1/PB15=0**；IDR 采样 0/3（两脚均翻转）。
    - 第 4 次 → 回到 `WHEEL_LEFT`(5)（CCR3=1080、CCR4=0、STBY=1、PB12=1 其余方向脚 0）——循环正确。
    - **KEY4 急停**（手动 LEFT 转动中）→ 进入 `st_motor_off_report(estop=1)`：`state=0`、`CR1=0x0080`、`CCER=0x0000`、`CCR3=CCR4=0`、STBY=0、PB12~15 全 0、`CRH` 低字节 `0x22`、IDR 采样全 0。
    - 急停后再按 KEY3 → `WHEEL_LEFT`(5)：CCR3=1080、CCR4=0、STBY=1、PB12=1/PB13=0/PB14=0/PB15=0。
  - **自动阶段中按 KEY3**：自动 `FWD` 于 tick=18992 开始；注入 KEY3 后 tick=19046 直接进入 `st_motor_wheel_start(sel=ST_MOTOR_WHEEL_LEFT)`，`state=5`、CCR3=1080、CCR4=0、STBY=1、PB12=1/PB13=0/PB14=0/PB15=0——自动时序立即中止并切为手动左轮。
  - **KEY1/KEY2 翻页（手动 LEFT 持续转动中）**：注入 KEY2 → `st_page_show(page=1)`@tick 25086；注入 KEY1 → `st_page_show(page=0)`@tick 25130；两次采样 TIM4 仍为 CCR3=1080、CCR4=0、STBY=1、方向 1/0/0/0（左轮持续转动不受翻页影响），`g_i2c_err=0`、`g_dirty=0x00`、`g_row=8`（整页重绘 I2C 写成功，OLED 末行随之显示 `MOTOR WHEEL LEFT`）。
  - 说明：按键注入方式为 GDB 写 `GPIOA->CRL` 把 PA2~PA5 临时配成输出 + 写 `GPIOA->ODR` 拉低/拉高（真实引脚电平变化，`st_key_down()` 读 `IDR`），并复位对应 `st_key_raw/stable` 以构成新的按下沿；因此真实走过 `st_key_task()` 20ms 消抖与动作分发、`st_motor_wheel_next()`/`st_motor_estop()`，而非直接调用状态机函数。测试后已恢复 PA2~PA5 为上拉输入。
  - **task-11（KEY3 长按换向）验证状态：未上板。** 代码修改后已 clean build 通过（0 error / 0 warning，text 24,200/data 12/bss 3,820、bin 24,212 B，bin SHA256=`08F0CD7A…BB692C8B`）；但尝试用 OpenOCD 连接/烧录时连续报 `Error: open failed`（重试多次均失败；`Get-Process` 未见 openocd/gdb/Keil 等占用进程，可能是 ST-Link 被拔下/未上电/被其它主机占用，未抢用），**未能烧录、未能实机复测**。当前板上仍是 task-10 构建（不含长按换向；其 KEY3 为按下沿立即切轮，短按/长按均按短按处理）。待 ST-Link 可用后需烧录本次 `build/selftest.elf` 并按第 5 节验证：短按（<800ms 松手）切轮且松手时串口/OLED 更新；长按 ≥800ms 输出 `MOTOR WHEEL … REV` 且方向脚反转（LEFT：PB13=1/PB12=0；RIGHT：PB15=1/PB14=0；BOTH：PB13=PB15=1/PB12=PB14=0，CCR 不变）；长按后松手不再切轮；反转模式短按切轮保持反转；KEY4 后方向复位为正转（短按 KEY3→`MOTOR WHEEL LEFT`、长按→`MOTOR WHEEL LEFT REV`）。

**尚未验证 / 仍建议实机确认**
- **KEY3 长按换向（task-11）全部未经硬件验证**：短按（松手生效）与长按（≥800ms）阈值判定、长按后松手不切轮、反转模式短按保持方向、KEY4 复位方向、反转时 `MOTOR WHEEL … REV` 串口/OLED 文本与方向脚电平（PB13/PB15 高、PB12/PB14 低），以及 800ms 长按手感是否合适（`ST_KEY_LONG_MS` 可调），均需烧录后实测；板端当前仍是 task-10 构建。
- 示波器/逻辑分析仪下的 PB8/PB9 实际波形（频率 20kHz、占空比 30% 由 `PSC=0/ARR=3599/CCR=1080` 与 72MHz TIM4 时钟推导，并用 `IDR` 采样到 PB8/PB9 各自高低翻转、`CEN/CC3E/CC4E=1` 间接印证；未直接测波形）；手动车轮模式下真实车轮的持续转向、长时间运行温升/电流、带载起动转速及两侧转向一致性未验证（只验证了方向脚电平与 CCR）；反转时的实际车轮转向方向同样未验证。
- 实物机械按键的抖动、手感、长按/连按行为（GDB 注入只验证了固件消抖/动作路径，未验证真实触点抖动）；OLED 实际观感（4 页版面、末行 `MOTOR WHEEL …/OFF` 状态字、翻页是否闪烁/整页重绘耗时）；OLED 未接/失败时按键无显示但逻辑照常运行、I2C 总线卡死时 100ms 超时等异常路径未在本次硬件验证中覆盖。
- 一次“交互项 PASS + 3 个硬件 FAIL”的完整用户场景未在本次自动验证中重现（本次为无人值守：`KEY_PRESS`/`ENCODER` 超时 FAIL；3 个硬件失败项已由 `st_log` 确认）。
- 其他运行期项：`Error_Handler`（HSE 起振失败）行为；ADC 极差/阈值、TIM1 46..56ms 窗口、编码器计数等依赖具体板卡噪声与操作的部分仍需按实际读数观察。
- 自检项阈值（ADC 极差 ≤64、TIM1 46..56ms、I2C/编码器等待窗口）未做参数校准；Flash/RAM 使用率约 36.9% / 18.7%。

---

## 8. 目录结构

```text
selftest/
├── selftest.ioc                  # 按 HTML 手写的 CubeMX 配置（未经 CubeMX 加载验证，见第 9 节）
├── Makefile                      # CubeMX 6.18.1 Makefile 工具链风格（手写）
├── startup_stm32f103xb.s         # 来自本机 CubeMX 6.18.1 生成工程（与 FW_F1 模板一致）
├── STM32F103xx_FLASH.ld          # 来自本机 CubeMX 6.18.1 生成工程（64K Flash / 20K RAM）
├── README.md
├── Core/
│   ├── Inc/
│   │   ├── main.h                # User Label 宏（LED1/KEY*/MOTOR_*/...）
│   │   ├── oled.h                # OLED 屏参宏（地址/尺寸/超时/字符宽）与显示接口（逐行追加 / 整页重绘）
│   │   ├── gpio.h  adc.h  tim.h  i2c.h  usart.h
│   │   ├── stm32f1xx_hal_conf.h  # 基于 6.18.1 模板，启用 ADC/UART（另启 TIM/I2C/GPIO/RCC/...）
│   │   └── stm32f1xx_it.h
│   └── Src/
│       ├── main.c                # 生成段 + 自检代码（仅在 USER CODE 区间；含电机运行阶段、分页翻页、非阻塞 LED）
│       ├── oled.c                # SSD1306 I2C 驱动 + 6×8 字库 + 文本行/滚动/脏页刷新 + 整页重绘 OLED_ShowLines
│       ├── gpio.c  adc.c  tim.c  i2c.c  usart.c
│       ├── stm32f1xx_it.c        # SysTick / TIM1_UP / USART1 / EXTI9_5
│       ├── stm32f1xx_hal_msp.c   # AFIO/PWR 时钟 + SWJ_NOJTAG
│       ├── system_stm32f1xx.c    # 来自 FW_F1 V1.8.7 模板
│       ├── syscalls.c  sysmem.c  # 来自本机 CubeMX 6.18.1 生成工程
├── tools/                        # 主机侧验证（不参与固件构建）
│   ├── font_preview.ps1          # 字库渲染自查（PowerShell，#/. 字符画 + 结构断言）
│   ├── oled_host_test.c          # OLED 驱动行为测试（主机 gcc + HAL 桩，104 项检查，含 OLED_ShowLines）
│   └── mock/stm32f1xx_hal.h      # 主机测试用最小 HAL 桩头文件
├── Drivers/
│   ├── STM32F1xx_HAL_Driver/     # Inc 全量 + 本工程用到的 17 个 Src（来自 FW_F1 V1.8.7）
│   └── CMSIS/                    # Include + Device/ST/STM32F1xx/Include（来自 FW_F1 V1.8.7）
└── build/                        # 构建产物：selftest.elf/.hex/.bin/.map 及 .o/.d/.lst
```

自检代码全部位于 `Core/Src/main.c` 的 `USER CODE BEGIN/END` 区间（`Includes`、`PTD`、`PD`、`PV`、`PFP`、`0`、`2`、`3`、`4`、`Error_Handler_Debug` 等），`main.c` 其余生成段与 `gpio.c/adc.c/tim.c/i2c.c/usart.c/it.c/hal_msp.c` 保持 CubeMX 生成风格，便于重新生成时保留自检逻辑。本次新增内容也全部在 USER CODE 区间内：电机/翻页宏（`PD` 顶部）、分页记录与状态变量（`PV`）、分页/翻页/电机状态机/LED 非阻塞任务（`0`）、`st_run_all()` 末尾切换分页并启动电机（`0`）、主循环轮询（`3`）；`main.c` 的生成段未改动。OLED 相关调用全部在 USER CODE 区间内（`USER CODE BEGIN Includes` 的 `#include "oled.h"`、`st_oled_line()`/`st_u32_str()`、`st_begin()` 内追加行、交互项等待提示、`st_run_all()` 的初始化/标题/汇总、分页的 `OLED_ShowLines()`）；`oled.c`、`oled.h` 为独立新文件，`Makefile` 的 `C_SOURCES` 已加入 `Core/Src/oled.c`。

---

## 9. 工程生成方式与手写部分说明

### 本机 CubeMX 情况（已实际排查）
- 安装路径：`C:\Users\Lenovo\AppData\Local\Programs\STM32CubeMX`，版本 **6.18.1-RC2**；固件包：`C:\Users\Lenovo\STM32Cube\Repository\STM32Cube_FW_F1_V1.8.7`。
- 尝试了无界面脚本模式（`jre\bin\java.exe -jar STM32CubeMX.exe -q <script>`，脚本：`load STM32F103C8Tx` + `project toolchain "Makefile"` + `project generate`），分别用默认用户目录与临时 `user.home` 重试。
- 结果：启动约 30–50s 后主线程抛异常退出：
  `java.lang.NullPointerException: Cannot invoke "com.st.microxplorer.plugin.PluginView.getSpecificTask(int, Object)" because "this.pl_pinout" is null`（`PinoutAndConfigurationView.createPinoutAndSystemViews`），而其余线程使 JVM 挂起；未生成任何工程文件。日志中还出现 `.stm32cubemx` 目录写入/删除被拒（沙箱限制）与 Java Preferences 注册表访问被拒。
- 结论：**本环境 CubeMX 无界面生成不可用**（非脚本语法问题，而是 Pinout 插件未初始化），按任务要求不继续卡在 CubeMX，转为手写骨架。

### 手写 vs 拷贝清单
| 内容 | 来源 |
|---|---|
| `Makefile` | **手写**，格式/变量/C_SOURCES 组织与 CubeMX 6.18.1 生成物一致（对照本机 `STM32_learn\Hal_PWM\Makefile`）；`C_SOURCES` 额外加入 `Core/Src/oled.c` |
| `Core/Src/main.c`、`gpio.c`、`adc.c`、`tim.c`、`i2c.c`、`usart.c`、`stm32f1xx_it.c`、`stm32f1xx_hal_msp.c`、`Core/Inc/*.h` | **手写**（按 CubeMX 6.18.1 生成代码风格，依据 HTML 配置）；`main.c` 的 OLED 集成、电机运行阶段与分页翻页只在 `USER CODE` 区间 |
| `Core/Src/oled.c`、`Core/Inc/oled.h` | **新增（手写）**：SSD1306 精简驱动 + 6×8 字库 + 文本行显示 + `OLED_ShowLines()` 整页重绘；非 CubeMX 外设文件，CubeMX 不会生成/覆盖 |
| `tools/`（`font_preview.ps1`、`oled_host_test.c`、`mock/stm32f1xx_hal.h`） | **新增（手写）**：主机侧字库与驱动行为验证，不参与固件构建、不进入 `build/` |
| `selftest.ioc` | **手写**（按 6.18.1 格式 + 本机同版本 `.ioc` 参考），**未经 CubeMX 加载/生成验证** |
| `Drivers/STM32F1xx_HAL_Driver/{Inc,Src}`、`Drivers/CMSIS/{Include,Device}` | 从 `STM32Cube_FW_F1_V1.8.7` **拷贝**（HAL `Src` 仅拷贝本工程 Makefile 实际用到的 17 个文件；`Inc` 全量；CMSIS 仅 `Include` 与 `Device/ST/STM32F1xx/Include`） |
| `startup_stm32f103xb.s`、`STM32F103xx_FLASH.ld`、`Core/Src/syscalls.c`、`Core/Src/sysmem.c` | 从本机同版本 CubeMX 6.18.1 生成工程 **拷贝**（与 FW_F1 模板一致） |
| `Core/Src/system_stm32f1xx.c` | 从 FW_F1 V1.8.7 模板 **拷贝** |
| `Core/Inc/stm32f1xx_hal_conf.h` | 基于本机 CubeMX 6.18.1 生成模板 **修改**（启用 `HAL_ADC_MODULE_ENABLED`、`HAL_UART_MODULE_ENABLED`） |

### 关于 `selftest.ioc` 与重新生成
- `selftest.ioc` 是**尽力而为的配置描述**，未经 CubeMX 实际打开验证；其中可能存在的格式细节（如引脚共享信号 `SH.*`、`RCC.ADCPresc` 等）在 GUI 打开时可能需要确认或补全。
- 若后续用 CubeMX GUI 打开并重新生成：`ProjectManager.CoupleFile=true`、`TargetToolchain=Makefile`，生成物会覆盖 `Core/` 与 `Makefile` 的生成段；`USER CODE BEGIN/END` 内的自检代码、电机运行阶段、翻页逻辑与 `Error_Handler` 会被保留，但 `main.c` 的 `USER CODE BEGIN 2` 调用 `st_run_all()` 及各 `USER CODE` 块（`PTD/PD/PV/PFP/0/3`）需保持完整；`Makefile`、`selftest.ioc` 的路径与文件名（`STM32F103xx_FLASH.ld`）以 6.18.1 实际输出为准。
- OLED 集成、电机与翻页与 CubeMX 重新生成：`oled.c`/`oled.h` 不依赖 CubeMX 配置，重新生成后文件仍在；但 CubeMX 重新生成的 `Makefile` 不会自动包含 `Core/Src/oled.c`，需把该行重新加入 `C_SOURCES`（否则链接报 `OLED_Init` 等未定义）。`main.c` 中对 OLED 的调用、电机方向/PWM/STBY 操作、翻页与 LED 任务全部位于 `USER CODE` 区间（`#include "oled.h"` 在 `USER CODE BEGIN Includes`），重新生成会保留；`main.c` 生成段（外设初始化、`SystemClock_Config` 等）与 `gpio.c/tim.c/i2c.c/usart.c` 等外设文件未做任何改动，`ioc` 配置无需变更（TIM4 仍为 PSC=0/ARR=3599/PWM1，PA8/PB12~15 仍为普通推挽输出）。
- 若只需构建/烧录，**不需要 CubeMX**，直接用现有工程 `make` 即可。

---

## 10. 已知限制与可调参数

- 自检只自动跑一次；`KEY_PRESS` / `ENCODER` 为人工交互项，超时即 FAIL（表示该项未被验证）。自检汇总后的自动电机阶段自动执行一次（正转→停→反转→停→关闭）；之后直到复位保留翻页、LED 指示与空转状态机，**KEY3 为手动车轮模式（短按松手切轮：左轮→右轮→两轮循环，选中轮持续 30% 转动；长按 ≥`ST_KEY_LONG_MS` 换向：正转↔反转，方向在短按切轮时保持；不再重跑自动阶段）、KEY4 急停（同时把手动方向复位为正转）**（急停后短按 KEY3 从左轮正转开始、长按从左轮反转开始；自检项本身需复位才会重跑）。当前板上若仍为 task-10 构建则无长按换向，需重新烧录本构建。
- 无串口回环：`USART1` 自检只验证发送链路；实际是否收到以对端观察为准。
- 无蜂鸣器、无 MPU 数据读取、无循迹算法、无 OLED 图形/业务界面——均不属于自检范围；OLED 只按行显示自检结果/提示/汇总及分页记录（每行 21 字符、6×8 字体、仅 ASCII 0x20..0x5F，小写转大写，其他字符显示 `@`），不做像素绘图、不做多字号；分页无标题栏/页码/选中高亮等图形界面元素。
- 不使用动态内存/`printf`/浮点；`VBAT_MV` 由整数运算得到。
- 可调阈值（`Core/Src/main.c` 顶部 `USER CODE BEGIN PD`）：
  `ST_KEY_WAIT_MS=8000`、`ST_KEY_RELEASE_MS=3000`、`ST_ENC_WAIT_MS=10000`、`ST_DEBOUNCE_MS=20`、`ST_KEY_LONG_MS=800`（KEY3 长按阈值 ms：稳定按住达到该时长触发换向一次；短按须在此前松手）、`ST_ADC_SAMPLES=8`、`ST_ADC_RAW_MIN=16`、`ST_ADC_RAW_MAX=4080`、`ST_ADC_MAX_SPREAD=64`、`ST_PWM_HALF_DUTY=1800`。
- 电机运行阶段可调参数（同一 `USER CODE BEGIN PD` 顶部一组宏）：`MOTOR_RUN_DUTY_CCR=1080`（占空比，自动阶段与 KEY3 手动选中轮共用；CCR/3600 = 30%；ARR=3599、PSC=0 决定 20kHz 不变；改占空比请保持 `0 < CCR <= 3600`，不要超过电机/驱动能力）、`MOTOR_RUN_FWD_MS=2000`（自动正转 ms）、`MOTOR_RUN_STOP_MS=1000`（自动正/反转之间与结束前的停止 ms，两处共用）、`MOTOR_RUN_REV_MS=2000`（自动反转 ms）。若需四种独立时长或加速度曲线，需扩展状态机/宏（当前为固定一次正转+一次反转的简单状态机）。**KEY3 手动车轮模式为持续运行，无时长宏；短按切到下一组 / 长按换向 / KEY4 急停结束当前输出。** KEY3 长按阈值见 `ST_KEY_LONG_MS`（默认 800ms，与消抖 `ST_DEBOUNCE_MS` 同组）。
- 分页与按键可调参数（同一 `USER CODE BEGIN PD` 顶部）：`ST_PAGE_PREV_KEY=0U`（KEY1 上一页）、`ST_PAGE_NEXT_KEY=1U`（KEY2 下一页）、`ST_MOTOR_WHEEL_KEY=2U`（KEY3 短按切轮/长按换向）、`ST_MOTOR_ESTOP_KEY=3U`（KEY4 急停），值为 `st_key_down()` 下标 0..3（0=KEY1、1=KEY2、2=KEY3、3=KEY4）；`ST_LOG_MAX=24`（记录行数上限，当前自检共 23 行）；`ST_PAGE_ROWS=OLED_PAGES-1=7`（每页记录行数，8 行屏的末行固定为电机状态行，23 行分 4 页）。如改 `ST_LOG_MAX`，内存占用按 `ST_LOG_MAX×(OLED_COLS+1)` 字节变化；页码循环范围由 `st_page_count()` 自动计算。
- OLED 可调参数（`Core/Inc/oled.h` 宏）：`OLED_I2C_ADDR=0x78`（若模块为 0x7A 则改 0x7A，同时 `main.c` 的 `I2C1_OLED` 探测地址 0x3C 也需相应改为 0x3D）、`OLED_WIDTH=128`、`OLED_HEIGHT=64`、`OLED_I2C_TIMEOUT=100`（ms）、`OLED_I2C_USE_100K`（`0`=400kHz，`1`=100kHz，用于上拉偏弱/杜邦线较长时）。当前为 128×64（8 页，脏页位图为 8 位，仅支持 64 行高度）、每行 21 字符（`OLED_WIDTH/OLED_CHAR_W`，字库固定 6×8）；若要改高度需同时调整脏页位图宽度与页地址逻辑。
- 若实际 LED2 为高电平点亮，请修改 `Core/Src/main.c` 中 LED2 相关写/回读逻辑（`st_test_led("LED2", ...)` 与主循环）及 README 说明。
