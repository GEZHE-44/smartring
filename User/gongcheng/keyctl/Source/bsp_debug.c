/**
 * @file    bsp_debug.c
 * @brief   USART1 初始化 + 重定向 printf 到串口
 */

#include <stdio.h>
#include <stdarg.h>
#include "bsp_debug.h"

/**
 * @brief  初始化 USART1：PA9 复用推挽输出，PA10 浮空输入
 */
void Debug_USART_Init(uint32_t baud)
{
    GPIO_InitTypeDef      GPIO_InitStruct;
    USART_InitTypeDef     USART_InitStruct;

    /* 1. 打开 GPIOA 与 USART1 时钟（USART1 在 APB2 上） */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_USART1, ENABLE);

    /* 2. PA9 -> USART1_TX，复用推挽输出 */
    GPIO_InitStruct.GPIO_Pin   = GPIO_Pin_9;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_AF_PP;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOA, &GPIO_InitStruct);

    /* 3. PA10 -> USART1_RX，浮空输入 */
    GPIO_InitStruct.GPIO_Pin  = GPIO_Pin_10;
    GPIO_InitStruct.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(GPIOA, &GPIO_InitStruct);

    /* 4. USART1 参数：8 数据位 / 1 停止位 / 无校验 / 收发使能 */
    USART_InitStruct.USART_BaudRate            = baud;
    USART_InitStruct.USART_WordLength          = USART_WordLength_8b;
    USART_InitStruct.USART_StopBits            = USART_StopBits_1;
    USART_InitStruct.USART_Parity              = USART_Parity_No;
    USART_InitStruct.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    USART_InitStruct.USART_Mode                = USART_Mode_Tx | USART_Mode_Rx;
    USART_Init(USART1, &USART_InitStruct);

    USART_Cmd(USART1, ENABLE);
}

/**
 * @brief  轮询发送一个字节
 */
static void Debug_USART_SendByte(uint8_t data)
{
    while (USART_GetFlagStatus(USART1, USART_FLAG_TXE) == RESET) {}
    USART_SendData(USART1, data);
    while (USART_GetFlagStatus(USART1, USART_FLAG_TC) == RESET) {}
}

uint8_t Debug_USART_ByteAvailable(void)
{
    return (USART_GetFlagStatus(USART1, USART_FLAG_RXNE) == SET) ? 1 : 0;
}

uint8_t Debug_USART_ReceiveByte(void)
{
    while (USART_GetFlagStatus(USART1, USART_FLAG_RXNE) == RESET) {}
    return (uint8_t)USART_ReceiveData(USART1);
}

/* ---- 把 printf 重定向到 USART1（Keil MDK 的 MicroLIB 走这条路径） ---- */

struct __FILE { int dummy; };
FILE __stdout;

void _sys_exit(int x) { (void)x; while (1) {} }
void _ttywrch(int ch) { Debug_USART_SendByte((uint8_t)ch); }

int fputc(int ch, FILE *f)
{
    (void)f;
    Debug_USART_SendByte((uint8_t)ch);
    return ch;
}
