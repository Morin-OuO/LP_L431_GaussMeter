# ST7735S SPI LCD DMA 驱动架构文档

## 1. 概述

本文档阐述基于 **STM32L431**（64KB SRAM）驱动 **ST7735S SPI LCD**（128×160 RGB565）时，如何通过 **DMA + Tile缓冲** 架构在有限内存下实现高性能显示刷新。

### 核心目标

| 目标 | 手段 |
|------|------|
| 释放 CPU 占用 | 所有像素数据走 DMA 传输，CPU 仅在启动 DMA 时介入 |
| 节省 SRAM | 不分配 40KB 整帧缓冲，改用 2KB Tile 缓冲分块刷新 |
| 保持接口兼容 | 对外 API 不变，现有代码无需修改即可获得 DMA 加速 |

---

## 2. 硬件资源分析

### 2.1 内存预算

```
STM32L431 总 SRAM:   64 KB
├─ Tile 缓冲 (lcd_dma.c):   2 KB   (32×32×2bytes)
├─ 栈 + 堆:                 8 KB
├─ HAL / 全局变量:           4 KB
├─ 用户数据:                 ~6 KB
└─ 剩余可用:                ~44 KB  ✅
```

**关键决策**：不分配 128×160×2 = 40KB 整帧缓冲（会吃掉 62% 内存），改用 **32×32 Tile = 2KB** 缓冲，每次刷新一个 Tile。

### 2.2 SPI 配置

```
SPI1:  Master, Mode 0 (CPOL=Low, CPHA=1Edge)
       8-bit, MSB First, Software NSS
       BaudRate = APB2 / 2 = 80MHz / 2 = 40MHz
       NSSPMode = DISABLE        (避免帧间脉冲)
       DMA:  DMA1_Channel3, SPI1_TX, Normal Mode
```

### 2.3 引脚分配

| 信号 | 引脚 | 说明 |
|------|------|------|
| RST  | PA0  | 复位（GPIO） |
| DC   | PA4  | 数据/命令选择（GPIO） |
| SCK  | PA1  | SPI 时钟 |
| MOSI | PA7  | SPI 主出从入 |
| MISO | PA6  | SPI 主入从出（可不接） |
| CS   | PA8  | 片选（GPIO，软件控制） |
| BL   | PE6  | 背光（可接 VCC 常亮） |

---

## 3. 软件架构

### 3.1 分层结构

```
┌──────────────────────────────────────────────────┐
│                应用层 (APP)                        │
│          LCD_Demo_Run(), main()                    │
│  调用: LCD_Fill / LCD_ShowString / LCD_Clear       │
├──────────────────────────────────────────────────┤
│                接口层 (LCD_UI.c)                   │
│  DrawPoint / Fill / Clear / ShowChar / ShowString  │
│  全部实现：预渲染到 TileBuf → DMA 刷入              │
├──────────────────────────────────────────────────┤
│              DMA 抽象层 (lcd_dma.c/h)              │
│  LCD_DMA_SetWindow / WriteBuf / WritePixels        │
│  Tile 缓冲管理 / DMA 状态机 / CS 自动控制          │
├──────────────────────────────────────────────────┤
│              HAL 驱动层 (spi.c)                    │
│  HAL_SPI_Transmit_DMA / HAL_SPI_TxCpltCallback    │
│  DMA1 Channel3 → SPI1 TX                          │
├──────────────────────────────────────────────────┤
│              硬件层                                │
│  STM32L431 + ST7735S (128×160 SPI LCD)            │
└──────────────────────────────────────────────────┘
```

### 3.2 DMA 模块设计 (`lcd_dma.c/h`)

#### 状态机

```
          LCD_DMA_Init()
               │
               ▼
         ┌──────────┐
    ┌───│  READY    │◄──────────────┐
    │   └─────┬────┘                │
    │         │ spi_dma_start()     │
    │         ▼                     │
    │   ┌──────────┐               │
    │   │  BUSY    │───────────────►│  HAL_SPI_TxCpltCallback()
    │   └──────────┘    DMA完成      │  → CS拉高, state=READY
    │         │                      │
    │         │ HAL_SPI_ErrorCallback│
    │         ▼                      │
    │   ┌──────────┐                │
    │   │  ERROR   │───复位后───────►│
    │   └──────────┘                 │
    └────────────────────────────────┘
```

#### 关键函数

```c
// 类型：同步DMA（单字节命令，调用后等待完成）
void LCD_DMA_WriteCMD(uint8_t cmd);

// 类型：异步DMA（批量数据，调用后返回，回调完成）
void LCD_DMA_WriteBuf(uint8_t *buf, uint16_t len);
void LCD_DMA_WritePixels(uint16_t *pixels, uint32_t count);

// 类型：混合（命令同步 + 数据异步，CS全程低）
void LCD_DMA_WriteReg(uint8_t cmd, uint8_t *data, uint16_t len);

// 类型：地址窗口 + 像素数据合并（一站式DMA）
void LCD_DMA_WriteWindow(x1, y1, x2, y2, pixels);

// 同步原语
void LCD_DMA_Wait(void);
```

#### CS 自动管理

```
CS 引脚由 DMA 回调自动控制，不依赖调用者：

  LCD_DMA_SetWindow()  →  CS=Low (保持低)
  spi_dma_start()      →  启动DMA
  ... CPU 可以干别的事 ...
  DMA完成中断           →  CS=High (回调中自动拉高)
```

---

## 4. Tile 分块策略

### 4.1 为什么是 32×32？

```
Tile 大小对比:

  8×8    =   128 bytes  → Tile太多，循环开销大
  16×16  =   512 bytes  → 较优，但大区域需循环64次
  32×32  =  2048 bytes  → ★ 最佳平衡（推荐）
  64×64  =  8192 bytes  → 占内存太多(8KB)
  全屏    = 40960 bytes  → 不可能(64KB SRAM不够)

32×32 Tile = 1024 pixels = 2048 bytes ≈ 3.1% of SRAM
整屏 = 4×5 = 20 个 Tile，20次DMA完成
```

### 4.2 Tile 分块填充流程（以 LCD_Fill 为例）

```
LCD_Fill(x1, y1, x2, y2, color):
  │
  ├─ 1. 填充 Tile 缓冲: tile_buf[0..1023] = color   [CPU, 快]
  │
  ├─ 2. LCD_DMA_SetWindow(x1, y1, x2, y2)           [同步, CS低]
  │
  ├─ 3. while(还有像素):
  │     ├─ 计算本块大小 (≤ 1024 pixels)
  │     ├─ LCD_DMA_WritePixels(tile_buf, chunk)      [DMA启动, 立即返回]
  │     ├─ LCD_DMA_Wait()                            [等待本次DMA完成]
  │     │    └── HAL_SPI_TxCpltCallback → CS高 → state=READY
  │     └─ 剩余像素 -= chunk
  │
  └─ 4. LCD_CS_Set()   [保险]

→ CPU仅在填充Tile缓冲和启动DMA时介入，数据搬运全由DMA完成
```

---

## 5. 字符渲染的 DMA 优化

### 5.1 传统方式（改造前）

```
LCD_ShowChar('A', mode=0):
  for each byte in font:
    for each bit:
      if bit==1: LCD_WR_DATA(fg)    ← 每次调用都SPI查询发送
      else:      LCD_WR_DATA(bg)    ← CPU 100%占用
      
→ 一个32号字符 = 512次查询写入，CPU锁死
```

### 5.2 DMA 方式（改造后）

```
LCD_ShowChar('A', mode=0):
  │
  ├─ 1. LCD_Address_Set(窗口)           [同步]
  │
  ├─ 2. 预渲染到 Tile 缓冲:
  │      for each byte in font:
  │        for each bit:
  │          buf[idx++] = (bit) ? fg : bg   [纯内存操作, 极快]
  │
  └─ 3. LCD_DMA_WriteBuf(buf, idx*2)    [1次DMA刷入全部像素]
       └─ LCD_DMA_Wait()                [等待完成]

→ 1次DMA替代512次查询，提速数十倍
→ 缓冲复用 lcd_dma.c 的 tile_buf（2KB .bss，不在栈上）
```

### 5.3 Stack 安全

```
改造前: 大数组在栈上分配
  uint16_t buf[1024];   // 2KB on STACK → 栈溢出风险 ⚠️
  
改造后: 复用 DMA 模块的 Tile 缓冲
  uint16_t *buf = LCD_DMA_GetTileBuf();  // 2KB in .bss ✅
```

---

## 6. 中断与回调

### 6.1 DMA 完成回调

```c
void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *hspi)
{
    if(hspi->Instance == SPI1)
    {
        LCD_CS_Set();              // 传输完成 → CS 拉高
        dma_state = LCD_DMA_READY;  // 状态回到就绪
    }
}
```

### 6.2 中断优先级

```c
// DMA1_Channel3 中断优先级
HAL_NVIC_SetPriority(DMA1_Channel3_IRQn, 0, 0);  // 最高抢占优先级
```

SPI DMA 中断为最高优先级，确保传输完成后 CS 能被及时拉高，不影响下一次传输时序。

---

## 7. 初始化序列的特殊处理

LCD 初始化序列包含 `HAL_Delay()` 延时，不需要也不适合 DMA 加速：

```c
void LCD_Init(void)
{
    LCD_RES_Clr();  HAL_Delay(100);  // 硬件复位，需要延时
    LCD_RES_Set();  HAL_Delay(100);
    
    LCD_WR_REG(0x11);  HAL_Delay(120);  // SleepOut，需要等待
    LCD_WR_REG(0xB1);  // 发命令（查询模式，不需要DMA）
    LCD_WR_DATA8(0x05);
    // ...
}
```

**原则**：
- 初始化序列 → **查询模式**（有延时，跑一次，不重复）
- 像素数据 → **DMA 模式**（重复刷新，性能关键路径）

---

## 8. 数据流全景

### 写入路径对比

```
【查询模式 - 旧】
  CPU: 填充buf → 写SPI_DR → 等待TXE → 写SPI_DR → 等待TXE → ...
       占用: 100%                                    [🔴 CPU卡死]

【DMA模式 - 新】  
  CPU: 填充buf → HAL_SPI_Transmit_DMA() → 去做其他计算
       ●─────────────────────────────────────────────
       ↑                                        ↑
     DMA搬数据                              DMA完成中断
     (不占CPU)                              (CS拉高，通知CPU)

  在 40MHz SPI × 40KB 全屏刷新时:
    查询模式: CPU 完全锁死 ≈ 40ms
    DMA 模式: CPU 占用 < 1ms (仅启动DMA和填充Tile)
```

### 整屏刷色 DMA 流水线

```
LCD_DMA_FlushScreen(RED):

  Tile[0,0]  ──DMA──►  Tile[1,0]  ──DMA──►  Tile[2,0]  ──...
     │                   │                    │
     ▼                   ▼                    ▼
  CPU: 填充tile       CPU: 空闲(可做其他事)   CPU: 空闲
  ↳ DMA启动            ↳ DMA搬运中            ↳ DMA搬运中

  整个流水线中 CPU 仅在最开始填充 tile 时介入，
  后续 19 个 Tile 的 DMA 传输完全自动进行。
  每次 DMA 完成中断仅几个周期，开销极低。
```

---

## 9. 内存布局

### 9.1 全局变量分布

```
地址段         变量                  大小    说明
─────────────────────────────────────────────────────
.bss          tile_buf[1024]       2048 B  DMA Tile缓冲
.bss          dma_state              1 B    DMA状态机
.bss          lcg_seed               4 B    随机种子
.bss          str_buf[12]           12 B    数字转字符串
.data         hspi1                  ~100 B  SPI句柄
.data         hdma_spi1_tx           ~60 B   DMA句柄
```

### 9.2 栈使用

```
函数调用栈深度（最坏情况）:
  LCD_Demo_Run()           → 局部: str_buf[12], 各种uint
    └─ LCD_Fill()          → 无大数组
      └─ LCD_DMA_SetWindow() → buf[4]
      └─ LCD_DMA_WritePixels() → 无大数组
    └─ LCD_ShowString()    → 无大数组
      └─ LCD_ShowChar()    → 使用 tile_buf (不在栈上)

峰值栈使用 ≈ 200 bytes  ✅ 远低于默认 1KB 栈
```

---

## 10. 总结

| 方面 | 传统查询模式 | DMA + Tile 模式 |
|------|------------|----------------|
| **CPU占用(刷屏)** | 100% | < 5% |
| **SRAM开销** | 0 (无缓冲) 或 40KB (整帧) | 2KB (Tile) |
| **字符渲染** | 逐像素查询，512次SPI | 预渲染 + 1次DMA |
| **CS管理** | 每字节拉高拉低 | 回调自动管理 |
| **可扩展性** | CPU锁死，无法多任务 | CPU空闲，可跑其他逻辑 |
| **代码改动** | — | API不变，内部全DMA |

**一句话总结**：以 2KB SRAM 的微小代价，将 LCD 刷新的 CPU 占用率从 100% 降至 <5%，同时保持 API 完全向后兼容。
