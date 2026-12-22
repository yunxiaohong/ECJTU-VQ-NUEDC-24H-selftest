# Board self-test trace script (does not modify firmware).
# Logs each "SELFTEST <item> PASS|FAIL" decision and each key=value pair
# by probing the existing st_begin / st_kv_u32 / st_kv_str helpers in the ELF.
set pagination off
set confirm off
set width 0
set print elements 0
set print pretty off

target extended-remote localhost:3333
monitor reset halt
load
monitor reset halt

break st_begin
commands
silent
printf "RESULT %s %s\n", (char *)$r0, ($r1 ? "PASS" : "FAIL")
continue
end

break st_kv_u32
commands
silent
printf "  KV %s=%u\n", (char *)$r0, (unsigned int)$r1
continue
end

break st_kv_str
commands
silent
printf "  KV %s=%s\n", (char *)$r0, (char *)$r1
continue
end

# Stop right after st_run_all() has returned, before the heartbeat loop body.
break main.c:906

printf "=== RUNNING FIRMWARE ===\n"
continue
printf "=== END OF SELFTEST (stopped at main loop) ===\n"
printf "pc=%p\n", $pc
p st_pass
p st_fail
p g_i2c_err
p g_consec_err
p g_dirty
p g_row
p g_hi2c
p hi2c1.ErrorCode
p hi2c1.State
p hi2c2.ErrorCode
p hi2c2.State
p hadc1.ErrorCode
p huart1.ErrorCode
p htim1.State
p htim2.State
p htim3.State
p htim4.State
printf "SYSTICK_CSR=%08x\n", *(unsigned int *)0xE000E010
printf "I2C1_CR1=%08x CR2=%08x SR1=%08x SR2=%08x CCR=%08x\n", *(unsigned int *)0x40005400, *(unsigned int *)0x40005404, *(unsigned int *)0x40005414, *(unsigned int *)0x40005418, *(unsigned int *)0x4000541C
printf "I2C2_CR1=%08x CR2=%08x SR1=%08x SR2=%08x CCR=%08x\n", *(unsigned int *)0x40005800, *(unsigned int *)0x40005804, *(unsigned int *)0x40005814, *(unsigned int *)0x40005818, *(unsigned int *)0x4000581C
printf "GPIOA_IDR=%08x ODR=%08x CRL=%08x CRH=%08x\n", *(unsigned int *)0x40010808, *(unsigned int *)0x4001080C, *(unsigned int *)0x40010800, *(unsigned int *)0x40010804
printf "GPIOB_IDR=%08x ODR=%08x CRL=%08x CRH=%08x\n", *(unsigned int *)0x40010C08, *(unsigned int *)0x40010C0C, *(unsigned int *)0x40010C00, *(unsigned int *)0x40010C04
printf "GPIOC_IDR=%08x ODR=%08x CRL=%08x CRH=%08x\n", *(unsigned int *)0x40011008, *(unsigned int *)0x4001100C, *(unsigned int *)0x40011000, *(unsigned int *)0x40011004
printf "ADC1_SR=%08x DR=%08x CR2=%08x\n", *(unsigned int *)0x40012400, *(unsigned int *)0x4001244C, *(unsigned int *)0x40012408
printf "RCC_CFGR=%08x RCC_CR=%08x\n", *(unsigned int *)0x40021004, *(unsigned int *)0x40021000
printf "TIM1_CR1=%08x PSC=%08x ARR=%08x CNT=%08x\n", *(unsigned int *)0x40012C00, *(unsigned int *)0x40012C28, *(unsigned int *)0x40012C2C, *(unsigned int *)0x40012C24
printf "TIM2_SMCR=%08x CR1=%08x PSC=%08x ARR=%08x CNT=%08x CCMR1=%08x\n", *(unsigned int *)0x40000000, *(unsigned int *)0x40000000, *(unsigned int *)0x40000028, *(unsigned int *)0x4000002C, *(unsigned int *)0x40000024, *(unsigned int *)0x40000018
printf "TIM3_SMCR=%08x CR1=%08x PSC=%08x ARR=%08x CNT=%08x CCMR1=%08x\n", *(unsigned int *)0x40000400, *(unsigned int *)0x40000400, *(unsigned int *)0x40000428, *(unsigned int *)0x4000042C, *(unsigned int *)0x40000424, *(unsigned int *)0x40000418
printf "TIM4_CR1=%08x PSC=%08x ARR=%08x CNT=%08x CCR3=%08x CCR4=%08x\n", *(unsigned int *)0x40000800, *(unsigned int *)0x40000828, *(unsigned int *)0x4000082C, *(unsigned int *)0x40000824, *(unsigned int *)0x4000083C, *(unsigned int *)0x40000840
printf "USART1_SR=%08x DR=%08x BRR=%08x CR1=%08x\n", *(unsigned int *)0x40013800, *(unsigned int *)0x40013804, *(unsigned int *)0x40013808, *(unsigned int *)0x4001380C
printf "EXTI_IMR=%08x RTSR=%08x FTSR=%08x SWIER=%08x PR=%08x\n", *(unsigned int *)0x40010400, *(unsigned int *)0x40010408, *(unsigned int *)0x4001040C, *(unsigned int *)0x40010410, *(unsigned int *)0x40010414
printf "AFIO_EXTICR2=%08x\n", *(unsigned int *)0x4001000C
detach
quit
