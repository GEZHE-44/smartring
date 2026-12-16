/**
 * @file    main.c
 * @brief   【程序 2 · FreeRTOS 版】板载 LED 三原色依次亮，然后两两组合
 *          野火指南者 STM32F103VET6（原理图：野火_指南者原理图_2020-05-06.pdf）
 *
 * 一轮完整现象（与原裸机版一致）：
 *   第一阶段（三原色依次亮）：红 -> 绿 -> 蓝
 *   第二阶段（两两组合）：    黄(红+绿) -> 品红(红+蓝) -> 青(绿+蓝)
 *   每步 500ms，步间隔 150ms 熄灯，阶段间 300ms，轮次间 600ms，无限循环。
 *
 * 用 FreeRTOS 实现的方式：
 *   一个"颜色序列"任务 + 一张 const 颜色表驱动，把原来重复的 6 次
 *   Step() 调用改成查表循环；延时全部用 vTaskDelay()，
 *   SysTick 归内核做节拍，不再自己配。
 *   另加一个低优先级"空闲统计"任务，演示多任务并存：
 *   它只在颜色任务让出 CPU 时才运行，打印剩余堆与栈高水位。
 *
 * 硬件依据：
 *   LED_R=PB5(R26 470R)、LED_G=PB0(R24 330R)、LED_B=PB1(R44 100R)，共阳低电平点亮
 *   USART1：PA9-TX / PA10-RX -> CH340G -> 电脑 COM4，115200 8N1
 */

#include "stm32f10x.h"
#include "FreeRTOS.h"
#include "task.h"
#include "bsp_led.h"
#include "bsp_debug.h"
#include <stdio.h>

#define STEP_HOLD_MS        500U    /* 每个颜色停留 */
#define STEP_GAP_MS         150U    /* 颜色之间熄灯 */
#define PHASE_GAP_MS        300U    /* 阶段分隔 */
#define ROUND_GAP_MS        600U    /* 轮次分隔 */

#define TASK_COLOR_STACK    ( configMINIMAL_STACK_SIZE )
#define TASK_STAT_STACK     ( configMINIMAL_STACK_SIZE )
#define TASK_COLOR_PRIO     ( tskIDLE_PRIORITY + 2 )
#define TASK_STAT_PRIO      ( tskIDLE_PRIORITY + 0 )

/* 一步：颜色掩码 + 串口显示名 */
typedef struct
{
    uint16_t    mask;
    const char *name;
} ColorStep;

/* 第一阶段：三原色 */
static const ColorStep s_phase1[] =
{
    { LED_RED,   "RED"          },
    { LED_GREEN, "GREEN"        },
    { LED_BLUE,  "BLUE"         },
};

/* 第二阶段：两两组合 */
static const ColorStep s_phase2[] =
{
    { LED_YELLOW,  "YELLOW(R+G)"  },
    { LED_MAGENTA, "MAGENTA(R+B)" },
    { LED_CYAN,    "CYAN(G+B)"    },
};

static void App_TaskColor( void *pvParameters );
static void App_TaskStat( void *pvParameters );

/**
 * @brief  点亮一步：亮 hold -> 灭 gap，并打印当前颜色与三脚电平
 */
static void Step( const ColorStep *pStep, uint32_t hold_ms )
{
    uint16_t c = pStep->mask;

    LED_Set( c );
    printf( "  %-14s on  (PB5=%c PB0=%c PB1=%c)\r\n",
            pStep->name,
            ( c & LED_RED_PIN )   ? '0' : '-',
            ( c & LED_GREEN_PIN ) ? '0' : '-',
            ( c & LED_BLUE_PIN )  ? '0' : '-' );

    vTaskDelay( pdMS_TO_TICKS( hold_ms ) );
    LED_AllOff();
    vTaskDelay( pdMS_TO_TICKS( STEP_GAP_MS ) );
}

/**
 * @brief  按表跑完一个阶段
 */
static void Run_Phase( const ColorStep *pTab, uint8_t num, uint32_t hold_ms )
{
    uint8_t i;

    for ( i = 0U; i < num; i++ )
    {
        Step( &pTab[ i ], hold_ms );
    }
}

int main( void )
{
    NVIC_SetPriorityGrouping( 0 );
    SystemInit();
    LED_Init();
    Debug_USART_Init( 115200 );

    /* 注意：这里的"三色全亮 300ms"必须放进任务里做。
       vTaskDelay() 依赖内核推进节拍，而节拍从 vTaskStartScheduler() 之后才开始，
       在 main() 里挂起会让程序永远停在那一行，表现为上电无反应。 */

    printf( "\r\n========================================\r\n" );
    printf( "  [Prog 2 / FreeRTOS] RGB LED table-driven sequence\r\n" );
    printf( "  Phase 1: R -> G -> B      Phase 2: YELLOW, MAGENTA, CYAN\r\n" );
    printf( "========================================\r\n" );

    xTaskCreate( App_TaskColor, "Color", TASK_COLOR_STACK, NULL, TASK_COLOR_PRIO, NULL );
    xTaskCreate( App_TaskStat,  "Stat",  TASK_STAT_STACK,  NULL, TASK_STAT_PRIO,  NULL );

    vTaskStartScheduler();

    for ( ;; )
    {
    }
}

/**
 * @brief  颜色序列任务：两阶段交替，无限循环
 */
static void App_TaskColor( void *pvParameters )
{
    uint32_t round = 0U;

    ( void ) pvParameters;

    /* 上电指示：三色全亮一下再熄灭（在任务上下文，延时安全） */
    LED_ON();
    vTaskDelay( pdMS_TO_TICKS( 300 ) );
    LED_AllOff();
    vTaskDelay( pdMS_TO_TICKS( 300 ) );

    for ( ;; )
    {
        round++;
        printf( "\r\n[round %u][Phase 1] three primaries\r\n", ( unsigned ) round );
        Run_Phase( s_phase1, ( uint8_t ) ( sizeof( s_phase1 ) / sizeof( s_phase1[ 0 ] ) ), STEP_HOLD_MS );

        vTaskDelay( pdMS_TO_TICKS( PHASE_GAP_MS ) );   /* 阶段分隔 */

        printf( "[round %u][Phase 2] two-color mixes\r\n", ( unsigned ) round );
        Run_Phase( s_phase2, ( uint8_t ) ( sizeof( s_phase2 ) / sizeof( s_phase2[ 0 ] ) ), STEP_HOLD_MS );

        vTaskDelay( pdMS_TO_TICKS( ROUND_GAP_MS ) );   /* 轮次间隔 */
    }
}

/**
 * @brief  统计任务（最低优先级）：只在别的任务都挂起时运行
 * @note   演示 FreeRTOS 的优先级抢占——它的打印总是插在颜色任务的延时空隙里。
 *         uxTaskGetStackHighWaterMark 可看到颜色任务实际用掉多少栈，
 *         用来判断栈大小是否留够（余量太小有溢出风险）。
 */
static void App_TaskStat( void *pvParameters )
{
    ( void ) pvParameters;

    for ( ;; )
    {
        vTaskDelay( pdMS_TO_TICKS( 3000 ) );
        printf( "  [stat] free heap = %u B\r\n",
                ( unsigned ) xPortGetFreeHeapSize() );
    }
}
