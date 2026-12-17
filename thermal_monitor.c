/*
 * RTOS thermal monitor, STM32F412ZG (Nucleo-144), Keil RTX5, 16 MHz HSI
 *
 * Sensor  : AO -> PA0, VCC -> 3V3, GND -> GND
 * Display : a=PA12 b=PA11 c=PA5 d=PA6 e=PB12 f=PA7 g=PB11 (common anode)
 * Fan PWM : on-board green LED, PB0 (brightness = fan speed)
 * Alarm   : on-board red LED, PB14
 * Console : ST-Link virtual COM port (USART3 PD8/PD9), 115200 8N1
 * Command : L32 + Enter  sets the alarm limit to 32 C
 */

#include <stm32f4xx.h>
#include <math.h>
#include <stdio.h>
#include "cmsis_os2.h"

#define ADC_ROOM   3439.0f   /* adc reading at room temperature */
#define T_ROOM     25.0f     /* actual room temperature */
#define BETA       3950.0f
#define SAMPLES    32        /* 32 samples at 320 Hz = one block per 100 ms */
#define PWM_TOP    639       /* 25 kHz */

static volatile uint16_t adc_buf[SAMPLES];
static volatile int temp_x10 = 250;     /* temperature * 10 */
static volatile int limit_c = 35;
static volatile int fan_pct = 0;

static osMessageQueueId_t adcQueue, rxQueue;
static osMutexId_t uartMutex;

static const uint16_t segA[10] = {0x18E0, 0x0820, 0x1840, 0x1860, 0x08A0,
                                  0x10E0, 0x10E0, 0x1820, 0x18E0, 0x18E0};
static const uint16_t segB[10] = {0x1000, 0x0000, 0x1800, 0x0800, 0x0800,
                                  0x0800, 0x1800, 0x0000, 0x1800, 0x0800};

/* ---------- interrupts ---------- */
void DMA2_Stream0_IRQHandler(void)
{
    if (DMA2->LISR & (1u << 5)) {            /* transfer complete */
        DMA2->LIFCR = (1u << 5);
        uint32_t sum = 0;
        for (int i = 0; i < SAMPLES; i++)
            sum += adc_buf[i];
        uint16_t avg = sum / SAMPLES;
        osMessageQueuePut(adcQueue, &avg, 0, 0);
    }
}

void USART3_IRQHandler(void)
{
    if (USART3->SR & ((1u << 5) | (1u << 3))) {   /* RXNE or overrun */
        char c = USART3->DR;
        osMessageQueuePut(rxQueue, &c, 0, 0);
    }
}

/* ---------- helpers ---------- */
static void uart_print(const char *s)
{
    osMutexAcquire(uartMutex, osWaitForever);
    while (*s) {
        while (!(USART3->SR & (1u << 7)));   /* TXE */
        USART3->DR = *s++;
    }
    osMutexRelease(uartMutex);
}

static void show(uint32_t a, uint32_t b)     /* common anode: LOW = ON */
{
    GPIOA->BSRR = (a << 16) | (~a & 0x18E0);
    GPIOB->BSRR = (b << 16) | (~b & 0x1800);
}

/* ---------- tasks ---------- */
static void controlTask(void *arg)
{
    uint16_t adc;
    while (1) {
        osMessageQueueGet(adcQueue, &adc, NULL, osWaitForever);

        if (adc > 0 && adc < 4095) {
            float ratio = (adc / (4095.0f - adc)) /
                          (ADC_ROOM / (4095.0f - ADC_ROOM));
            /* use -logf(ratio) if temperature moves the wrong way */
            float t = 1.0f / (1.0f / (T_ROOM + 273.15f) + logf(ratio) / BETA) - 273.15f;
            temp_x10 = (int)(t * 10.0f);

            /* fan: off below limit-5, then 40 % rising to 100 % at limit+5 */
            float over = t - (limit_c - 5);
            int duty = (over < 0.0f) ? 0 : 40 + (int)(over * 6.0f);
            if (duty > 100) duty = 100;
            fan_pct = duty;
        } else {
            fan_pct = 100;                   /* sensor fault: fail safe */
        }
        TIM3->CCR3 = (PWM_TOP + 1) * fan_pct / 100;

        IWDG->KR = 0xAAAA;   /* fed only while sampling and control are alive */
    }
}

static void alarmTask(void *arg)
{
    while (1) {
        if (temp_x10 >= limit_c * 10)
            GPIOB->ODR ^= (1u << 14);
        else
            GPIOB->BSRR = (1u << (14 + 16));
        osDelay(200);
    }
}

static void displayTask(void *arg)
{
    while (1) {
        int t = temp_x10 / 10;
        if (t < 0) t = 0;
        if (t > 99) t = 99;

        show(segA[t / 10], segB[t / 10]);  osDelay(800);
        show(0, 0);                        osDelay(200);
        show(segA[t % 10], segB[t % 10]);  osDelay(800);
        show(0, 0);                        osDelay(1200);
    }
}

static void consoleTask(void *arg)
{
    char c, out[64];
    int value = 0, typing = 0;
    uint32_t last = osKernelGetTickCount();

    uart_print("\r\nThermal monitor ready. L<temp> sets limit.\r\n");

    while (1) {
        if (osMessageQueueGet(rxQueue, &c, NULL, 100) == osOK) {
            if (c == 'L' || c == 'l') {
                typing = 1;
                value = 0;
            } else if (typing && c >= '0' && c <= '9' && value < 100) {
                value = value * 10 + (c - '0');
            } else if (c == '\r' || c == '\n') {
                if (typing && value > 0 && value < 100) {
                    limit_c = value;
                    uart_print("Limit updated\r\n");
                }
                typing = 0;
            }
        }

        if (osKernelGetTickCount() - last >= 1000) {   /* log every 1 s */
            last = osKernelGetTickCount();
            int t = temp_x10;
            if (t < 0) t = 0;
            snprintf(out, sizeof out, "T=%d.%d C  limit=%d  fan=%d%%\r\n",
                     t / 10, t % 10, limit_c, fan_pct);
            uart_print(out);
        }
    }
}

/* ---------- hardware setup ---------- */
static void hw_init(void)
{
    RCC->AHB1ENR |= (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 22);
    RCC->APB1ENR |= (1u << 0) | (1u << 1) | (1u << 18);   /* TIM2, TIM3, USART3 */
    RCC->APB2ENR |= (1u << 8);                            /* ADC1 */

    /* segments, alarm LED, analog input */
    GPIOA->MODER = (GPIOA->MODER & ~0x03C0FC00u) | 0x01405403u;
    GPIOB->MODER = (GPIOB->MODER & ~0x33C00000u) | 0x11400000u;
    show(0, 0);

    /* PB0 (green LED) = TIM3_CH3 (AF2) */
    GPIOB->MODER = (GPIOB->MODER & ~3u) | 2u;
    GPIOB->AFR[0] = (GPIOB->AFR[0] & ~0xFu) | 2u;
    TIM3->PSC = 0;
    TIM3->ARR = PWM_TOP;
    TIM3->CCR3 = 0;
    TIM3->CCMR2 = 0x68;
    TIM3->CCER = (1u << 8);
    TIM3->CR1 = 1;

    /* PD8 TX, PD9 RX (AF7) */
    GPIOD->MODER = (GPIOD->MODER & ~(0xFu << 16)) | (0xAu << 16);
    GPIOD->AFR[1] = (GPIOD->AFR[1] & ~0xFFu) | 0x77u;
    USART3->BRR = 139;                                   /* 115200 at 16 MHz */
    USART3->CR1 = (1u << 13) | (1u << 5) | (1u << 3) | (1u << 2);

    /* DMA2 stream 0, channel 0: ADC1 -> adc_buf, circular */
    DMA2_Stream0->CR = 0;
    while (DMA2_Stream0->CR & 1u);
    DMA2_Stream0->PAR = (uint32_t)&ADC1->DR;
    DMA2_Stream0->M0AR = (uint32_t)adc_buf;
    DMA2_Stream0->NDTR = SAMPLES;
    DMA2_Stream0->CR = (1u << 13) | (1u << 11) | (1u << 10) | (1u << 8) | (1u << 4);
    DMA2_Stream0->CR |= 1u;

    /* ADC1 channel 0, triggered by TIM2 TRGO, DMA on */
    ADC1->SMPR2 = 7;
    ADC1->SQR3 = 0;
    ADC1->CR2 = (1u << 28) | (6u << 24) | (1u << 9) | (1u << 8) | 1u;

    /* TIM2: 320 Hz sample trigger */
    TIM2->PSC = 15;
    TIM2->ARR = 3124;
    TIM2->CR2 = (2u << 4);                               /* TRGO on update */
}

int main(void)
{
    static const osThreadAttr_t controlAttr = { .stack_size = 1024, .priority = osPriorityAboveNormal };
    static const osThreadAttr_t alarmAttr   = { .stack_size = 512,  .priority = osPriorityNormal };
    static const osThreadAttr_t consoleAttr = { .stack_size = 1024, .priority = osPriorityNormal };
    static const osThreadAttr_t displayAttr = { .stack_size = 512,  .priority = osPriorityBelowNormal };

    SystemCoreClockUpdate();
    osKernelInitialize();

    adcQueue  = osMessageQueueNew(4, sizeof(uint16_t), NULL);
    rxQueue   = osMessageQueueNew(32, sizeof(char), NULL);
    uartMutex = osMutexNew(NULL);

    hw_init();

    osThreadNew(controlTask, NULL, &controlAttr);
    osThreadNew(alarmTask, NULL, &alarmAttr);
    osThreadNew(consoleTask, NULL, &consoleAttr);
    osThreadNew(displayTask, NULL, &displayAttr);

    /* watchdog: about 2 s, paused while the debugger halts the core */
    DBGMCU->APB1FZ |= (1u << 12);
    IWDG->KR = 0xCCCC;
    IWDG->KR = 0x5555;
    IWDG->PR = 3;
    IWDG->RLR = 2000;
    while (IWDG->SR);
    IWDG->KR = 0xAAAA;

    NVIC_EnableIRQ(DMA2_Stream0_IRQn);
    NVIC_EnableIRQ(USART3_IRQn);
    TIM2->CR1 = 1;            /* start sampling */

    osKernelStart();
    while (1);
}
