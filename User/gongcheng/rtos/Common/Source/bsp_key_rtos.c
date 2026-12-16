/**
 * @file    bsp_key_rtos.c
 * @brief   K1/K2 按键的 FreeRTOS 版实现（vTaskDelay 消抖，不占用 SysTick）
 */

#include "FreeRTOS.h"
#include "task.h"
#include "bsp_key_rtos.h"

/**
 * @brief  初始化 K1(PA0) / K2(PC13) 为下拉输入
 */
void Key_RTOS_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStruct;

    RCC_APB2PeriphClockCmd(KEY1_GPIO_CLK | KEY2_GPIO_CLK, ENABLE);

    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_IPD;    /* 下拉：未按=0，按下=1 */
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;

    GPIO_InitStruct.GPIO_Pin = KEY1_PIN;
    GPIO_Init(KEY1_GPIO_PORT, &GPIO_InitStruct);

    GPIO_InitStruct.GPIO_Pin = KEY2_PIN;
    GPIO_Init(KEY2_GPIO_PORT, &GPIO_InitStruct);
}

uint8_t Key1_ReadLevel(void)
{
    return GPIO_ReadInputDataBit(KEY1_GPIO_PORT, KEY1_PIN) ? 1U : 0U;
}

uint8_t Key2_ReadLevel(void)
{
    return GPIO_ReadInputDataBit(KEY2_GPIO_PORT, KEY2_PIN) ? 1U : 0U;
}

/**
 * @brief  通用一次按下检测：消抖 + 松手锁
 * @param  read_level 读取该键电平的函数
 */
static uint8_t Key_WaitPress(uint8_t (*read_level)(void))
{
    for ( ;; )
    {
        if (read_level() == 1U)
        {
            vTaskDelay(pdMS_TO_TICKS(20));         /* 20ms 消抖，期间任务挂起 */
            if (read_level() == 1U)
            {
                while (read_level() == 1U)         /* 等松手，保证按一次只算一次 */
                {
                    vTaskDelay(pdMS_TO_TICKS(10));
                }
                return 1U;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));             /* 无按键时让出 CPU */
    }
}

uint8_t Key1_WaitPress(void)
{
    return Key_WaitPress(Key1_ReadLevel);
}

uint8_t Key2_WaitPress(void)
{
    return Key_WaitPress(Key2_ReadLevel);
}
