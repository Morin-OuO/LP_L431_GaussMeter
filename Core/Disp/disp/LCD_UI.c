#include "lcd_init.h"
#include "lcd_dma.h"
#include "lcdfont.h"

/* ===================================================================
 *  LCD_DrawPoint - 画一个点
 *  单像素写，DMA开销比收益大，但为了一致性走DMA WriteWindow（CS全程低）
 * =================================================================== */
void LCD_DrawPoint(uint16_t x, uint16_t y, uint16_t color)
{
    LCD_DMA_WriteWindow(x, y, x, y, &color);
    LCD_DMA_Wait();
}

/* ===================================================================
 *  LCD_Fill - 填充矩形区域（全DMA，tile分块）
 * =================================================================== */
void LCD_Fill(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color)
{
    uint32_t pixels = (uint32_t)(x2 - x1 + 1) * (y2 - y1 + 1);
    uint16_t *tile = LCD_DMA_GetTileBuf();

    // 预填充 tile 缓冲
    for(uint16_t i = 0; i < LCD_TILE_PX; i++) {
        tile[i] = color;
    }

    // 设置窗口（CS 保持低）
    LCD_DMA_SetWindow(x1, y1, x2, y2);

    // 分块 DMA 发送
    while(pixels > 0) {
        uint32_t chunk = (pixels > LCD_TILE_PX) ? LCD_TILE_PX : pixels;
        LCD_DMA_WritePixels(tile, (uint16_t)chunk);
        LCD_DMA_Wait();
        pixels -= chunk;
    }
    LCD_CS_Set();   // 确保 CS 最终拉高
}

/* ===================================================================
 *  LCD_Clear - 清屏（全DMA）
 * =================================================================== */
void LCD_Clear(uint16_t color)
{
    LCD_Fill(0, 0, LCD_W - 1, LCD_H - 1, color);
}

/* ===================================================================
 *  LCD_DrawLine - Bresenham 画线算法
 *  注：每次 DrawPoint 通信量很小，不适合 DMA 批量优化，
 *  但 DrawPoint 本身已走 DMA，每个点也释放了 CPU
 * =================================================================== */
void LCD_DrawLine(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color)
{
    uint16_t t;
    int xerr = 0, yerr = 0, delta_x, delta_y, distance;
    int incx, incy, uRow, uCol;

    delta_x = x2 - x1;
    delta_y = y2 - y1;
    uRow = x1;
    uCol = y1;

    if(delta_x > 0) incx = 1;
    else if(delta_x == 0) incx = 0;
    else { incx = -1; delta_x = -delta_x; }

    if(delta_y > 0) incy = 1;
    else if(delta_y == 0) incy = 0;
    else { incy = -1; delta_y = -delta_y; }

    if(delta_x > delta_y) distance = delta_x;
    else distance = delta_y;

    for(t = 0; t <= distance + 1; t++)
    {
        LCD_DrawPoint(uRow, uCol, color);
        xerr += delta_x;
        yerr += delta_y;
        if(xerr > distance)
        {
            xerr -= distance;
            uRow += incx;
        }
        if(yerr > distance)
        {
            yerr -= distance;
            uCol += incy;
        }
    }
}

/* ===================================================================
 *  LCD_ShowChar - 显示一个 ASCII 字符
 *
 *  mode=0（非叠加）：预渲染整字符到缓冲 → 一次 DMA 刷入，性能极高
 *  mode=1（叠加）：保留原来的逐点绘制
 * =================================================================== */
void LCD_ShowChar(uint16_t x, uint16_t y, uint8_t num, uint16_t fc, uint16_t bc, uint8_t sizey, uint8_t mode)
{
    uint8_t temp, sizex, t, m = 0;
    uint16_t i, TypefaceNum;
    uint16_t x0 = x;

    sizex = sizey / 2;
    TypefaceNum = (sizex / 8 + ((sizex % 8) ? 1 : 0)) * sizey;
    num = num - ' ';

    if(!mode)
    {
        /* ---------- 非叠加模式：预渲染到 tile 缓冲 + DMA 批量写 ---------- */
        uint16_t *buf = LCD_DMA_GetTileBuf();   // 复用 tile 缓冲（在 .bss 段，不在栈上）
        uint16_t idx = 0;

        LCD_Address_Set(x, y, x + sizex - 1, y + sizey - 1);

        for(i = 0; i < TypefaceNum; i++)
        {
            if(sizey == 12)      temp = ascii_1206[num][i];
            else if(sizey == 16) temp = ascii_1608[num][i];
            else if(sizey == 24) temp = ascii_2412[num][i];
            else if(sizey == 32) temp = ascii_3216[num][i];
            else return;

            for(t = 0; t < 8; t++)
            {
                if(temp & (0x01 << t)) buf[idx++] = fc;
                else                   buf[idx++] = bc;

                m++;
                if(m % sizex == 0) { m = 0; break; }
            }
        }

        // 用 DMA 一次性刷入字符区域
        LCD_DMA_WriteBuf((uint8_t*)buf, idx * 2);
        LCD_DMA_Wait();
    }
    else
    {
        /* ---------- 叠加模式（透明背景）：逐点绘制，保持原样 ---------- */
        for(i = 0; i < TypefaceNum; i++)
        {
            if(sizey == 12)      temp = ascii_1206[num][i];
            else if(sizey == 16) temp = ascii_1608[num][i];
            else if(sizey == 24) temp = ascii_2412[num][i];
            else if(sizey == 32) temp = ascii_3216[num][i];
            else return;

            for(t = 0; t < 8; t++)
            {
                if(temp & (0x01 << t)) LCD_DrawPoint(x, y, fc);
                x++;
                if((x - x0) == sizex)
                {
                    x = x0;
                    y++;
                    break;
                }
            }
        }
    }
}

/* ===================================================================
 *  LCD_ShowString - 显示 ASCII 字符串
 *  内部已通过 ShowChar 的 DMA 优化获得性能提升
 * =================================================================== */
void LCD_ShowString(uint16_t x, uint16_t y, const char *p, uint16_t fc, uint16_t bc, uint8_t sizey, uint8_t mode)
{
    while(*p != '\0')
    {
        LCD_ShowChar(x, y, *p, fc, bc, sizey, mode);
        x += sizey / 2;
        p++;
    }
}

/* ===================================================================
 *  LCD_ShowChinese - 显示汉字
 *  mode=0：预渲染+DMA；mode=1：逐点绘制
 * =================================================================== */
void LCD_ShowChinese(uint16_t x, uint16_t y, const char *chinese, uint16_t fc, uint16_t bc, uint8_t sizey, uint8_t mode)
{
    uint8_t temp, t, m = 0;
    uint16_t i, TypefaceNum;
    uint16_t x0 = x;
    TypefaceNum = (sizey / 8 + ((sizey % 8) ? 1 : 0)) * sizey;

    // 字库索引匹配
    uint16_t font_index = 0;
    uint8_t match = 0;

    for(font_index = 0; font_index < 20; font_index++)
    {
        if(sizey == 12 && tfont12[font_index].Index[0] == chinese[0] && tfont12[font_index].Index[1] == chinese[1]) { match = 1; break; }
        if(sizey == 16 && tfont16[font_index].Index[0] == chinese[0] && tfont16[font_index].Index[1] == chinese[1]) { match = 1; break; }
        if(sizey == 24 && tfont24[font_index].Index[0] == chinese[0] && tfont24[font_index].Index[1] == chinese[1]) { match = 1; break; }
        if(sizey == 32 && tfont32[font_index].Index[0] == chinese[0] && tfont32[font_index].Index[1] == chinese[1]) { match = 1; break; }
    }

    if(!match) return;

    if(!mode)
    {
        /* ---------- 非叠加模式：预渲染到 tile 缓冲 + DMA ---------- */
        uint16_t *buf = LCD_DMA_GetTileBuf();   // 复用 tile 缓冲（.bss 段，安全）
        uint16_t idx = 0;

        LCD_Address_Set(x, y, x + sizey - 1, y + sizey - 1);

        for(i = 0; i < TypefaceNum; i++)
        {
            if(sizey == 12)      temp = tfont12[font_index].Msk[i];
            else if(sizey == 16) temp = tfont16[font_index].Msk[i];
            else if(sizey == 24) temp = tfont24[font_index].Msk[i];
            else if(sizey == 32) temp = tfont32[font_index].Msk[i];

            for(t = 0; t < 8; t++)
            {
                if(temp & (0x01 << t)) buf[idx++] = fc;
                else                   buf[idx++] = bc;

                m++;
                if(m % sizey == 0) { m = 0; break; }
            }
        }

        LCD_DMA_WriteBuf((uint8_t*)buf, idx * 2);
        LCD_DMA_Wait();
    }
    else
    {
        /* ---------- 叠加模式：逐点绘制 ---------- */
        for(i = 0; i < TypefaceNum; i++)
        {
            if(sizey == 12)      temp = tfont12[font_index].Msk[i];
            else if(sizey == 16) temp = tfont16[font_index].Msk[i];
            else if(sizey == 24) temp = tfont24[font_index].Msk[i];
            else if(sizey == 32) temp = tfont32[font_index].Msk[i];

            for(t = 0; t < 8; t++)
            {
                if(temp & (0x01 << t)) LCD_DrawPoint(x, y, fc);
                x++;
                if((x - x0) == sizey)
                {
                    x = x0;
                    y++;
                    break;
                }
            }
        }
    }
}
