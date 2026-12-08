/**
 * @file    bsp_buzzer.c
 * @brief   板载有源蜂鸣器初始化（PA8）
 */

#include "bsp_buzzer.h"

/**
 * @brief  初始化蜂鸣器对应 GPIO 为推挽输出，并默认静音
 */
void Buzzer_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStruct;

    /* 1. 打开 GPIOA 时钟 */
    RCC_APB2PeriphClockCmd(BUZZ_GPIO_CLK, ENABLE);

    /* 2. 配置 PA8 为通用推挽输出，50MHz */
    GPIO_InitStruct.GPIO_Pin   = BUZZ_PIN;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_Out_PP;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(BUZZ_GPIO_PORT, &GPIO_InitStruct);

    /* 3. 高电平鸣响：输出低电平 = 静音，上电先关掉 */
    GPIO_ResetBits(BUZZ_GPIO_PORT, BUZZ_PIN);
}
