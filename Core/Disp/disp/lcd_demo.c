#include "lcd_demo.h"
#include "lcd_init.h"
#include "LCD_UI.h"
#include "lcd_dma.h"

/* ===================================================================
 *  简易 LCG 伪随机数生成器（不依赖 stdlib）
 * =================================================================== */
static uint32_t lcg_seed = 1;

static void lcg_srand(uint32_t seed)
{
    lcg_seed = seed;
}

static uint32_t lcg_rand(void)
{
    lcg_seed = lcg_seed * 1103515245 + 12345;
    return (lcg_seed >> 16) & 0x7FFF;
}

/* ===================================================================
 *  生成随机 RGB565 颜色（亮色系）
 * =================================================================== */
static uint16_t random_bright_color(void)
{
    /* 让 R/G/B 至少有一些强度，避免太暗 */
    uint8_t r = 4 + (lcg_rand() % 28);   // 4..31  (5-bit)
    uint8_t g = 8 + (lcg_rand() % 48);   // 8..55  (6-bit)
    uint8_t b = 4 + (lcg_rand() % 28);   // 4..31  (5-bit)
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* ===================================================================
 *  整数转字符串（简易版，不依赖 stdio）
 * =================================================================== */
static char* int_to_str(uint32_t num, char *buf)
{
    char tmp[12];
    uint8_t i = 0, j = 0;

    if(num == 0) {
        buf[0] = '0';
        buf[1] = '\0';
        return buf;
    }

    while(num > 0) {
        tmp[i++] = '0' + (num % 10);
        num /= 10;
    }

    while(i > 0) {
        buf[j++] = tmp[--i];
    }
    buf[j] = '\0';
    return buf;
}

/* ===================================================================
 *  Demo 主函数
 *
 *  屏幕布局 (128×160, USE_HORIZONTAL=1)：
 *
 *   ┌─────────────────────────────┐  y=0
 *   │        黄色状态栏 32px       │
 *   ├──────┬──┬───────────────────┤  y=32
 *   │      │  │                   │
 *   │ 计数器│  │   随机色块区域    │
 *   │ cnt++│  │                   │
 *   │      │  │                   │
 *   │      │  │                   │
 *   ├──────┴──┴───────────────────┤  y=159
 *   x=0   x=62│x=65             x=127
 *              2px 分割线
 * =================================================================== */
void LCD_Demo_Run(void)
{
    /* ---------- 布局常量 ---------- */
    const uint16_t TOP_H     = 32;          // 顶部黄色区域高度
    const uint16_t DIV_X     = 63;          // 分割线起点 x
    const uint16_t LEFT_X1   = 5;           // 计数器显示区域左
    const uint16_t LEFT_X2   = 58;          // 计数器显示区域右
    const uint16_t LEFT_Y    = 65;          // 计数器显示区域 y
    const uint16_t RIGHT_X1  = 66;          // 色块区域左边界
    const uint16_t RIGHT_X2  = 126;         // 色块区域右边界
    const uint16_t RIGHT_Y1  = 36;          // 色块区域上边界
    const uint16_t RIGHT_Y2  = 156;         // 色块区域下边界

    uint32_t cnt = 0;
    char str_buf[12];
    uint8_t frame_count = 0;

    /* ================================================================
     *  第1步：画静态背景（全部使用 DMA 优化后的 LCD_Fill）
     * ================================================================ */
    LCD_Fill(0, 0, LCD_W - 1, TOP_H - 1, YELLOW);          // 顶栏黄色
    LCD_Fill(0, TOP_H, LCD_W - 1, LCD_H - 1, BLACK);       // 下半部分黑色
    LCD_Fill(DIV_X, TOP_H, DIV_X + 1, LCD_H - 1, GRAY);    // 分割线 2px 灰

    /* ================================================================
     *  第2步：顶栏显示标题
     * ================================================================ */
    LCD_ShowString(20, 8, "DEMO", BLACK, YELLOW, 16, 0);

    /* ================================================================
     *  第3步：无限循环动态效果
     * ================================================================ */
    while(1)
    {
        cnt++;

        /* ---------- 左半边：计数器 ---------- */
        // 清除上一帧的数字区域（全黑）
        LCD_Fill(LEFT_X1, LEFT_Y, LEFT_X2, LEFT_Y + 31, BLACK);
        // 显示新的计数值（青色大字 32 号字）
        int_to_str(cnt, str_buf);
        LCD_ShowString(LEFT_X1, LEFT_Y, str_buf, CYAN, BLACK, 32, 0);

        /* ---------- 右半边：随机色块 ---------- */
        // 每5帧清空一次色块区域，避免叠满
        if(frame_count % 5 == 0) {
            LCD_Fill(RIGHT_X1, RIGHT_Y1, RIGHT_X2, RIGHT_Y2, BLACK);
        }

        // 每次刷新 3~6 个随机色块
        uint8_t block_cnt = 3 + (lcg_rand() % 4);
        for(uint8_t i = 0; i < block_cnt; i++)
        {
            // 随机位置 + 随机尺寸
            uint16_t bx = RIGHT_X1 + (lcg_rand() % (RIGHT_X2 - RIGHT_X1 - 16));
            uint16_t by = RIGHT_Y1 + (lcg_rand() % (RIGHT_Y2 - RIGHT_Y1 - 16));
            uint16_t bw = 8 + (lcg_rand() % 20);   // 8..27 px
            uint16_t bh = 8 + (lcg_rand() % 20);   // 8..27 px

            // 边界裁剪
            if(bx + bw > RIGHT_X2) bw = RIGHT_X2 - bx;
            if(by + bh > RIGHT_Y2) bh = RIGHT_Y2 - by;

            // 随机亮色，用 DMA 优化的 Fill 写入
            LCD_Fill(bx, by, bx + bw, by + bh, random_bright_color());
        }

        /* ---------- 跑帧计数 ---------- */
        frame_count++;

        /* ---------- 延时（主频 80MHz，DMA 传输不占CPU） ---------- */
        HAL_Delay(180);
    }
}


