/**
 * @file    main.c
 * @brief   【程序 5 · FreeRTOS 版】K2 外部中断触发蜂鸣器间断鸣叫
 *          野火指南者 STM32F103VET6（原理图：野火_指南者原理图_2020-05-06.pdf）
 *
 * 现象（与原裸机版一致）：
 *   按一下 K2(PC13) -> 蜂鸣器开始间断鸣叫：响 300ms / 停 300ms 循环
 *   再按一下 K2     -> 停止鸣叫
 *
 * 用 FreeRTOS 实现中断的方式（本程序的核心知识点）：
 *   裸机版在中断服务函数里直接做消抖计时和延时鸣叫，中断里长延时会把系统拖死。
 *   本版改成"中断只做最小的事"：
 *     EXTI15_10_IRQHandler : 清中断标志 -> 消抖判沿 -> xSemaphoreGiveFromISR()
 *                            -> portYIELD_FROM_ISR() 必要时立即切任务
 *     App_TaskBuzzer       : 阻塞在 xSemaphoreTake()，被唤醒后按
 *                            响300ms/停300ms 的节奏驱动蜂鸣器
 *   中断响应只花几微秒，节奏由任务在内核调度下完成，
 *   鸣叫期间 LED 任务、串口打印照常运行，互不阻塞。
 *
 * 中断安全规则（对照官方《Practical Guide - Cortex-M3 Edition》
 * 与《Reference Manual V9.0.0》的 Interrupts 章节）：
 *   1. ISR 里只能调用带 FromISR 后缀的内核函数，调用普通 API 会破坏调度。
 *   2. 该外设中断的抢占优先级数值必须 >= configMAX_SYSCALL_INTERRUPT_PRIORITY(=5)，
 *      否则内核不允许它调用 FromISR 接口，会在 configASSERT 处死循环。
 *      本文件把 EXTI15_10 设为 6（数值越大优先级越低），落在允许区间。
 *   3. NVIC_SetPriorityGrouping(0) 必须最先调用，保证 4 位全部用作抢占位。
 *
 * 硬件依据：
 *   K2 -> KEY2 -> PC13，按下接 3V3，平时 R5 4.7K 下拉到地 -> 按下是上升沿
 *   PC13 属 EXTI13，中断向量为 EXTI15_10_IRQn（10~15 共用一个向量）
 *   BEEP=PA8，高电平鸣响
 *   USART1：PA9-TX / PA10-RX -> CH340G -> 电脑 COM4，115200 8N1
 */

#include "stm32f10x.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "bsp_buzzer.h"
#include "bsp_led.h"
#include "bsp_debug.h"
#include "bsp_key_rtos.h"
#include <stdio.h>

#define BUZZ_ON_MS          300U    /* 响 300ms */
#define BUZZ_OFF_MS         300U    /* 停 300ms */
#define KEY2_DEBOUNCE_MS    200U    /* 中断消抖窗口，防止一次按键抖动触发多次 */

/* 必须 >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY(5)，
   数值越大优先级越低，这样 ISR 才允许调用 FromISR 接口 */
#define EXTI_PRIO           6

#define TASK_STACK          ( configMINIMAL_STACK_SIZE )
#define PRIO_BUZZ           ( tskIDLE_PRIORITY + 2 )
#define PRIO_LED            ( tskIDLE_PRIORITY + 1 )

static SemaphoreHandle_t   s_key2Sem   = NULL;
static volatile uint8_t    s_buzzRun   = 0U;    /* 由中断翻转：1=间断鸣叫，0=停 */
static volatile TickType_t s_lastIrq   = 0U;    /* 上次有效触发时刻，用于消抖 */

/* ---- 自诊断计数：用来区分"中断没进"和"进了但没响" ---- */
#define DIAG_BOTH_EDGE      1   /* 1=双沿触发（诊断用，能把引脚是否有 3V3 打出来） */
#define DIAG_POLL_KEY1      1   /* 1=同时监测 K1(PA0)，用于确认按键与引脚的对应关系 */

static volatile uint32_t   s_irq_enter = 0U;    /* PC13 ISR 被进入的次数（任何边沿） */
static volatile uint32_t   s_irq_pass  = 0U;    /* 通过消抖、真正翻转状态的次数 */
static volatile uint8_t    s_irq_level = 0U;    /* 进 PC13 ISR 瞬间的实际电平 */
static volatile uint32_t   s_task_wake = 0U;    /* 蜂鸣器任务被信号量唤醒的次数 */
static volatile uint32_t   s_irq0_enter = 0U;   /* PA0 ISR 被进入的次数 */
static volatile uint8_t    s_irq0_level = 0U;   /* 进 PA0 ISR 瞬间的实际电平 */

static void App_TaskBuzzer( void *pvParameters );
static void App_TaskLed( void *pvParameters );
static void App_TaskDiag( void *pvParameters );

/**
 * @brief  配置 K2(PC13) 为上升沿触发的外部中断
 */
static void Key2_EXTI_RTOS_Init( void )
{
    GPIO_InitTypeDef GPIO_InitStruct;
    EXTI_InitTypeDef EXTI_InitStruct;
    NVIC_InitTypeDef NVIC_InitStruct;

#if DIAG_POLL_KEY1
    /* 诊断用：把 K1(PA0) 也配成下拉输入并挂上 EXTI0 双沿中断。
       若按板上"K2"时涨的是 pa0_irq 而不是 pc13 那一路，说明按键与引脚的
       对应关系和原理图标注相反（换板后丝印/键位容易搞混），改引脚即可。 */
    RCC_APB2PeriphClockCmd( KEY1_GPIO_CLK | RCC_APB2Periph_AFIO, ENABLE );
    GPIO_InitStruct.GPIO_Pin   = KEY1_PIN;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_IPD;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init( KEY1_GPIO_PORT, &GPIO_InitStruct );

    GPIO_EXTILineConfig( GPIO_PortSourceGPIOA, GPIO_PinSource0 );

    EXTI_InitStruct.EXTI_Line    = EXTI_Line0;
    EXTI_InitStruct.EXTI_Mode    = EXTI_Mode_Interrupt;
    EXTI_InitStruct.EXTI_Trigger = EXTI_Trigger_Rising_Falling;
    EXTI_InitStruct.EXTI_LineCmd = ENABLE;
    EXTI_Init( &EXTI_InitStruct );

    NVIC_InitStruct.NVIC_IRQChannel                   = EXTI0_IRQn;
    NVIC_InitStruct.NVIC_IRQChannelPreemptionPriority = EXTI_PRIO;
    NVIC_InitStruct.NVIC_IRQChannelSubPriority        = 1;
    NVIC_InitStruct.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init( &NVIC_InitStruct );
#endif

    /* 0. 必须先开 GPIOC 时钟！
          STM32 的外设寄存器在被门控时写入无效：没开 GPIOC 时钟，
          下面的 GPIO_Init(PC13) 等于什么都没配，引脚仍是复位后的浮空输入，
          EXTI13 检不到上升沿，中断一次都不会进，表现就是按 K2 毫无反应。
          AFIO 时钟则是 GPIO_EXTILineConfig 引脚映射所必需的。 */
    RCC_APB2PeriphClockCmd( KEY2_GPIO_CLK | RCC_APB2Periph_AFIO, ENABLE );

    /* 1. PC13 下拉输入：未按=0，按下接 3V3 产生上升沿 */
    GPIO_InitStruct.GPIO_Pin   = KEY2_PIN;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_IPD;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init( KEY2_GPIO_PORT, &GPIO_InitStruct );

    /* 2. 把 PC13 映射到 EXTI13（AFIO 时钟已在上一步打开） */
    GPIO_EXTILineConfig( GPIO_PortSourceGPIOC, GPIO_PinSource13 );

    /* 3. EXTI13：中断模式。诊断期间用双沿触发——按下(低->高)和松手(高->低)
          都会进中断，这样只要引脚真的有电平变化就一定能看到计数，
          可以区分"引脚根本没变(接线问题)"和"边沿方向配错(软件问题)"。 */
    EXTI_InitStruct.EXTI_Line    = EXTI_Line13;
    EXTI_InitStruct.EXTI_Mode    = EXTI_Mode_Interrupt;
#if DIAG_BOTH_EDGE
    EXTI_InitStruct.EXTI_Trigger = EXTI_Trigger_Rising_Falling;
#else
    EXTI_InitStruct.EXTI_Trigger = EXTI_Trigger_Rising;
#endif
    EXTI_InitStruct.EXTI_LineCmd = ENABLE;
    EXTI_Init( &EXTI_InitStruct );

    /* 4. NVIC 优先级 6，落在内核允许调用 FromISR 的区间 */
    NVIC_InitStruct.NVIC_IRQChannel                   = EXTI15_10_IRQn;
    NVIC_InitStruct.NVIC_IRQChannelPreemptionPriority = EXTI_PRIO;
    NVIC_InitStruct.NVIC_IRQChannelSubPriority        = 0;
    NVIC_InitStruct.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init( &NVIC_InitStruct );
}

int main( void )
{
    NVIC_SetPriorityGrouping( 0 );    /* 先定分组，再配任何中断优先级 */
    SystemInit();
    LED_Init();
    Buzzer_Init();
    Debug_USART_Init( 115200 );

    LED_AllOff();
    BUZZ_OFF();

    /* 二值信号量：ISR 里 give，任务里 take */
    s_key2Sem = xSemaphoreCreateBinary();
    configASSERT( s_key2Sem != NULL );

    Key2_EXTI_RTOS_Init();

    printf( "\r\n========================================\r\n" );
    printf( "  [Prog 5 / FreeRTOS] EXTI interrupt -> task via FromISR\r\n" );
    printf( "  press K2 (PC13): buzzer intermittent %u ms on / %u ms off\r\n",
            ( unsigned ) BUZZ_ON_MS, ( unsigned ) BUZZ_OFF_MS );
    printf( "  press again    : stop\r\n" );
    printf( "========================================\r\n" );

    xTaskCreate( App_TaskBuzzer, "Buzzer", TASK_STACK, NULL, PRIO_BUZZ, NULL );
    xTaskCreate( App_TaskLed,    "Led",    TASK_STACK, NULL, PRIO_LED,  NULL );
    xTaskCreate( App_TaskDiag,   "Diag",   TASK_STACK, NULL, PRIO_LED,  NULL );

    vTaskStartScheduler();

    for ( ;; )
    {
    }
}

/**
 * @brief  蜂鸣器任务：被中断唤醒后按 响/停 节奏鸣叫
 * @note   等待 xSemaphoreTake 时带上一个节拍长度的超时，
 *         好处是既能被"再按一次"立即打断，又不影响正常节奏。
 */
static void App_TaskBuzzer( void *pvParameters )
{
    uint8_t lastRun = 0U;

    ( void ) pvParameters;

    for ( ;; )
    {
        if ( s_buzzRun == 0U )
        {
            BUZZ_OFF();

            if ( lastRun != 0U )
            {
                lastRun = 0U;
                printf( "  K2 IRQ -> buzzer STOP\r\n" );
            }

            /* 停着的时候彻底让出 CPU，等下一次按键 */
            xSemaphoreTake( s_key2Sem, portMAX_DELAY );
            s_task_wake++;                    /* 诊断：任务确实被中断唤醒过 */
            continue;
        }

        if ( lastRun == 0U )
        {
            lastRun = 1U;
            printf( "  K2 IRQ -> buzzer START blink (%u on / %u off)\r\n",
                    ( unsigned ) BUZZ_ON_MS, ( unsigned ) BUZZ_OFF_MS );
        }

        BUZZ_ON();
        if ( xSemaphoreTake( s_key2Sem, pdMS_TO_TICKS( BUZZ_ON_MS ) ) == pdTRUE )
        {
            continue;   /* 响的过程中又被按下，立刻回循环头重新判状态 */
        }

        BUZZ_OFF();
        if ( xSemaphoreTake( s_key2Sem, pdMS_TO_TICKS( BUZZ_OFF_MS ) ) == pdTRUE )
        {
            continue;   /* 停的过程中又被按下 */
        }
    }
}

/**
 * @brief  指示灯任务：证明中断鸣叫期间其他任务照常运行
 * @note   裸机版在中断里做延时是做不到这一点的。
 */
static void App_TaskLed( void *pvParameters )
{
    static uint8_t idx = 0U;
    static const uint16_t seq[] = { LED_RED, LED_GREEN, LED_BLUE };

    ( void ) pvParameters;

    for ( ;; )
    {
        LED_Set( seq[ idx ] );
        idx = ( uint8_t ) ( ( idx + 1U ) % 3U );
        vTaskDelay( pdMS_TO_TICKS( 700 ) );
    }
}

/**
 * @brief  自诊断任务：每 2s 打印 PC13 原始电平与各项计数
 *
 *   判读方法（按 K2 几下之后看这几行）：
 *     pc13 会随按压在 0/1 之间变  ->  按键电平确实到了 PC13，接线正常
 *     pc13 始终 0                 ->  按键没接到 PC13（接线/丝印理解有误）
 *     irq_enter 涨                ->  EXTI 中断确实进了
 *     irq_pass  涨                ->  通过了消抖，状态被翻转
 *     task_wake 涨                ->  蜂鸣器任务被中断唤醒过
 *   四者组合即可定位断点在哪一环。
 */
static void App_TaskDiag( void *pvParameters )
{
    uint8_t lvl_now;
#if DIAG_POLL_KEY1
    uint8_t lvl_pa0 = 0U;
#endif

    ( void ) pvParameters;

    for ( ;; )
    {
        /* 直接读 GPIOC 输入数据寄存器，完全绕开 EXTI，用来验证引脚本身通不通 */
        lvl_now = ( uint8_t ) ( GPIO_ReadInputDataBit( KEY2_GPIO_PORT, KEY2_PIN ) ? 1U : 0U );
#if DIAG_POLL_KEY1
        lvl_pa0 = ( uint8_t ) ( GPIO_ReadInputDataBit( KEY1_GPIO_PORT, KEY1_PIN ) ? 1U : 0U );
#endif

        printf( "  [diag] pc13=%u pc13_isr=%u irq_enter=%lu | pa0=%u pa0_isr=%u pa0_irq=%lu | pass=%lu wake=%lu run=%u\r\n",
                ( unsigned ) lvl_now,
                ( unsigned ) s_irq_level,
                ( unsigned long ) s_irq_enter,
#if DIAG_POLL_KEY1
                ( unsigned ) lvl_pa0,
                ( unsigned ) s_irq0_level,
                ( unsigned long ) s_irq0_enter,
#else
                0U, 0U, 0UL,
#endif
                ( unsigned long ) s_irq_pass,
                ( unsigned long ) s_task_wake,
                ( unsigned ) s_buzzRun );

        vTaskDelay( pdMS_TO_TICKS( 2000 ) );
    }
}

/**
 * @brief  EXTI15_10 服务函数（K2 = PC13 = EXTI13，10~15 号共用该向量）
 * @note   只做四件事：判线、清标志、消抖后投递信号量、按需切换任务。
 */
void EXTI15_10_IRQHandler( void )
{
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    TickType_t xNow;

    if ( EXTI_GetITStatus( EXTI_Line13 ) != RESET )
    {
        EXTI_ClearITPendingBit( EXTI_Line13 );

        /* 诊断：只要进了 ISR 就计数，并记下此刻 PC13 的真实电平 */
        s_irq_enter++;
        s_irq_level = ( uint8_t ) ( GPIO_ReadInputDataBit( KEY2_GPIO_PORT, KEY2_PIN ) ? 1U : 0U );

        /* 软件消抖：距上次有效触发不足 200ms 的抖动直接丢弃。
           xTaskGetTickCountFromISR() 是只读操作，在 ISR 中安全。 */
        xNow = xTaskGetTickCountFromISR();
        if ( ( xNow - s_lastIrq ) >= pdMS_TO_TICKS( KEY2_DEBOUNCE_MS ) )
        {
            s_lastIrq = xNow;
            s_irq_pass++;
            s_buzzRun = ( uint8_t ) !s_buzzRun;

            xSemaphoreGiveFromISR( s_key2Sem, &xHigherPriorityTaskWoken );
        }

        /* 若被唤醒任务优先级更高，中断返回时立即切换，减小响应延迟 */
        portYIELD_FROM_ISR( xHigherPriorityTaskWoken );
    }
}

#if DIAG_POLL_KEY1
/**
 * @brief  EXTI0 服务函数（K1 = PA0），诊断版里与 PC13 做同样的事
 * @note   这样无论板上那颗键真正接到哪个脚，按下都能看到计数并让蜂鸣器响，
 *         一次烧录即可确认"按键—引脚"对应关系。
 */
void EXTI0_IRQHandler( void )
{
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    TickType_t xNow;

    if ( EXTI_GetITStatus( EXTI_Line0 ) != RESET )
    {
        EXTI_ClearITPendingBit( EXTI_Line0 );

        s_irq0_enter++;
        s_irq0_level = ( uint8_t ) ( GPIO_ReadInputDataBit( KEY1_GPIO_PORT, KEY1_PIN ) ? 1U : 0U );

        xNow = xTaskGetTickCountFromISR();
        if ( ( xNow - s_lastIrq ) >= pdMS_TO_TICKS( KEY2_DEBOUNCE_MS ) )
        {
            s_lastIrq = xNow;
            s_irq_pass++;
            s_buzzRun = ( uint8_t ) !s_buzzRun;

            xSemaphoreGiveFromISR( s_key2Sem, &xHigherPriorityTaskWoken );
        }

        portYIELD_FROM_ISR( xHigherPriorityTaskWoken );
    }
}
#endif
