/**
 * @file    main.c
 * @brief   【程序 3 · FreeRTOS 版】上电灯亮+蜂鸣器长响，K1 控灯、K2 控蜂鸣器
 *          野火指南者 STM32F103VET6（原理图：野火_指南者原理图_2020-05-06.pdf）
 *
 * 现象（与原裸机版一致）：
 *   打开板子电源后 -> LED 亮、蜂鸣器长响
 *   按 K1(PA0)     -> LED 在亮/灭之间切换
 *   按 K2(PC13)    -> 蜂鸣器在响/停之间切换
 *
 * 用 FreeRTOS 实现的方式（比裸机版更"像操作系统"）：
 *   拆成 4 个任务，用事件标志组 event group 做一对多同步：
 *     App_TaskKey1   高优先级，只负责等 K1 按下 -> xEventGroupSetBits(EV_K1)
 *     App_TaskKey2   高优先级，只负责等 K2 按下 -> xEventGroupSetBits(EV_K2)
 *     App_TaskLed    阻塞在 xEventGroupWaitBits(EV_K1)，收到才翻转灯
 *     App_TaskBuzz   阻塞在 xEventGroupWaitBits(EV_K2)，收到才翻转蜂鸣器
 *   按键任务与执行任务完全解耦：以后加"长按调亮度"之类功能，
 *   再挂一个任务等同一组事件即可，不用改按键代码。
 *   裸机版是在主循环里轮询 + 阻塞等松手；本版按键任务在等键时整个挂起，
 *   灯/蜂鸣器任务在没有事件时被内核从就绪列表摘掉，完全不耗 CPU。
 *
 * 硬件依据：
 *   K1=PA0、K2=PC13，按下接 3V3、平时 4.7K 下拉 -> 下拉输入，按下读 1
 *   LED_R=PB5、LED_G=PB0、LED_B=PB1，共阳低电平点亮
 *   BEEP=PA8，高电平鸣响
 *   USART1：PA9-TX / PA10-RX -> CH340G -> 电脑 COM4，115200 8N1
 */

#include "stm32f10x.h"
#include "FreeRTOS.h"
#include "task.h"
#include "event_groups.h"
#include "bsp_led.h"
#include "bsp_buzzer.h"
#include "bsp_debug.h"
#include "bsp_key_rtos.h"
#include <stdio.h>

/* 事件位定义 */
#define EV_K1_PRESSED       ( EventBits_t ) 0x01U
#define EV_K2_PRESSED       ( EventBits_t ) 0x02U

/* 灯/蜂鸣器初始状态：上电即"灯亮 + 长响"（原题目要求） */
#define LED_START_ON        1
#define BUZZ_START_ON       1

#define TASK_STACK          ( configMINIMAL_STACK_SIZE )
#define PRIO_KEY            ( tskIDLE_PRIORITY + 3 )
#define PRIO_ACT            ( tskIDLE_PRIORITY + 2 )

static EventGroupHandle_t s_evGroup = NULL;
static uint8_t            s_ledOn   = LED_START_ON;
static uint8_t            s_buzzOn  = BUZZ_START_ON;

static void App_TaskKey1( void *pvParameters );
static void App_TaskKey2( void *pvParameters );
static void App_TaskLed( void *pvParameters );
static void App_TaskBuzz( void *pvParameters );

int main( void )
{
    NVIC_SetPriorityGrouping( 0 );
    SystemInit();
    LED_Init();
    Buzzer_Init();
    Key_RTOS_Init();
    Debug_USART_Init( 115200 );

    /* 题目要求：打开板子开关后 LED 亮、蜂鸣器长响 */
    s_ledOn  = LED_START_ON;
    s_buzzOn = BUZZ_START_ON;
    LED_ON();
    BUZZ_ON();

    /* 先建事件组，再建任务，避免任务里拿到 NULL 句柄 */
    s_evGroup = xEventGroupCreate();
    configASSERT( s_evGroup != NULL );

    printf( "\r\n========================================\r\n" );
    printf( "  [Prog 3 / FreeRTOS] event-group key control\r\n" );
    printf( "  power on : LED on  +  buzzer long beep\r\n" );
    printf( "  K1 (PA0) : toggle LED\r\n" );
    printf( "  K2 (PC13): toggle buzzer\r\n" );
    printf( "  4 tasks + 1 event group, tasks block instead of polling\r\n" );
    printf( "========================================\r\n" );

    xTaskCreate( App_TaskKey1, "Key1",  TASK_STACK, NULL, PRIO_KEY, NULL );
    xTaskCreate( App_TaskKey2, "Key2",  TASK_STACK, NULL, PRIO_KEY, NULL );
    xTaskCreate( App_TaskLed,  "Led",   TASK_STACK, NULL, PRIO_ACT, NULL );
    xTaskCreate( App_TaskBuzz,  "Buzzer", TASK_STACK, NULL, PRIO_ACT, NULL );

    vTaskStartScheduler();

    for ( ;; )
    {
    }
}

/**
 * @brief  K1 监测任务：等一次按下事件，置位 EV_K1_PRESSED
 */
static void App_TaskKey1( void *pvParameters )
{
    ( void ) pvParameters;

    for ( ;; )
    {
        Key1_WaitPress();                       /* 内部 vTaskDelay 消抖，挂起时不占 CPU */
        xEventGroupSetBits( s_evGroup, EV_K1_PRESSED );
    }
}

/**
 * @brief  K2 监测任务：等一次按下事件，置位 EV_K2_PRESSED
 */
static void App_TaskKey2( void *pvParameters )
{
    ( void ) pvParameters;

    for ( ;; )
    {
        Key2_WaitPress();
        xEventGroupSetBits( s_evGroup, EV_K2_PRESSED );
    }
}

/**
 * @brief  灯执行任务：阻塞等 K1 事件，收到后翻转 LED 状态
 * @note   xEventGroupWaitBits 最后参数 pdTRUE = 清除位，
 *         这样同一个事件不会把下一个任务也叫醒第二次。
 */
static void App_TaskLed( void *pvParameters )
{
    EventBits_t uBits;

    ( void ) pvParameters;

    for ( ;; )
    {
        uBits = xEventGroupWaitBits( s_evGroup,
                                     EV_K1_PRESSED,
                                     pdTRUE,                 /* 退出前清位 */
                                     pdFALSE,                /* 任一位置起即返回 */
                                     portMAX_DELAY );        /* 一直等，不超时 */

        if ( ( uBits & EV_K1_PRESSED ) != 0U )
        {
            s_ledOn = ( uint8_t ) !s_ledOn;
            if ( s_ledOn != 0U )
            {
                LED_ON();
            }
            else
            {
                LED_AllOff();
            }
            printf( "  K1 -> LED %s\r\n", ( s_ledOn != 0U ) ? "ON " : "OFF" );
        }
    }
}

/**
 * @brief  蜂鸣器执行任务：阻塞等 K2 事件，收到后翻转鸣响状态
 */
static void App_TaskBuzz( void *pvParameters )
{
    EventBits_t uBits;

    ( void ) pvParameters;

    for ( ;; )
    {
        uBits = xEventGroupWaitBits( s_evGroup,
                                     EV_K2_PRESSED,
                                     pdTRUE,
                                     pdFALSE,
                                     portMAX_DELAY );

        if ( ( uBits & EV_K2_PRESSED ) != 0U )
        {
            s_buzzOn = ( uint8_t ) !s_buzzOn;
            if ( s_buzzOn != 0U )
            {
                BUZZ_ON();
            }
            else
            {
                BUZZ_OFF();
            }
            printf( "  K2 -> BUZZER %s\r\n", ( s_buzzOn != 0U ) ? "ON " : "OFF" );
        }
    }
}
