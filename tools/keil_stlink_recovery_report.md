# Keil 烧录失败排查：ST-Link / 目标状态检查与恢复记录（2026-12-17）

## 结论

- **未发现**读保护、写保护、Flash 卡锁、目标停在调试态等异常。目标连接时正处于运行态，SWD 可正常 halt / 读外设 / 读 Flash / 校验。
- 使用 OpenOCD 旧版 **HLA** 驱动（`interface/stlink-hla.cfg` + `transport select hla_swd`）重新连接、读取状态，随后 `reset run` 并 `shutdown`。
- 未擦除、未烧录、未改源码/配置/固件。板上固件仍是自检固件的 debug 构建：`verify_image build/debug/selftest.elf` → **verified 21848 bytes**。
- 结束状态：目标 **running**，ST-Link 已释放，无 openocd / gdb 残留，3333 端口无监听。

## 1. OpenOCD 连接方式（关键）

本机 xPack OpenOCD 0.12.0 的 `interface/stlink.cfg` 已切到新的 `st-link` 驱动，`transport list` 只有 `jtag / swd / swim`，**不支持 `hla_swd`**：

```
openocd -f selftest/openocd.cfg -c "transport select hla_swd"
=> Debug adapter doesn't support 'hla_swd' transport
```

改用旧版 HLA 配置即可得到普通 ST-Link 传输 `swd (hla)`：

```
openocd -s <xpack>/openocd/scripts \
        -f interface/stlink-hla.cfg -c "transport select hla_swd" \
        -f target/stm32f1x.cfg -c "init" ...
```

连接日志（每次一致）：

```
DEPRECATED: OpenOCD support for ST-Link HLA transport will be dropped soon!
Warn : DEPRECATED! use 'transport select swd', not 'transport select hla_swd'
Info : clock speed 1000 kHz
Info : STLINK V2J45S7 (API v2) VID:PID 0483:3748
Info : Target voltage: 3.263484
Info : [stm32f1x.cpu] Cortex-M3 r1p1 processor detected
Info : [stm32f1x.cpu] target has 6 breakpoints, 4 watchpoints
Info : [stm32f1x.cpu] Examination succeed
```
（`Target voltage` 各次 3.261869 ~ 3.263484 V。`transport select` 回显 `swd (hla)`。）

## 2. 读到的状态

| 项目 | 地址 / 命令 | 读数 | 判读 |
|---|---|---|---|
| DHCSR / 核心状态（init 后、halt 前） | DHCSR 0xE000EDF0 | `0x01010001` | `C_HALT=0`、`S_HALT=0` → **目标在运行**；`C_DEBUGEN=1`（调试器使能）、`S_RESET_ST=1`（自上次读后有复位） |
| halt 后 DHCSR | 0xE000EDF0 | `0x00030003` | S_HALT=1、S_REGRDY=1、C_DEBUGEN=1 |
| CPUID | 0xE000ED00 | `0x411FC231` | Cortex-M3 r1p1 |
| DBGMCU_IDCODE | 0xE0042000 | `0x00006410` | DEV_ID=0x410（STM32F103 中容量），REV_ID=0；Flash 探测 64 KiB |
| DEMCR / DFSR | 0xE000EDFC / 0xE000ED30 | `0x01000000` / `0x00000000` | TRCENA=1（调试器行为），无 fault |
| DBGMCU_CR | 0xE0042004 | `0x00000307` | OpenOCD `target/stm32f1x.cfg` 的 examine-end 置位（调试时停看门狗/低功耗），非故障；复位清除 |
| 选项字节原始值 | 0x1FFFF800 | `FFFF5AA5 FFFFFFFF FFFFFFFF FFFFFFFF` | RDP=0xA5（**未开读保护**）；WRP 全 FF |
| options_read | `stm32f1x options_read 0` | device id 0x6410, flash 64 KiB, OBR 0x3FFFFFC, WRPR 0xFFFFFFFF, **read protection: off**, watchdog: software, stop/standby: no reset, user data 0xFFFF | **RDP off、无写保护**、软件看门狗、Stop/Standby 不复位 |
| FLASH_OBR | 0x4002201C | `0x03FFFFFC` | OPTERR=0、RDPRT=0；USER=111（WDG_SW、nRST_STOP、nRST_STDBY）；DATA0/DATA1=FF |
| FLASH_WRPR | 0x40022020 | `0xFFFFFFFF` | **无写保护** |
| FLASH_CR | 0x40022010 | `0x00000080` | LOCK=1，**这是 STM32F1 复位默认值**（不是异常卡锁）；其余 PG/PER/MER/STRT 均为 0 |
| FLASH_SR | 0x4002200C | `0x00000000` | 无 BSY、无 PGERR/WRPRTERR/EOP |
| Flash 解锁验证 | FLASH_KEYR 0x40022004 ← 0x45670123, 0xCDEF89AB | FLASH_CR `0x00000000`（LOCK 清零）；再写 LOCK=1 → `0x00000080` | **解锁/上锁正常**；FLASH_SR 仍 0 |
| AFIO_MAPR | 0x40010004 | `0x04000000` | SWJ_CFG[26:24] 在 RM0008 中是**只写**字段，读值未定义，**不能**据此判定 SWD 被关；实际 SWD 读/写/停机/校验全部成功。固件只调用 `__HAL_AFIO_REMAP_SWJ_NOJTAG()`（写 010） |
| RCC_CSR | 0x40021024 | `0x1C000000` | SFTRSTF/IWDGRSTF/WWDGRSTF，历史复位标志（sticky，未清）；不影响当前烧录 |
| RCC_APB2ENR / FLASH_ACR | 0x40021018 / 0x40022000 | `0x00004A3D` / `0x00000032` | AFIO/GPIO/ADC/TIM1 时钟开；2 等待周期 + 预取开，正常 72 MHz 运行态 |

BOR：STM32F103（F1）**没有可编程 BOR 选项位**（仅 POR/PDR），`FLASH_OBR` 也无 BOR_LEV 字段，故本项不适用。

### 目标正在跑什么

- 多次采样 PC 均落在 `HAL_Delay`：`0x08001bb8 / 0x08001bd0 / 0x08001bd6 / 0x08001bdc`，SP≈0x20004fb0~0x20004fe8，LR=0x08001bdb（HAL_Delay 内 `bl` 返回地址），属于正常延时循环，**不是** HardFault/Error_Handler。
- 板上 64 KiB Flash 已 dump：`tools/flash_on_board_20261217.bin`。前 21848 字节与 `build/debug/selftest.bin` **逐字节一致**，其后全 0xFF。
- 板子跑的是 **debug 构建**（`build/debug/selftest.elf`，14:45，`build/selftest.map` 与之对应）；不要拿 `build/selftest.elf`（14:44 的另一份构建，地址布局不同）直接比较，否则会误判为“固件不符”。

## 3. 做的恢复 / 验证动作

1. 以 HLA `hla_swd` 连接 → 读状态（上表）→ `halt` 读取。
2. `reset run`（多次）；每次 `targets` 都是 `running`，DHCSR=`0x01010001`（S_HALT=0）。
3. 非破坏性 Flash 解锁测试：FLASH_KEYR 写 key → LOCK 清 0 → 写回 LOCK=1 → `0x80`，SR=0。**没有执行任何 erase / program / option write**。
4. `verify_image build/debug/selftest.elf` → `verified 21848 bytes in 0.132782s`，确认全片仍与自检固件一致。
5. 最后一次脚本顺序：`init` → `halt` → `verify_image` → `reset run` → `sleep 700` → `mdw 0xE000EDF0`（`0x01010001`）→ `targets`（`running`）→ `shutdown`。
6. 结束后 `Get-Process` 无 openocd/gdb/stlink/UV4；`Get-NetTCPConnection` 3333/4444 无监听。未结束、未干扰任何 Keil 进程（检查时也没有 UV4 在运行）。

### 过程备注（透明记录）

- 曾误把解锁键写入 `FLASH_CR (0x40022010)` 而不是 `FLASH_KEYR (0x40022004)`；当时 LOCK=1，FLASH_CR 读回仍 `0x80`、FLASH_SR=0，随后正确解锁/回锁并用 `verify_image` 全量比对通过，**确认无副作用**。
- 中途一次 `verify_image build/selftest.elf`（错误的 release 构建）不匹配，openocd 因错误退出留下 halt 状态；下一次连接立即 `reset run` 恢复，不影响最终状态。

## 4. 关于 Keil

- 当前调试口（SWD）、选项字节、Flash 控制器都正常，ST-Link 已释放；**从硬件状态看 Keil 应能正常烧录**。本次没有实际用 Keil 执行 Download（避免覆盖板上自检固件），所以这是依据调试口证据的判断而非 Keil 实测。
- 若 Keil 仍报同样错误，按顺序试：
  1. 完全关闭 Keil 的调试会话（或退出 Keil），**拔插 ST-Link 的 USB**（或给板重新上电），再打开工程 Download；确认没有其它 openocd/gdb 占用。
  2. Keil → Options for Target → Debug → Settings（ST-Link Debugger）：**Connect 选 “under Reset”**（需 NRST 已连到 ST-Link；否则改选 “with Pre-reset”），Reset 选 HW RESET/Autodetect，**Max Clock 降到 1 MHz**，再下载。
  3. 确认 Utilities 使用 ST-Link Debugger 下载；Flash 算法与器件匹配（当前工程用 STM32F10x_128.FLM，目标实为 64 KiB 的 STM32F103C8T6）。
- 若 Keil 仍失败而 openocd 仍能像本记录这样连接，可用 ST-Link 官方 STM32CubeProgrammer / ST-LINK Utility 交叉验证，或换一根短 SWD 排线试。
