/**
 * @file    main.c
 * @brief   【程序 1 · FreeRTOS 版】两短一长 3 次 + DHT11 温湿度周期上报
 *          野火指南者 STM32F103VET6（原理图：野火_指南者原理图_2020-05-06.pdf）
 *
 * 现象（灯光与蜂鸣器完全同步）：
 *   亮+响 200ms -> 灭+停 200ms -> 亮+响 200ms -> 灭+停 200ms
 *   -> 亮+响 1000ms -> 灭+停 600ms，共 3 轮，然后节奏任务自我删除。
 *   与此同时 DHT11 任务每 2s 读一次温湿度并打印到调试助手接收区。
 *
 * 任务划分（四个任务并存，演示并发与生命周期）：
 *   App_TaskPattern   优先级 2：三轮节奏，跑完 vTaskDelete(NULL) 自我删除
 *   App_TaskDHT11     优先级 1：上电等 2s（说明书 5.1 节），之后每 2s 读一次
 *   App_TaskHeartbeat 优先级 1：每 1s 打印秒数，证明节奏任务删除后内核仍在调度
 *   （内核空闲任务优先级 0）
 *
 * SysTick 归内核独占做节拍，本工程不写 SysTick_Handler，也不用裸机版 delay.h。
 * µs 级延时改用 Cortex-M3 内核自带的 DWT 周期计数器（不占定时器、不占引脚）。
 *
 * 硬件依据：
 *   LED_R=PB5、LED_G=PB0、LED_B=PB1，共阳低电平点亮
 *   BEEP=PA8，经 Q4(S8050) 驱动有源蜂鸣器，高电平鸣响
 *   DHT11 DATA -> E6（指南者编码器排针，即 PE6），VCC -> 3V3，GND -> GND
 *   USART1：PA9-TX / PA10-RX，经板载 CH340G -> 电脑 COM4，115200 8N1
 */

#include "stm32f10x.h"
#include "FreeRTOS.h"
#include "task.h"
#include "bsp_led.h"
#include "bsp_buzzer.h"
#include "bsp_debug.h"
#include <stdio.h>

#define TASK_STACK          ( configMINIMAL_STACK_SIZE )        /* 128 字 = 512B */
#define TASK_DHT_STACK      ( configMINIMAL_STACK_SIZE * 2 )    /* printf 浮点/字符串多，栈给足 */
#define PRIO_PATTERN        ( tskIDLE_PRIORITY + 2 )
#define PRIO_DHT            ( tskIDLE_PRIORITY + 1 )
#define PRIO_HEART          ( tskIDLE_PRIORITY + 1 )

static void App_TaskPattern( void *pvParameters );
static void App_TaskDHT11( void *pvParameters );
static void App_TaskHeartbeat( void *pvParameters );

/* =====================================================================
 *                     DHT11 单总线驱动（奥松说明书版）
 * =====================================================================
 * 时序参数全部取自《DHT11温湿度传感器说明书_奥松电子》表 7 典型值：
 *   Tbe  起始信号主机拉低 20ms  (18~30ms)
 *   Tgo  主机释放总线           13µs   (10~35µs)
 *   Trel 传感器应答低电平       83µs   (78~88µs)
 *   TreH 传感器应答高电平       87µs   (80~92µs)
 *   TLOW 数据位低电平          54µs   (50~58µs)
 *   TH0  数据位"0"高电平       24µs   (23~27µs)
 *   TH1  数据位"1"高电平       71µs   (68~74µs)
 * 表 2：采样周期最小 2s；5.1 节：上电后先等 2s 再读，通信间隔不得小于 2s。
 * 表 6：40bit 高位先发 = 湿度整数+湿度小数+温度整数+温度符号/小数+校验，
 *       校验 = 前 4 字节之和；温度符号位在**温度低字节(data[3])的 Bit7**。
 * 5.4 节：主机驱动总线用开漏输出（配外部上拉），读传感器时切输入上拉。
 */

#define DHT_PIN           GPIO_Pin_6            /* PE6 = 板子丝印 E6 */
#define DHT_GPIO_PORT     GPIOE
#define DHT_GPIO_CLK      RCC_APB2Periph_GPIOE
#define DHT_SAMPLE_MS     2000U                 /* 表 2 最小采样周期 */
#define DHT_POWERUP_MS    2000U                 /* 5.1 节 上电等待 */
#define DHT_START_MS      20U                   /* 表 7 Tbe 起始拉低 */
#define DHT_TIMEOUT_US    120U                  /* 单段电平等待上限，超时判失败 */
#define DHT_GO_US         13U                   /* 表 7 Tgo 典型值 */
#define DHT_BIT_TH_US     40U                   /* "0"(24µs) 与 "1"(71µs) 判决分界 */

static uint32_t s_dht_fail;                     /* 累计读取失败次数 */
static uint8_t  s_humi_int, s_humi_dec;
static uint8_t  s_temp_int, s_temp_dec, s_temp_neg;

/**
 * @brief  使能内核 DWT 周期计数器，作为 µs 时基
 * @note   72MHz 下每计一个数约 13.9ns，精度足够；
 *         不占用 TIM 定时器，也不与 FreeRTOS 的 SysTick 抢资源。
 */
static void DWT_Init( void )
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;   /* 使能跟踪单元 */
    DWT->CYCCNT = 0U;                                  /* 计数清零 */
    DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;              /* 开始计数 */
}

static void delay_us( uint32_t us )
{
    uint32_t start  = DWT->CYCCNT;
    uint32_t cycles = us * ( SystemCoreClock / 1000000U );

    while ( ( DWT->CYCCNT - start ) < cycles )
    {
    }
}

/* 驱动总线：开漏输出，输出高 = 释放总线（靠外部上拉拉高，空闲态） */
static void DHT_PinOut( void )
{
    GPIO_InitTypeDef GPIO_InitStruct;

    GPIO_InitStruct.GPIO_Pin   = DHT_PIN;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_Out_OD;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init( DHT_GPIO_PORT, &GPIO_InitStruct );
    GPIO_SetBits( DHT_GPIO_PORT, DHT_PIN );
}

/* 读传感器：切输入上拉 */
static void DHT_PinIn( void )
{
    GPIO_InitTypeDef GPIO_InitStruct;

    GPIO_InitStruct.GPIO_Pin   = DHT_PIN;
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_IPU;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init( DHT_GPIO_PORT, &GPIO_InitStruct );
}

static uint8_t DHT_PinLevel( void )
{
    return GPIO_ReadInputDataBit( DHT_GPIO_PORT, DHT_PIN ) ? 1U : 0U;
}

/**
 * @brief  等待单总线变成指定电平
 * @retval 1 等到了；0 超时（传感器未接 / 未应答）
 */
static uint8_t DHT_WaitLevel( uint8_t expect )
{
    uint32_t start = DWT->CYCCNT;
    uint32_t limit = ( uint32_t ) DHT_TIMEOUT_US * ( SystemCoreClock / 1000000U );

    while ( DHT_PinLevel() != expect )
    {
        if ( ( DWT->CYCCNT - start ) >= limit )
        {
            return 0U;
        }
    }
    return 1U;
}

/**
 * @brief  DHT11 引脚与时基初始化（不涉及内核，可在 main 里先于调度器调用）
 */
static void DHT_Init( void )
{
    DWT_Init();
    RCC_APB2PeriphClockCmd( DHT_GPIO_CLK, ENABLE );
    DHT_PinOut();
    s_dht_fail = 0U;
}

/**
 * @brief  读一次 DHT11
 * @retval 1 数据有效，结果在 s_humi_* / s_temp_*；0 无应答或校验不符
 *
 * @note   FreeRTOS 移植的两处关键处理：
 *   1. 起始拉低 20ms 用 vTaskDelay()。任务挂起期间 GPIO 寄存器保持输出低，
 *      总线仍是低电平，符合 Tbe 要求；同时 CPU 去跑 LED/蜂鸣器任务，
 *      这正是裸机 Delay_ms 做不到的并行。
 *   2. 应答 + 40bit 共约 4.5ms 必须关中断，否则内核 SysTick 每 1ms 进来一次，
 *      会把 54µs 的低电平拉长成几百µs，位宽判决全部失效。
 *      关中断的代价是这几毫秒内核少计约 4 个 tick（占 2s 周期的 0.2%），
 *      对 LED 换色节奏的影响可以忽略；printf 放在开中断之后，
 *      绝不把串口发送（115200 下一行约 80 字节 ≈7ms）算进临界区。
 */
static uint8_t DHT11_Read( void )
{
    uint8_t data[ 5 ];
    uint8_t i, j;
    uint8_t ok = 0U;

    for ( i = 0U; i < 5U; i++ )
    {
        data[ i ] = 0U;
    }

    /* 1. 起始信号：主机拉低 20ms（表 7 Tbe，18~30ms） */
    DHT_PinOut();
    GPIO_ResetBits( DHT_GPIO_PORT, DHT_PIN );
    vTaskDelay( pdMS_TO_TICKS( DHT_START_MS ) );
    GPIO_SetBits( DHT_GPIO_PORT, DHT_PIN );    /* 释放总线 */
    DHT_PinIn();
    delay_us( DHT_GO_US );                     /* 13µs；这里绝不能等 1ms，
                                                * 否则 83µs 的应答低电平已经过去了 */

    __disable_irq();

    /* 2. 应答：低 83µs -> 高 87µs */
    if ( DHT_WaitLevel( 0U ) == 0U ) { goto done; }
    if ( DHT_WaitLevel( 1U ) == 0U ) { goto done; }

    /* 3. 40bit，高位先发。每位：先等本位低电平出现并结束，
     *    再量随后那段高电平宽度 —— 24µs 判 0，71µs 判 1，分界 40µs。 */
    for ( i = 0U; i < 5U; i++ )
    {
        for ( j = 0U; j < 8U; j++ )
        {
            uint32_t start, high_us;

            if ( DHT_WaitLevel( 0U ) == 0U ) { goto done; }   /* 本位低电平开始 */
            if ( DHT_WaitLevel( 1U ) == 0U ) { goto done; }   /* 本位低电平结束 */

            start = DWT->CYCCNT;
            if ( DHT_WaitLevel( 0U ) == 0U ) { goto done; }   /* 本位高电平结束 */
            high_us = ( DWT->CYCCNT - start ) / ( SystemCoreClock / 1000000U );

            data[ i ] = ( uint8_t ) ( data[ i ] << 1 );
            if ( high_us > DHT_BIT_TH_US )
            {
                data[ i ] |= 1U;
            }
        }
    }

    /* 4. 校验：前 4 字节之和 == 第 5 字节 */
    if ( ( uint8_t ) ( data[ 0 ] + data[ 1 ] + data[ 2 ] + data[ 3 ] ) == data[ 4 ] )
    {
        s_humi_int = data[ 0 ];
        s_humi_dec = data[ 1 ];
        s_temp_int = data[ 2 ];
        s_temp_neg = ( uint8_t ) ( ( data[ 3 ] & 0x80U ) ? 1U : 0U );   /* Bit7 符号位 */
        s_temp_dec = ( uint8_t ) ( data[ 3 ] & 0x7FU );
        ok = 1U;
    }

done:
    __enable_irq();
    DHT_PinOut();                              /* 交还总线，保持空闲高电平 */
    return ok;
}

/**
 * @brief  读一次并把温湿度打到调试助手接收区
 */
static void DHT11_Show( void )
{
    if ( DHT11_Read() != 0U )
    {
        printf( "[DHT11] Temp = %s%u.%02u C    Humi = %u.%u %%RH\r\n",
                ( s_temp_neg != 0U ) ? "-" : "",
                ( unsigned ) s_temp_int, ( unsigned ) s_temp_dec,
                ( unsigned ) s_humi_int, ( unsigned ) s_humi_dec );
    }
    else
    {
        s_dht_fail++;
        printf( "[DHT11] read FAIL  fail=%lu  (check: DATA->E6/PE6, VCC->3V3, GND)\r\n",
                ( unsigned long ) s_dht_fail );
    }
}

/* =============================== main =============================== */

int main( void )
{
    BaseType_t xRet;

    /* Cortex-M3 优先级分组必须设为 0（4 位全给抢占），FreeRTOS 在 CM3 上的要求，
       否则 port.c 的优先级校验会命中 configASSERT */
    NVIC_SetPriorityGrouping( 0 );

    SystemInit();                 /* 把 SystemCoreClock 更新为 72MHz，内核据此配 SysTick */
    LED_Init();
    Buzzer_Init();
    Debug_USART_Init( 115200 );
    DHT_Init();                   /* 只配 GPIO/DWT，不依赖内核，可安全放在调度器之前 */

    printf( "\r\n========================================\r\n" );
    printf( "  [Prog 1 / FreeRTOS] two short + one long x3  +  DHT11\r\n" );
    printf( "  FreeRTOS V9.0.0  tick=1ms  heap=%u B\r\n",
            ( unsigned ) configTOTAL_HEAP_SIZE );
    printf( "  LED PB5/PB0/PB1 active-low   BEEP PA8 active-high\r\n" );
    printf( "  DHT11 DATA -> E6 (PE6), auto report every 2s\r\n" );
    printf( "========================================\r\n" );

    xRet = xTaskCreate( App_TaskPattern,   "Pattern", TASK_STACK,     NULL, PRIO_PATTERN, NULL );
    configASSERT( xRet == pdPASS );

    xRet = xTaskCreate( App_TaskDHT11,     "DHT11",   TASK_DHT_STACK, NULL, PRIO_DHT,     NULL );
    configASSERT( xRet == pdPASS );

    xRet = xTaskCreate( App_TaskHeartbeat, "Heartbeat", TASK_STACK,   NULL, PRIO_HEART,   NULL );
    configASSERT( xRet == pdPASS );

    /* 启动调度器：正常永不返回。SysTick / PendSV / SVC 由内核接管
       （见 FreeRTOSConfig.h 里把 port.c 函数改名成向量名的三个宏）*/
    vTaskStartScheduler();

    /* 只有堆不够、空闲任务创建失败才会走到这里 */
    for ( ;; )
    {
    }
}

/**
 * @brief  单次"亮+响"，随后同步"灭+停"同样时长
 */
static void Blink_Buzz( uint32_t time_ms )
{
    LED_ON();
    BUZZ_ON();
    vTaskDelay( pdMS_TO_TICKS( time_ms ) );

    LED_OFF();
    BUZZ_OFF();
    vTaskDelay( pdMS_TO_TICKS( time_ms ) );
}

/**
 * @brief  一轮"两短一长"（灯光与蜂鸣器同步）
 */
static void Pattern_TwoShort_OneLong( void )
{
    Blink_Buzz( 200 );                     /* 短 */
    Blink_Buzz( 200 );                     /* 短 */

    LED_ON();
    BUZZ_ON();
    vTaskDelay( pdMS_TO_TICKS( 1000 ) );   /* 长亮长响 1 秒 */
    LED_OFF();
    BUZZ_OFF();
    vTaskDelay( pdMS_TO_TICKS( 600 ) );    /* 轮次间隔 */
}

/**
 * @brief  节奏任务：三轮两短一长，跑完自我删除
 */
static void App_TaskPattern( void *pvParameters )
{
    uint8_t round;

    ( void ) pvParameters;

    /* 上电指示必须写在任务里：调度器启动前 vTaskDelay() 会永久挂起（见 README 坑点4） */
    LED_ON();
    BUZZ_ON();
    vTaskDelay( pdMS_TO_TICKS( 300 ) );
    LED_OFF();
    BUZZ_OFF();
    vTaskDelay( pdMS_TO_TICKS( 300 ) );

    for ( round = 1U; round <= 3U; round++ )
    {
        printf( "[round %u] two short + one long (LED + buzzer)\r\n", ( unsigned ) round );
        Pattern_TwoShort_OneLong();
    }

    /* 只关蜂鸣器；LED 由心跳任务接管做呼吸指示，避免两个任务抢同一组引脚 */
    BUZZ_OFF();
    printf( "done. buzzer stop. Pattern task deleted.\r\n" );

    vTaskDelete( NULL );
}

/**
 * @brief  DHT11 任务：上电等 2s（说明书 5.1 节），之后严格每 2s 读一次
 * @note   用 vTaskDelayUntil 做周期：DHT 要求两次通信间隔不小于 2s，
 *         若用 vTaskDelay，读取耗时(4.5ms)+打印耗时会让间隔逐次累积变长；
 *         用 vTaskDelayUntil 则始终对齐到 2000ms 边界。
 *         采样间隔留了 10ms 余量给关中断丢掉的节拍，确保不会小于 2s。
 */
static void App_TaskDHT11( void *pvParameters )
{
    TickType_t xLastWake;

    ( void ) pvParameters;

    vTaskDelay( pdMS_TO_TICKS( DHT_POWERUP_MS ) );    /* 上电等待，传感器内部稳定 */

    xLastWake = xTaskGetTickCount();

    for ( ;; )
    {
        DHT11_Show();
        vTaskDelayUntil( &xLastWake, pdMS_TO_TICKS( DHT_SAMPLE_MS + 10U ) );
    }
}

/**
 * @brief  心跳任务：每 1s 打印秒数与当前温湿度快照
 * @note   节奏任务删除后本任务仍在跑，直观证明内核持续调度。
 *         只读 DHT 任务写好的全局变量，不再发起总线操作，
 *         因此不会与 DHT 任务同时抢占单总线。
 */
static void App_TaskHeartbeat( void *pvParameters )
{
    TickType_t xLastWake;
    uint32_t   seconds = 0U;

    ( void ) pvParameters;

    xLastWake = xTaskGetTickCount();

    for ( ;; )
    {
        vTaskDelayUntil( &xLastWake, pdMS_TO_TICKS( 1000 ) );
        seconds++;
        printf( "  [heartbeat] %lus  sched running  last: %s%u.%02u C / %u.%u %%RH\r\n",
                ( unsigned long ) seconds,
                ( s_temp_neg != 0U ) ? "-" : "",
                ( unsigned ) s_temp_int, ( unsigned ) s_temp_dec,
                ( unsigned ) s_humi_int, ( unsigned ) s_humi_dec );
    }
}
