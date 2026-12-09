/**
 * @file    bsp_debug.h
 * @brief   USART1 调试串口（PA9-TX / PA10-RX，经板载 CH340G 转 USB）
 *
 * 原理图依据（第 3 页 USB 转串口部分）：
 *   USART1_TX -> PA9  -> CH340G RXD
 *   USART1_RX -> PA10 <- CH340G TXD
 *   电脑端枚举为 COM4，波特率 115200。
 */

#ifndef __BSP_DEBUG_H
#define __BSP_DEBUG_H

#include <stdio.h>
#include "stm32f10x.h"

void     Debug_USART_Init(uint32_t baud);
uint8_t  Debug_USART_ReceiveByte(void);
uint8_t  Debug_USART_ByteAvailable(void);

#endif /* __BSP_DEBUG_H */
