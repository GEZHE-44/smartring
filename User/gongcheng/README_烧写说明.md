# 野火指南者 LED + 蜂鸣器「两短一长 × 3 次」工程说明

工程位置：`D:\Documents\qwen-agent\0YnwU6HRnv\default\gongcheng`

---

## 一、编译结果（已验证通过）

| 项目 | 结果 |
| --- | --- |
| 编译工具 | Keil uVision5（ARMCC V5.05 update 2，路径 `C:\Keil_v5`） |
| 编译状态 | **0 Error / 0 Warning** |
| 程序大小 | Code=5008，RO=336，RW=48，ZI=1024（含蜂鸣器驱动后的最新值） |
| 烧写文件 | `D:\Documents\qwen-agent\0YnwU6HRnv\default\gongcheng\Output\LED_BLINK.hex` |
| HEX 起始地址 | 0x08000000（正确，符合片内 Flash 映射） |
| 串口烧写 | **已实测成功**：MCUISP + COM4@115200，全片擦除 → 写入 5KB → 成功从 0x08000000 运行 |

---

## 二、引脚依据（来自 `野火_指南者原理图_2020-05-06.pdf`）

### 1. LED（原理图第 2 页「LED」部分）
| 网络名 | MCU 引脚 | 限流电阻 | 接法 |
| --- | --- | --- | --- |
| LED_R | **PB5** | R26 = 470Ω | 3V3 → LED 正极 → 引脚（共阳） |
| LED_G | **PB0** | R24 = 330Ω | 同上 |
| LED_B | **PB1** | R44 = 100Ω | 同上 |

> 关键结论：**输出低电平点亮、高电平熄灭**。代码里 `LED_ON()` 实际是 `GPIO_ResetBits`。

### 2. 蜂鸣器（原理图第 3 页「BEEP」部分）
| 网络名 | MCU 引脚 | 基极电阻 | 驱动管 | 接法 |
| --- | --- | --- | --- | --- |
| BEEP | **PA8** | R19 = 1KΩ | Q4 = S8050（NPN） | 3V3 → 蜂鸣器 → Q4 集电极，Q4 发射极接地 |

> 关键结论：**输出高电平鸣响、低电平静音**（与 LED 的有效电平相反）。代码里 `BUZZ_ON()` 是 `GPIO_SetBits`。
> 板上是**有源**蜂鸣器，给它高电平就响，不需要额外输出方波。

### 3. 串口（原理图第 3 页「USB 转串口」部分）
板载 **CH340G**，接 USART1：
- `USART1_TX → PA9`
- `USART1_RX → PA10`
- 电脑端枚举为 **COM4**（已实测识别到）
- 本工程波特率 **115200，8N1**

### 4. ISP 一键下载电路（原理图第 3 页）
板上有 74HC1G66 + S8050/S8550 电路，由串口的 **DTR 控制 NRST**、**RTS 控制 BOOT0**。
所以用 MCUISP 时**不需要手动拨 BOOT0 跳线帽**，勾选 RTS/DTR 自动控制即可自动进入 Bootloader。

---

## 三、运行现象

上电后三个 LED 与蜂鸣器同时动作一次作指示，随后重复 **3 轮**以下节奏（**灯光与蜂鸣器严格同步：亮=响，灭=停**）：

```
亮+响 200ms → 灭+停 200ms → 亮+响 200ms → 灭+停 200ms → 亮+响 1000ms → 灭+停 600ms
   (短)          (间隔)         (短)          (间隔)         (长)          (轮间隔)
```

3 轮结束后 LED 全灭、蜂鸣器静音并保持，串口打印结束信息。按一下板上 RESET 键可重新运行。

串口输出示例：
```
========================================
  Wildfire Guide STM32F103VET6
  LED   = PB5(Red) / PB0(Green) / PB1(Blue), active-low
  BEEP  = PA8, active-high
  Pattern: 2 short + 1 long (LED + buzzer), repeat 3 times
========================================
[round 1] two short + one long (LED + buzzer)
[round 2] two short + one long (LED + buzzer)
[round 3] two short + one long (LED + buzzer)
done. LEDs off, buzzer stop.
```

---

## 四、文件结构

```
gongcheng\
├─ LED_BLINK.uvprojx        Keil5 工程文件（双击直接打开）
├─ libs\                    器件库、启动文件、CMSIS 头、分散加载文件
│  └─ LED_BLINK.sct         Flash 0x08000000/512K + RAM 0x20000000/64K
├─ Source\                  自己写的代码（重点看这里）
│  ├─ main.c                主程序：LED+蜂鸣器同步两短一长 × 3 轮 + 串口打印
│  ├─ bsp_led.c / .h        LED 驱动（PB5/PB0/PB1）
│  ├─ bsp_buzzer.c / .h     蜂鸣器驱动（PA8，高电平鸣响）
│  ├─ bsp_debug.c / .h      USART1 驱动 + printf 重定向
│  └─ delay.h               SysTick 毫秒延时
└─ Output\LED_BLINK.hex     ★ 烧写用文件
```

---

## 五、用 MCUISP 走串口烧写（桌面的 mcuisp.exe）

MCUISP 只支持图形界面操作（经确认不支持命令行调用），步骤如下：

1. 双击桌面 **mcuisp.exe** 打开。
2. 左上角 **串口** 选择 `COM4`，**波特率** 选 `115200`（首次通信可用 57600 更稳）。
3. **文件** 一栏选择：
   `D:\Documents\qwen-agent\0YnwU6HRnv\default\gongcheng\Output\LED_BLINK.hex`
4. **MCU 类型** 选 STM32（列表里选 STM32F10x 系列，Flash 512K）。
5. **编程** 选项勾选 `写入` + `校验`。
6. **RTS/DTR 控制** 选「DTR 控制复位，RTS 控制 BOOT0」（指南者板载自动下载电路需要这一项，否则要手动：BOOT0 接 3V3 → 按复位 → 下载 → BOOT0 接 GND）。
7. 点击 **下载/编程**，进度走完即烧写完成，按板上 RESET 键看 LED 闪烁 + 蜂鸣器鸣响效果。

> 若提示连接不上 MCU：把板上 **BOOT0 跳线帽接到 1（接 3V3）**，按一次 RESET，再点下载；烧完把跳线帽接回 0（接 GND）后复位运行。

## 六、也可以直接用 Keil5 下载

如果你手上有 ST-LINK / J-LINK，打开 `LED_BLINK.uvprojx` →
`Options for Target → Debug → Use 选 ST-LINK/J-LINK` → 直接点 **Download** 按钮即可，
无需 MCUISP。当前工程已内置 `STM32F10x_512.FLM` 烧写算法与 HEX 输出选项。
