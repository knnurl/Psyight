/* Interrupt handlers. Priorities: DMA2 stream 2 (end of an LED frame) at 1, USART3 (the console)
 * at 14, SysTick at 15. */
#include "board.h"
#include "ws2812.h"

/* Faults: pass the stacked frame (main or process stack, by bit 2 of the exception return value)
 * to fault_capture (fault.c), which records it and resets. */
__attribute__((naked)) void HardFault_Handler(void) {
    __asm volatile("tst lr, #4\n"
                   "ite eq\n"
                   "mrseq r0, msp\n"
                   "mrsne r0, psp\n"
                   "b fault_capture\n");
}

void NMI_Handler(void) __attribute__((alias("HardFault_Handler")));
void MemManage_Handler(void) __attribute__((alias("HardFault_Handler")));
void BusFault_Handler(void) __attribute__((alias("HardFault_Handler")));
void UsageFault_Handler(void) __attribute__((alias("HardFault_Handler")));

void SysTick_Handler(void) { HAL_IncTick(); }

void DMA2_Stream2_IRQHandler(void) { ws2812_dma_irq(); }

/* USART3 (the console) is in board.c, with the console: the strip tests link it without this. */
