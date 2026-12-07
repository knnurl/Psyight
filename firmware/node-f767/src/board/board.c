#include "board.h"

#include <stdio.h>
#include <unistd.h>

#define CONSOLE_BYTES 4096u
#define STACK_WINDOW_WORDS (64u * 1024u / 4u)
#define STACK_PAINT 0xC5C5C5C5u

UART_HandleTypeDef g_uart3;
static IWDG_HandleTypeDef s_iwdg;
static bool s_watchdog_reset;
/* The console queue: _write adds at the head, the interrupt takes from the tail. */
static uint8_t s_console[CONSOLE_BYTES];
static volatile uint32_t s_console_head;
static volatile uint32_t s_console_tail;
static uint32_t s_console_dropped;
static uint32_t *s_stack_floor;
static uint32_t *s_stack_top;

static void clock_init(void) {
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    osc.HSEState = RCC_HSE_BYPASS; /* 8 MHz from the ST-LINK's MCO, not a crystal. */
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM = 4;             /* 2 MHz into the VCO. */
    osc.PLL.PLLN = 216;           /* 432 MHz VCO. */
    osc.PLL.PLLP = RCC_PLLP_DIV2; /* 216 MHz SYSCLK. */
    osc.PLL.PLLQ = 9;             /* 48 MHz. */
    osc.PLL.PLLR = 2;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        board_error("oscillator");
    }
    if (HAL_PWREx_EnableOverDrive() != HAL_OK) { /* Needed above 180 MHz. */
        board_error("over-drive");
    }
    clk.ClockType =
        RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV4; /* 54 MHz. */
    clk.APB2CLKDivider = RCC_HCLK_DIV2; /* 108 MHz; its timers run at 216 MHz. */
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_7) != HAL_OK) {
        board_error("clock");
    }
}

static void led_init(void) {
    __HAL_RCC_GPIOB_CLK_ENABLE();
    GPIO_InitTypeDef g = {0};
    g.Pin = GPIO_PIN_0 | GPIO_PIN_7 | GPIO_PIN_14;
    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOB, &g);
}

static void uart_init(void) {
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_USART3_CLK_ENABLE();
    GPIO_InitTypeDef g = {0};
    g.Pin = GPIO_PIN_8 | GPIO_PIN_9;
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_PULLUP;
    g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    g.Alternate = GPIO_AF7_USART3;
    HAL_GPIO_Init(GPIOD, &g);
    g_uart3.Instance = USART3;
    g_uart3.Init.BaudRate = 115200;
    g_uart3.Init.WordLength = UART_WORDLENGTH_8B;
    g_uart3.Init.StopBits = UART_STOPBITS_1;
    g_uart3.Init.Parity = UART_PARITY_NONE;
    g_uart3.Init.Mode = UART_MODE_TX_RX;
    g_uart3.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    g_uart3.Init.OverSampling = UART_OVERSAMPLING_16;
    HAL_UART_Init(&g_uart3);
    HAL_NVIC_SetPriority(USART3_IRQn, 14, 0); /* Below the LED DMA (1); above SysTick (15). */
    HAL_NVIC_EnableIRQ(USART3_IRQn);
}

void board_console_write(const char *data, size_t length) {
    uint32_t head = s_console_head;
    for (size_t i = 0; i < length; ++i) {
        const uint32_t next = (head + 1u) % CONSOLE_BYTES;
        if (next == s_console_tail) {
            ++s_console_dropped;
            continue;
        }
        s_console[head] = (uint8_t)data[i];
        head = next;
    }
    s_console_head = head;
    USART3->CR1 |= USART_CR1_TXEIE; /* The interrupt sends it, and turns itself off when done. */
}

void USART3_IRQHandler(void) { board_console_irq(); }

void board_console_irq(void) {
    uint32_t tail = s_console_tail;
    while ((USART3->ISR & USART_ISR_TXE) != 0u && tail != s_console_head) {
        USART3->TDR = s_console[tail];
        tail = (tail + 1u) % CONSOLE_BYTES;
    }
    s_console_tail = tail;
    if (tail == s_console_head) {
        USART3->CR1 &= ~USART_CR1_TXEIE;
    }
}

void board_console_flush(void) {
    fflush(stdout);
    USART3->CR1 &= ~USART_CR1_TXEIE; /* Sent from here on, by polling. */
    while (s_console_tail != s_console_head) {
        while ((USART3->ISR & USART_ISR_TXE) == 0u) {
        }
        USART3->TDR = s_console[s_console_tail];
        s_console_tail = (s_console_tail + 1u) % CONSOLE_BYTES;
    }
    while ((USART3->ISR & USART_ISR_TC) == 0u) {
    }
}

uint32_t board_console_dropped(void) { return s_console_dropped; }

void board_stack_paint(void) {
    uint32_t *sp = (uint32_t *)__get_MSP();
    s_stack_top = sp - 64; /* Clear of this function's own frame. */
    s_stack_floor = s_stack_top - STACK_WINDOW_WORDS;
    for (uint32_t *p = s_stack_floor; p < s_stack_top; ++p) {
        *p = STACK_PAINT;
    }
}

uint32_t board_stack_untouched(void) {
    const uint32_t *p = s_stack_floor;
    while (p != NULL && p < s_stack_top && *p == STACK_PAINT) {
        ++p;
    }
    return (uint32_t)(p - s_stack_floor) * 4u;
}

uint32_t board_libc_heap_bytes(void) {
    extern char end; /* The linker script's start of the heap. */
    return (uint32_t)((char *)sbrk(0) - &end);
}

void board_init(void) {
    SCB_EnableICache(); /* D-cache deliberately off (see board.h). */
    HAL_Init();         /* SysTick at 1 kHz, NVIC priority grouping, flash prefetch and ART. */
    clock_init();
    led_init();
    uart_init();
    /* DWT cycle counter for microsecond timing (the WS2812 reset gap). */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->LAR = 0xC5ACCE55; /* Unlock the DWT on the M7. */
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    s_watchdog_reset = __HAL_RCC_GET_FLAG(RCC_FLAG_IWDGRST) != 0;
    __HAL_RCC_CLEAR_RESET_FLAGS();
}

void board_led(board_led_id led, bool on) {
    static const uint16_t pins[] = {GPIO_PIN_0, GPIO_PIN_7, GPIO_PIN_14};
    HAL_GPIO_WritePin(GPIOB, pins[led], on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

void board_led_toggle(board_led_id led) {
    static const uint16_t pins[] = {GPIO_PIN_0, GPIO_PIN_7, GPIO_PIN_14};
    HAL_GPIO_TogglePin(GPIOB, pins[led]);
}

void board_watchdog_start(uint32_t timeout_ms) {
    /* LSI ~32 kHz / 64 = 500 Hz: 2 ms per count, 12-bit reload (up to ~8 s). LSI varies by
     * about +-10%, so keep a margin over the longest main-loop stall. */
    s_iwdg.Instance = IWDG;
    s_iwdg.Init.Prescaler = IWDG_PRESCALER_64;
    uint32_t reload = timeout_ms / 2u;
    s_iwdg.Init.Reload = reload > 0xFFFu ? 0xFFFu : reload;
    s_iwdg.Init.Window = IWDG_WINDOW_DISABLE;
    HAL_IWDG_Init(&s_iwdg);
}

void board_watchdog_kick(void) {
    if (s_iwdg.Instance != NULL) {
        HAL_IWDG_Refresh(&s_iwdg);
    }
}

bool board_reset_by_watchdog(void) { return s_watchdog_reset; }

void board_mac_address(uint8_t mac[6]) {
    /* Locally administered unicast (02:...), the rest a hash of the 96-bit unique ID, so each
     * board keeps the same address across firmware updates. */
    const uint32_t *uid = (const uint32_t *)UID_BASE;
    uint32_t h = 2166136261u; /* FNV-1a. */
    for (int i = 0; i < 3; ++i) {
        for (int b = 0; b < 4; ++b) {
            h = (h ^ ((uid[i] >> (8 * b)) & 0xFFu)) * 16777619u;
        }
    }
    mac[0] = 0x02;
    mac[1] = 0x50; /* 'P' */
    mac[2] = (uint8_t)(h >> 24);
    mac[3] = (uint8_t)(h >> 16);
    mac[4] = (uint8_t)(h >> 8);
    mac[5] = (uint8_t)h;
}

uint32_t board_cycles(void) { return DWT->CYCCNT; }

void board_error(const char *what) {
    printf("fatal: %s\r\n", what);
    board_console_flush();
    __disable_irq();
    board_led(LED_RED, true);
    for (;;) {
        /* The watchdog, if started, resets the node. */
    }
}
