# Controlled runtime experiment (no firmware/source change):
# Clear the stuck I2C2 BUSY flag with SWRST, restore the exact registers that
# MX_I2C2_Init produced, then call the firmware's own st_i2c_ready() probe.
set pagination off
set confirm off
set width 0
target extended-remote localhost:3333

printf "BEFORE: I2C2 SR1=%08x SR2=%08x CR1=%08x CR2=%08x CCR=%08x TRISE=%08x GPIOB_IDR=%08x\n", *(unsigned int *)0x40005814, *(unsigned int *)0x40005818, *(unsigned int *)0x40005800, *(unsigned int *)0x40005804, *(unsigned int *)0x4000581C, *(unsigned int *)0x40005820, *(unsigned int *)0x40010C08

# I2C2 software reset: PE=0, SWRST=1 then 0
set {unsigned int}0x40005800 = 0x00008000
set {unsigned int}0x40005800 = 0x00000000
# Restore configuration captured from the running firmware
set {unsigned int}0x40005804 = 0x00000024
set {unsigned int}0x40005808 = 0x00004000
set {unsigned int}0x4000580C = 0x00000000
set {unsigned int}0x4000581C = 0x0000801e
set {unsigned int}0x40005820 = 0x0000000b
set {unsigned int}0x40005800 = 0x00000001
set var hi2c2.ErrorCode = 0

printf "AFTER SWRST+RESTORE: I2C2 SR1=%08x SR2=%08x CR1=%08x CR2=%08x CCR=%08x TRISE=%08x GPIOB_IDR=%08x\n", *(unsigned int *)0x40005814, *(unsigned int *)0x40005818, *(unsigned int *)0x40005800, *(unsigned int *)0x40005804, *(unsigned int *)0x4000581C, *(unsigned int *)0x40005820, *(unsigned int *)0x40010C08

printf "PROBE 0x68 -> %d\n", (int)st_i2c_ready(&hi2c2, 0x68)
printf "  after 0x68: SR1=%08x SR2=%08x ErrorCode=%u GPIOB_IDR=%08x\n", *(unsigned int *)0x40005814, *(unsigned int *)0x40005818, (unsigned int)hi2c2.ErrorCode, *(unsigned int *)0x40010C08
set var hi2c2.ErrorCode = 0
printf "PROBE 0x4C -> %d\n", (int)st_i2c_ready(&hi2c2, 0x4C)
printf "  after 0x4C: SR1=%08x SR2=%08x ErrorCode=%u GPIOB_IDR=%08x\n", *(unsigned int *)0x40005814, *(unsigned int *)0x40005818, (unsigned int)hi2c2.ErrorCode, *(unsigned int *)0x40010C08
set var hi2c2.ErrorCode = 0
printf "PROBE 0x12 -> %d\n", (int)st_i2c_ready(&hi2c2, 0x12)
printf "  after 0x12: SR1=%08x SR2=%08x ErrorCode=%u GPIOB_IDR=%08x\n", *(unsigned int *)0x40005814, *(unsigned int *)0x40005818, (unsigned int)hi2c2.ErrorCode, *(unsigned int *)0x40010C08
set var hi2c2.ErrorCode = 0
printf "PROBE 0x68 again -> %d\n", (int)st_i2c_ready(&hi2c2, 0x68)
printf "  after 2nd 0x68: SR1=%08x SR2=%08x ErrorCode=%u GPIOB_IDR=%08x\n", *(unsigned int *)0x40005814, *(unsigned int *)0x40005818, (unsigned int)hi2c2.ErrorCode, *(unsigned int *)0x40010C08

detach
quit
