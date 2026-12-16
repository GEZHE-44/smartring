/**
 * @file    main.c
 * @brief   【程序 4 · FreeRTOS 版】按一次 K1 六色自动循环，再按一次关闭
 *          野火指南者 STM32F103VET6（原理图：野火_指南者原理图_2020-05-06.pdf）
 *
 * 现象（与原裸机版一致）：
 *   按一下 K1 -> 灯按 红 -> 绿 -> 蓝 -> 黄 -> 品红 -> 青 自动循环，每色 500ms
 *   再按一下 K1 -> 停止循环并熄灯
 *   再按 -> 从红重新开始循环
 *
 * 用 FreeRTOS 实现的方式：
 *   一个"按键任务" + 一个"彩灯任务"，二者用二值信号量 + 一个运行标志配合：
 *     KeyTask  : 每检出一次按下，就 xSemaphoreGive() 踢一下彩灯任务，
 *                同时翻转 s_running（开始 / 停止）
 *     RgbTask  : xSemaphoreTake() 等按键；s_running 为 0 时把灯关掉继续等，
 *                为 1 时按 vTaskDelayUntil 走严格 500ms 节拍换色
 *   要点：换色节拍用 vTaskDelayUntil 而不是 vTaskDelay，
 *   这样每 500ms 一步不会因为 printf 耗时而慢慢往后漂。
 *
 * 硬件依据：
 *   K1=PA0 按下接 3V3、4.7K 下拉 -> 下拉输入，按下读 1
 *   LED_R=PB5、LED_G=PB0、LED_B=PB1，共阳低电平点亮
 *   USART1：PA9-TX / PA10-RX -> CH340G -> 电脑 COM4，115200 8N1
 */

#include "stm32f10x.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "bsp_led.h"
#include "bsp_debug.h"
#include "bsp_key_rtos.h"
#include <stdio.h>

#define COLOR_STEP_MS       500U

#define TASK_STACK          ( configMINIMAL_STACK_SIZE )
#define PRIO_KEY            ( tskIDLE_PRIORITY + 3 )
#define PRIO_RGB            ( tskIDLE_PRIORITY + 2 )

/* 六色循环表：三原色在前，两两组合在后 */
static const uint16_t s_colorSeq[] =
{
    LED_RED,     /* 红 */
    LED_GREEN,   /* 绿 */
    LED_BLUE,    /* 蓝 */
    LED_YELLOW,  /* 黄 = 红+绿 */
    LED_MAGENTA, /* 品红 = 红+蓝 */
    LED_CYAN,    /* 青 = 绿+蓝 */
};
#define COLOR_NUM   ( sizeof( s_colorSeq ) / sizeof( s_colorSeq[ 0 ] ) )

static const char *s_colorName[] =
{
    "RED", "GREEN", "BLUE", "YELLOW", "MAGENTA", "CYAN"
};

static SemaphoreHandle_t s_keySem  = NULL;
static volatile uint8_t  s_running = 0U;    /* 0=停，1=循环中 */

static void App_TaskKey( void *pvParameters );
static void App_TaskRgb( void *pvParameters );

/**
 * @brief  把掩码翻译成三脚电平打印出来，方便对着原理图核对
 */
static void Print_Pins( uint16_t mask )
{
    printf( "  (PB5=%c PB0=%c PB1=%c)\r\n",
            ( mask & LED_RED_PIN )   ? '0' : '-',
            ( mask & LED_GREEN_PIN ) ? '0' : '-',
            ( mask & LED_BLUE_PIN )  ? '0' : '-' );
}

int main( void )
{
    NVIC_SetPriorityGrouping( 0 );
    SystemInit();
    LED_Init();
    Key_RTOS_Init();
    Debug_USART_Init( 115200 );

    LED_AllOff();

    /* 二值信号量：按键任务 give，彩灯任务 take */
    s_keySem = xSemaphoreCreateBinary();
    configASSERT( s_keySem != NULL );

    printf( "\r\n========================================\r\n" );
    printf( "  [Prog 4 / FreeRTOS] one key, 6-color auto cycle\r\n" );
    printf( "  press K1 once : RED->GREEN->BLUE->YELLOW->MAGENTA->CYAN loop\r\n" );
    printf( "  press K1 again: stop and turn off\r\n" );
    printf( "========================================\r\n" );

    xTaskCreate( App_TaskKey, "Key1", TASK_STACK, NULL, PRIO_KEY, NULL );
    xTaskCreate( App_TaskRgb, "Rgb",  TASK_STACK, NULL, PRIO_RGB, NULL );

    vTaskStartScheduler();

    for ( ;; )
    {
    }
}

/**
 * @brief  按键任务：每按一次翻转运行标志并通知彩灯任务
 */
static void App_TaskKey( void *pvParameters )
{
    ( void ) pvParameters;

    for ( ;; )
    {
        Key1_WaitPress();

        s_running = ( uint8_t ) !s_running;

        if ( s_running != 0U )
        {
            printf( "  K1 -> cycle START\r\n" );
        }
        else
        {
            printf( "  K1 -> cycle STOP\r\n" );
        }

        /* 叫醒可能在等信号的彩灯任务，让它立刻响应开关变化 */
        xSemaphoreGive( s_keySem );
    }
}

/**
 * @brief  彩灯任务：running 时严格 500ms 一步换色，停止时熄灯等下一次按键
 */
static void App_TaskRgb( void *pvParameters )
{
    TickType_t xLastWake;
    uint8_t    idx = 0U;
    uint8_t    wasRunning = 0U;

    ( void ) pvParameters;

    xLastWake = xTaskGetTickCount();

    for ( ;; )
    {
        if ( s_running == 0U )
        {
            if ( wasRunning != 0U )
            {
                LED_AllOff();
                wasRunning = 0U;
                idx = 0U;                       /* 下次从红重新开始 */
                xLastWake = xTaskGetTickCount();
            }
            /* 空闲时等按键通知，最多等一个换色周期，避免彻底睡死漏掉启动 */
            xSemaphoreTake( s_keySem, pdMS_TO_TICKS( COLOR_STEP_MS ) );
            continue;
        }

        LED_Set( s_colorSeq[ idx ] );
        printf( "  [%u/%u] %-8s ", ( unsigned ) ( idx + 1U ), ( unsigned ) COLOR_NUM, s_colorName[ idx ] );
        Print_Pins( s_colorSeq[ idx ] );

        wasRunning = 1U;
        idx = ( uint8_t ) ( ( idx + 1U ) % COLOR_NUM );

        /* 严格周期：不管打印花多久，下一色仍在整 500ms 边界出现 */
        vTaskDelayUntil( &xLastWake, pdMS_TO_TICKS( COLOR_STEP_MS ) );

        /* 若在这 500ms 内被按停，下一轮循环开头就会熄灯 */
        xSemaphoreTake( s_keySem, 0 );          /* 清掉可能残留的通知，避免多走一步 */
    }
}
