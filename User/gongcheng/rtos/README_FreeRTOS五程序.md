# FreeRTOS 版五个程序 · 野火指南者 STM32F103VET6

用 FreeRTOS V9.0.0 重写之前那五个裸机程序。资料对应：
`【参考资料】Using the FreeRTOS Real Time Kernel - A Practical Guide - Cortex-M3 Edition.pdf`
`【参考资料】FreeRTOS_Reference_Manual_V9.0.0.pdf`

## 目录结构

```
rtos/
├─ Common/                    五个工程共用的部分（只有一份，改一处全生效）
│  ├─ Config/FreeRTOSConfig.h 内核配置（1ms 节拍、优先级、中断改名对接）
│  ├─ FreeRTOS/               内核源码 V9.0.0 + CM3 端口(RVDS/ARM_CM3) + heap_4
│  ├─ Source/                 板级驱动：LED / 蜂鸣器 / 串口 / 按键(FreeRTOS版)
│  └─ libs/                   STM32F10x 标准外设库 + 启动文件 + RT.sct
├─ p1_blink_buzz/             程序1 两短一长同步 3 次（LED+蜂鸣器）+ DHT11 温湿度任务
├─ p2_rgb_sequence/           程序2 三原色依次亮再两两组合
├─ p3_key_switch/             程序3 上电全开，K1 控灯、K2 控蜂鸣器
├─ p4_key_color_cycle/        程序4 按一次六色自动循环，再按关闭
├─ p5_exti_buzzer/            程序5 K2 外部中断触发间断鸣叫
└─ gen_projects.py            批量生成 .uvprojx 的脚本
```

每个工程目录里：`Source/main.c` 是代码，`*.uvprojx` 用 Keil5 双击打开，
`Output/*.hex` 是已编译好的烧录文件。

## 五个工程编译结果（Keil5 · ARMCC V5.05u2，全部 0 Error 0 Warning）

| 工程 | 输出名 | Code | ZI(RAM) | hex 大小 | MD5 |
|---|---|---|---|---|---|
| p1 | RT_P1_BLINK | 18656 | 17724 | 54342 B | ee217bf55e69b7d9c3d3ec1805868f91 |
| p2 | RT_P2_RGB | 17588 | 17720 | 51216 B | ba102c79130771bc70fa55dfd2a43f80 |
| p3 | RT_P3_KEY | 18408 | 17720 | 53241 B | 39c4562eff30acf882ffca415086fbc3 |
| p4 | RT_P4_CYCLE | 17742 | 17720 | 51793 B | 9e0f2f9190b632fd4d3fc0b60e0f80c1 |
| p5 | RT_P5_EXTI | 17840 | 17720 | 51695 B | 4e1e10423bb6da726a38b79169a9b4c8 |

ZI 里的 16KB 是内核静态堆，加上各任务栈，占约 17.7KB / 64KB，余量充足。
Flash 用量约 17KB / 512KB。

## 裸机版 → FreeRTOS 版，具体改了什么

| 项目 | 裸机版 | FreeRTOS 版 |
|---|---|---|
| SysTick 归谁 | 自己配 1ms 中断，`g_ticks++` 计时 | **内核独占**做系统节拍（1 tick = 1ms） |
| 毫秒延时 | `Delay_ms()` 死循环空转等计数 | `vTaskDelay(pdMS_TO_TICKS(x))`，挂起期间 CPU 去跑别的任务 |
| 严格周期 | 无 | `vTaskDelayUntil()`，不会因打印耗时逐轮漂移 |
| 按键消抖 | `bsp_key.c` 里 `Delay_ms(20)` 阻塞 | `bsp_key_rtos.c` 改用 `vTaskDelay()`，不霸占 CPU |
| 中断里做事 | EXTI 里直接消抖+计时 | ISR 只 `xSemaphoreGiveFromISR()` 唤醒任务，节奏交给任务 |
| 程序流程 | `while(1)` 一条主线 | 拆成多个任务，事件标志组/信号量做同步 |

## 移植要点（踩坑记录）

1. **中断函数改名对接**：启动文件里 `SysTick_Handler`/`PendSV_Handler`/`SVC_Handler`
   都是 `[WEAK]` 弱定义。`FreeRTOSConfig.h` 顶部用宏把 port.c 的
   `xPortSysTickHandler` 等改成这三个名字，链接时自动覆盖弱函数。
   **绝不能再自己写 `SysTick_Handler`**，否则和内核抢节拍。
2. **`NVIC_SetPriorityGrouping(0)` 必须最先调用**，Cortex-M3 要 4 位全用作抢占位，
   否则 port.c 的优先级校验会命中 `configASSERT` 死循环。
3. **优先级分界线**：`configMAX_SYSCALL_INTERRUPT_PRIORITY = 5`。
   凡是在 ISR 里调用 `xxxFromISR()` 的外设中断，抢占优先级数值必须 ≥5。
   p5 把 EXTI15_10 设为 **6**，落在安全区间；设成 0~4 内核会禁止。
4. **调度器启动前不能调用任何会挂起的内核 API**。
   `vTaskDelay()` 在 `main()` 里（`vTaskStartScheduler()` 之前）调用会导致
   上电永久卡死 —— 这一点编译器不报错，只能靠代码检查。
   上电提示音/灯全部挪到了任务里执行。
5. `configCPU_CLOCK_HZ` 用 `(uint32_t)SystemCoreClock`，随实际时钟走，
   当前 `system_stm32f10x.c` 生效的是 `SYSCLK_FREQ_72MHz`。

## p1 里的 DHT11 温湿度任务

传感器 DATA 接 **E6**（指南者编码器排针，即 PE6），VCC→3V3、GND→GND。
时序参数全部按《DHT11温湿度传感器说明书_奥松电子》表 7 典型值：起始拉低 20ms、
释放后 13µs、应答低 83µs/高 87µs、每数据位低 54µs，"0"高 24µs、"1"高 71µs（分界 40µs）。
温度符号位是温度低字节 `data[3]` 的 Bit7，不是单独的字节。

移植到 FreeRTOS 后有两处和裸机版不同，都是必要的：

1. **起始拉低那 20ms 改用 `vTaskDelay()`**。任务挂起期间 GPIO 寄存器保持输出低，
   总线仍是低电平，满足 Tbe 要求；同时 CPU 去跑 LED/蜂鸣器任务——这正是裸机
   `Delay_ms()` 做不到的并行。
2. **应答 + 40bit（约 4.5ms）必须关中断**。内核 SysTick 每 1ms 进来一次，
   一打断就把 54µs 的低电平拉长成几百µs，位宽判决全部失效。
   代价是这 4.5ms 里内核少计约 4 个 tick，占 2s 周期的 0.2%，对灯效无感。
   `printf` 放在开中断之后，不把串口发送算进临界区（115200 下一行约 80 字节 ≈7ms）。

周期用 `vTaskDelayUntil` 而不是 `vTaskDelay`：说明书表 2 要求两次通信间隔
**不得小于 2s**，若用 `vTaskDelay`，读取耗时 + 打印耗时会让间隔逐次往后漂；
`vTaskDelayUntil` 始终对齐 2000ms 边界，并额外留 10ms 余量补偿关中断丢掉的节拍。

上电先 `vTaskDelay(2000)` 再首读（说明书 5.1 节要求）。
若一直打印 `read FAIL`，先量 E6 对 3V3 的静态电压应为高电平（约 3.3V）：
为 0V 基本是缺上拉电阻或 DATA 没接对。裸 DHT11 元件需外接 4.7kΩ 上拉，三针模块板已自带。

心跳任务只读 DHT 任务写好的全局变量，不再发起总线操作，
所以不会出现两个任务同时抢单总线。

## 烧录

用桌面 mcuisp，串口 COM4（和之前一样）。每次只烧一个工程：
端口 COM4 → 选对应工程的 `Output/RT_PX.hex` → 勾「校验」「编程后Run」
「使用RampISP」→ 点「编程-验证-Run」。
烧之前记得先关掉野火助手的串口，否则 COM4 被占用。

## 串口验证（115200 / 8-N-1）

烧完复位板子，接收区应看到对应的 `[Prog N / FreeRTOS]` 横幅，
之后现象与裸机版一致。p1 额外每 1 秒打印一行 `[heartbeat] ... scheduler running`，
节奏任务跑完自我删除后它仍在跳 —— 这就是多任务在跑的直观证据。
p2 每 3 秒打印 `[stat] free heap = ...`，可观察内核剩余堆。
