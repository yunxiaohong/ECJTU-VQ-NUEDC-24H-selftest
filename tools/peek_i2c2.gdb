set pagination off
set confirm off
target extended-remote localhost:3333
printf "uwTick=%u\n", (unsigned int)uwTick
printf "I2C1 CR1=%08x CR2=%08x OAR1=%08x OAR2=%08x DR=%08x SR1=%08x SR2=%08x CCR=%08x TRISE=%08x\n", *(unsigned int *)0x40005400, *(unsigned int *)0x40005404, *(unsigned int *)0x40005408, *(unsigned int *)0x4000540C, *(unsigned int *)0x40005410, *(unsigned int *)0x40005414, *(unsigned int *)0x40005418, *(unsigned int *)0x4000541C, *(unsigned int *)0x40005420
printf "I2C2 CR1=%08x CR2=%08x OAR1=%08x OAR2=%08x DR=%08x SR1=%08x SR2=%08x CCR=%08x TRISE=%08x\n", *(unsigned int *)0x40005800, *(unsigned int *)0x40005804, *(unsigned int *)0x40005808, *(unsigned int *)0x4000580C, *(unsigned int *)0x40005810, *(unsigned int *)0x40005814, *(unsigned int *)0x40005818, *(unsigned int *)0x4000581C, *(unsigned int *)0x40005820
printf "GPIOB IDR=%08x ODR=%08x CRH=%08x\n", *(unsigned int *)0x40010C08, *(unsigned int *)0x40010C0C, *(unsigned int *)0x40010C04
printf "GPIOA IDR=%08x ODR=%08x CRL=%08x\n", *(unsigned int *)0x40010808, *(unsigned int *)0x4001080C, *(unsigned int *)0x40010800
printf "GPIOC IDR=%08x ODR=%08x\n", *(unsigned int *)0x40011008, *(unsigned int *)0x4001100C
printf "ADC1_SR=%08x DR=%08x CR2=%08x\n", *(unsigned int *)0x40012400, *(unsigned int *)0x4001244C, *(unsigned int *)0x40012408
detach
quit
