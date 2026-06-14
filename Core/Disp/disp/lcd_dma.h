#ifndef __LCD_DMA_H
#define __LCD_DMA_H

#include <stdint.h>

/* ========== Tile 缓冲配置（32×32 = 2KB，完美适配64KB SRAM） ========== */
#define LCD_TILE_W      32
#define LCD_TILE_H      32
#define LCD_TILE_PX     (LCD_TILE_W * LCD_TILE_H)      // 1024 pixels
#define LCD_TILE_BYTES  (LCD_TILE_PX * 2)              // 2048 bytes

/* ========== DMA 传输状态 ========== */
typedef enum {
    LCD_DMA_READY = 0,
    LCD_DMA_BUSY,
    LCD_DMA_ERROR
} LCD_DMA_State;

/* ========== 初始化 ========== */
void LCD_DMA_Init(void);

/* ========== 单字节命令/数据（DMA方式，调用后会等待完成） ========== */
void LCD_DMA_WriteCMD(uint8_t cmd);
void LCD_DMA_WriteDATA8(uint8_t dat);

/* ========== 批量数据写入（真正的异步DMA） ========== */
void LCD_DMA_WriteBuf(uint8_t *buf, uint16_t len);

/* ========== 写寄存器组合命令：一个命令字节 + 批量数据（DMA） ========== */
void LCD_DMA_WriteReg(uint8_t cmd, uint8_t *data, uint16_t len);

/* ========== 写16位像素数据（RGB565） ========== */
void LCD_DMA_WritePixels(uint16_t *pixels, uint32_t count);

/* ========== 地址窗口（DMA优化版 - 全程CS不拉高） ========== */
void LCD_DMA_SetWindow(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2);

/* ========== 窗口+数据合并写入（最高性能：一次性完成窗口设置和数据填充） ========== */
void LCD_DMA_WriteWindow(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t *pixels);

/* ========== 同步函数 ========== */
void LCD_DMA_Wait(void);
uint8_t LCD_DMA_IsBusy(void);
LCD_DMA_State LCD_DMA_GetState(void);

/* ========== Tile 缓冲操作 ========== */
uint16_t* LCD_DMA_GetTileBuf(void);
void LCD_DMA_FillTile(uint16_t color);

/* ========== 重刷整屏（全DMA流水线） ========== */
void LCD_DMA_FlushScreen(uint16_t color);

#endif /* __LCD_DMA_H */
