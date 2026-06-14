#include "lcd_dma.h"
#include "lcd_init.h"
#include "spi.h"

/* ========== 内部状态 ========== */
static volatile LCD_DMA_State dma_state = LCD_DMA_READY;

/* ========== Tile 缓冲（2KB，32×32×2bytes） ========== */
static uint16_t tile_buf[LCD_TILE_PX];

/* ========== 偏移植（来自 lcd_init.h 的 USE_HORIZONTAL） ========== */
#if USE_HORIZONTAL == 0 || USE_HORIZONTAL == 1
  #define LCD_X_OFF  2
  #define LCD_Y_OFF  1
#else
  #define LCD_X_OFF  1
  #define LCD_Y_OFF  2
#endif

/* ========== 内部：SPI 同步发送（单字节/短数据用） ========== */
static void spi_send(uint8_t *buf, uint16_t len)
{
    HAL_SPI_Transmit(&hspi1, buf, len, 100);
}

/* ========== 内部：SPI DMA 启动 ========== */
static void spi_dma_start(uint8_t *buf, uint16_t len)
{
    dma_state = LCD_DMA_BUSY;
    HAL_SPI_Transmit_DMA(&hspi1, buf, len);
}

/* ================================================================
 *  公共 API
 * ================================================================ */

/**
 * @brief 初始化 DMA 模块
 */
void LCD_DMA_Init(void)
{
    dma_state = LCD_DMA_READY;
}

/**
 * @brief 发送单字节命令（同步 DMA，CS 自动管理）
 */
void LCD_DMA_WriteCMD(uint8_t cmd)
{
    LCD_DMA_Wait();
    LCD_DC_Clr();
    LCD_CS_Clr();
    spi_dma_start(&cmd, 1);
    LCD_DMA_Wait();        // 等待完成（单字节，很快）
    // CS 在回调中被拉高
}

/**
 * @brief 发送单字节数据（同步 DMA，CS 自动管理）
 */
void LCD_DMA_WriteDATA8(uint8_t dat)
{
    LCD_DMA_Wait();
    LCD_DC_Set();
    LCD_CS_Clr();
    spi_dma_start(&dat, 1);
    LCD_DMA_Wait();
}

/**
 * @brief 批量数据写入（异步 DMA，CS 自动管理）
 * @note 调用后需等待 LCD_DMA_Wait() 确认完成再修改 buf
 */
void LCD_DMA_WriteBuf(uint8_t *buf, uint16_t len)
{
    if(len == 0) return;
    LCD_DMA_Wait();
    LCD_DC_Set();
    LCD_CS_Clr();
    spi_dma_start(buf, len);
    // CS 在回调中自动拉高
}

/**
 * @brief 写寄存器：先发命令字节（同步），再发数据（DMA），CS 全程保持低
 *        等效于 LCD_WR_REG(cmd) + LCD_WR_DATA(...) 但 CS 不中断
 */
void LCD_DMA_WriteReg(uint8_t cmd, uint8_t *data, uint16_t len)
{
    LCD_DMA_Wait();
    LCD_CS_Clr();          // ----- CS 全程保持低 -----

    // 1) 发送命令（同步）
    LCD_DC_Clr();
    spi_send(&cmd, 1);

    // 2) 发送数据（DMA）
    if(len > 0) {
        LCD_DC_Set();
        spi_dma_start(data, len);
        // CS 在 DMA 回调中拉高
    } else {
        LCD_CS_Set();
    }
}

/**
 * @brief 写 16 位像素数组（RGB565），CS 自动管理
 */
void LCD_DMA_WritePixels(uint16_t *pixels, uint32_t count)
{
    if(count == 0) return;
    LCD_DMA_Wait();
    LCD_DC_Set();
    LCD_CS_Clr();
    spi_dma_start((uint8_t*)pixels, (uint16_t)(count * 2));
}

/**
 * @brief 设置地址窗口 + RAMWR，CS 全程保持低
 *        之后可以直接用 DMA 写像素数据
 */
void LCD_DMA_SetWindow(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2)
{
    uint8_t buf[4];

    LCD_DMA_Wait();
    LCD_CS_Clr();          // ===== CS 全程保持低 =====

    /* ---- CASET (Column Address Set) ---- */
    {
        uint8_t cmd = 0x2A;
        LCD_DC_Clr();
        spi_send(&cmd, 1);
        LCD_DC_Set();
    }
    buf[0] = (x1 + LCD_X_OFF) >> 8;
    buf[1] = (x1 + LCD_X_OFF) & 0xFF;
    buf[2] = (x2 + LCD_X_OFF) >> 8;
    buf[3] = (x2 + LCD_X_OFF) & 0xFF;
    spi_send(buf, 4);                         // 数据

    /* ---- RASET (Row Address Set) ---- */
    {
        uint8_t cmd = 0x2B;
        LCD_DC_Clr();
        spi_send(&cmd, 1);
        LCD_DC_Set();
    }
    buf[0] = (y1 + LCD_Y_OFF) >> 8;
    buf[1] = (y1 + LCD_Y_OFF) & 0xFF;
    buf[2] = (y2 + LCD_Y_OFF) >> 8;
    buf[3] = (y2 + LCD_Y_OFF) & 0xFF;
    spi_send(buf, 4);

    /* ---- RAMWR (开始写入显存) ---- */
    {
        uint8_t cmd = 0x2C;
        LCD_DC_Clr();
        spi_send(&cmd, 1);
        LCD_DC_Set();
    }   // 之后就可以写像素数据了，CS 还低着

    // CS 未拉高 —— 由调用者后续的 DMA 写像素时在回调中拉高
}

/**
 * @brief 设置窗口 + 写像素数据（一站式 DMA，最高性能）
 */
void LCD_DMA_WriteWindow(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t *pixels)
{
    LCD_DMA_SetWindow(x1, y1, x2, y2);
    // CS 当前为低，DC 已置为数据模式
    spi_dma_start((uint8_t*)pixels, (uint16_t)((x2 - x1 + 1) * (y2 - y1 + 1) * 2));
    // CS 在回调中拉高
}

/* ========== 同步函数 ========== */

void LCD_DMA_Wait(void)
{
    while(dma_state == LCD_DMA_BUSY);
}

uint8_t LCD_DMA_IsBusy(void)
{
    return (dma_state == LCD_DMA_BUSY) ? 1 : 0;
}

LCD_DMA_State LCD_DMA_GetState(void)
{
    return dma_state;
}

/* ========== Tile 缓冲操作 ========== */

uint16_t* LCD_DMA_GetTileBuf(void)
{
    return tile_buf;
}

void LCD_DMA_FillTile(uint16_t color)
{
    for(uint16_t i = 0; i < LCD_TILE_PX; i++) {
        tile_buf[i] = color;
    }
}

/* ========== 整屏刷色（自动 Tile 分块 + DMA） ========== */

void LCD_DMA_FlushScreen(uint16_t color)
{
    uint16_t x_tiles = (LCD_W + LCD_TILE_W - 1) / LCD_TILE_W;
    uint16_t y_tiles = (LCD_H + LCD_TILE_H - 1) / LCD_TILE_H;

    // 预填充 tile
    LCD_DMA_FillTile(color);

    for(uint16_t ty = 0; ty < y_tiles; ty++) {
        for(uint16_t tx = 0; tx < x_tiles; tx++) {
            uint16_t x  = tx * LCD_TILE_W;
            uint16_t y  = ty * LCD_TILE_H;
            uint16_t xe = (x + LCD_TILE_W  - 1 < LCD_W) ? (x + LCD_TILE_W  - 1) : (LCD_W - 1);
            uint16_t ye = (y + LCD_TILE_H  - 1 < LCD_H) ? (y + LCD_TILE_H  - 1) : (LCD_H - 1);
            uint32_t count = (uint32_t)(xe - x + 1) * (ye - y + 1);

            LCD_DMA_SetWindow(x, y, xe, ye);
            spi_dma_start((uint8_t*)tile_buf, (uint16_t)(count * 2));
            LCD_DMA_Wait();   // 等这个 tile 发完再发下一个
        }
    }
    LCD_CS_Set();  // 保险：确保 CS 最终拉高
}

/* ================================================================
 *  SPI DMA 传输完成回调
 *  ================================================================ */
void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *hspi)
{
    if(hspi->Instance == SPI1)
    {
        LCD_CS_Set();        // 片选拉高
        dma_state = LCD_DMA_READY;
    }
}

/* ================================================================
 *  SPI DMA 传输错误回调
 *  ================================================================ */
void HAL_SPI_TxHalfCpltCallback(SPI_HandleTypeDef *hspi)
{
    /* 对于 NORMAL 模式的 DMA，半传输回调通常不需要处理 */
    (void)hspi;
}

void HAL_SPI_ErrorCallback(SPI_HandleTypeDef *hspi)
{
    if(hspi->Instance == SPI1)
    {
        LCD_CS_Set();
        dma_state = LCD_DMA_ERROR;
    }
}
