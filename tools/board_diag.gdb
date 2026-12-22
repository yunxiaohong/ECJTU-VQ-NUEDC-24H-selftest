# Read-only diagnostic snapshots at key points of the unattended self-test.
set pagination off
set confirm off
set width 0
set print elements 0

target extended-remote localhost:3333
monitor reset halt
load
monitor reset halt

# 1) Right before the I2C tests: has I2C2 BUSY been set since init (no I2C2 user yet)?
break main.c:832
commands
silent
printf "=== BEFORE I2C TESTS tick=%u ===\n", (unsigned int)uwTick
printf "I2C1 CR1=%08x CR2=%08x SR1=%08x SR2=%08x CCR=%08x\n", *(unsigned int *)0x40005400, *(unsigned int *)0x40005404, *(unsigned int *)0x40005414, *(unsigned int *)0x40005418, *(unsigned int *)0x4000541C
printf "I2C2 CR1=%08x CR2=%08x SR1=%08x SR2=%08x CCR=%08x OAR1=%08x\n", *(unsigned int *)0x40005800, *(unsigned int *)0x40005804, *(unsigned int *)0x40005814, *(unsigned int *)0x40005818, *(unsigned int *)0x4000581C, *(unsigned int *)0x40005808
printf "GPIOB IDR=%08x CRH=%08x\n", *(unsigned int *)0x40010C08, *(unsigned int *)0x40010C04
printf "hi2c2.State=%d hi2c2.ErrorCode=%u\n", (int)hi2c2.State, (unsigned int)hi2c2.ErrorCode
continue
end

# 2) EXTI5: noise on PB5?
break st_test_exti5
commands
silent
printf "=== EXTI5 ENTRY tick=%u events=%u PB5=%u GPIOB_IDR=%08x EXTI_PR=%08x SWIER=%08x ===\n", (unsigned int)uwTick, (unsigned int)st_exti5_events, (unsigned int)((*(unsigned int *)0x40010C08 >> 5) & 1U), *(unsigned int *)0x40010C08, *(unsigned int *)0x40010414, *(unsigned int *)0x40010410
continue
end

break main.c:624
commands
silent
printf "=== EXTI5 AFTER WAIT tick=%u events=%u PB5=%u EXTI_PR=%08x SWIER=%08x ===\n", (unsigned int)uwTick, (unsigned int)st_exti5_events, (unsigned int)((*(unsigned int *)0x40010C08 >> 5) & 1U), *(unsigned int *)0x40010414, *(unsigned int *)0x40010410
continue
end

# 3) ENCODER: when did counters change, and what are the input pins doing?
break st_test_encoder
commands
silent
printf "=== ENCODER ENTRY tick=%u TIM2_CNT=%u TIM3_CNT=%u GPIOA_IDR=%08x GPIOA_CRL=%08x ===\n", (unsigned int)uwTick, (unsigned int)(*(unsigned int *)0x40000024 & 0xFFFFU), (unsigned int)(*(unsigned int *)0x40000424 & 0xFFFFU), *(unsigned int *)0x40010808, *(unsigned int *)0x40010800
continue
end

break main.c:792
commands
silent
printf "=== ENCODER AFTER WAIT tick=%u TIM2_CNT=%u TIM3_CNT=%u GPIOA_IDR=%08x ===\n", (unsigned int)uwTick, (unsigned int)(*(unsigned int *)0x40000024 & 0xFFFFU), (unsigned int)(*(unsigned int *)0x40000424 & 0xFFFFU), *(unsigned int *)0x40010808
continue
end

# 4) End of self-test
break main.c:906
printf "=== RUNNING DIAGNOSTIC RUN ===\n"
continue
printf "=== END OF SELFTEST tick=%u ===\n", (unsigned int)uwTick
p st_pass
p st_fail
p g_i2c_err
p g_row
p g_dirty
printf "I2C1 SR1=%08x SR2=%08x CR1=%08x\n", *(unsigned int *)0x40005414, *(unsigned int *)0x40005418, *(unsigned int *)0x40005400
printf "I2C2 SR1=%08x SR2=%08x CR1=%08x\n", *(unsigned int *)0x40005814, *(unsigned int *)0x40005818, *(unsigned int *)0x40005800
printf "GPIOB_IDR=%08x\n", *(unsigned int *)0x40010C08
printf "TIM2_CNT=%u TIM3_CNT=%u\n", (unsigned int)(*(unsigned int *)0x40000024 & 0xFFFFU), (unsigned int)(*(unsigned int *)0x40000424 & 0xFFFFU)
printf "EXTI_PR=%08x SWIER=%08x st_exti5_events=%u\n", *(unsigned int *)0x40010414, *(unsigned int *)0x40010410, (unsigned int)st_exti5_events
detach
quit
