#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
自动修复 FreeRTOS port.c 与 CubeMX stm32h7xx_it.c 的中断处理函数冲突
=====================================================================

用法:
    python tools/fix_freertos_conflict.py          # 执行修复
    python tools/fix_freertos_conflict.py --undo    # 撤销修复

问题根源:
    CubeMX 在 stm32h7xx_it.c 中生成空的 PendSV_Handler / SVC_Handler / SysTick_Handler。
    FreeRTOSConfig.h 通过 #define 将 port.c 中的 FreeRTOS 函数名映射为这些 CMSIS 名,
    导致 port.c 编译出同名的"强符号"——与 CubeMX 空函数冲突 → 链接报 A1108E。

修复方法 (只改 CubeMX 文件):
    在 stm32h7xx_it.c 的 USER CODE BEGIN 0 中添加:
        #pragma weak PendSV_Handler
        #pragma weak SVC_Handler
        #pragma weak SysTick_Handler

    将 CubeMX 的三个函数改为弱符号, 这样 FreeRTOS port.c 的强符号
    (通过 FreeRTOSConfig.h #define 映射而来) 自动覆盖它们。
    向量表仍指向 CMSIS 名, 最终执行 FreeRTOS 的真正实现。

优势:
    - 不碰 startup.s (Keil 汇编文件)
    - 不碰 FreeRTOSConfig.h (#define 映射是对的)
    - 不碰 port.c (FreeRTOS 源码)
    - #pragma weak 写在 USER CODE 区域, CubeMX 重新生成也不会丢失
    - 改动最小, 一行脚本解决问题
"""

import sys
import re
import shutil
from pathlib import Path
from datetime import datetime

PROJECT_ROOT = Path(__file__).resolve().parent.parent
IT_FILE = PROJECT_ROOT / "Core" / "Src" / "stm32h7xx_it.c"
BACKUP_DIR = PROJECT_ROOT / "tools" / ".backup"

# 需要改为弱符号的三个中断处理函数
WEAK_HANDLERS = ["PendSV_Handler", "SVC_Handler", "SysTick_Handler"]

# 我们插入的内容标记, 用于检测是否已修复 / 撤销
FIX_MARKER = "/* fix_freertos_conflict.py: weak */"


def log(msg):
    try:
        print(f"[fix] {msg}")
    except UnicodeEncodeError:
        safe = msg.encode("ascii", errors="replace").decode("ascii")
        print(f"[fix] {safe}")


def backup_file(filepath):
    BACKUP_DIR.mkdir(parents=True, exist_ok=True)
    ts = datetime.now().strftime("%Y%m%d_%H%M%S")
    bak = BACKUP_DIR / f"{filepath.name}.{ts}.bak"
    shutil.copy2(str(filepath), str(bak))
    log(f"备份: {bak.name}")
    return bak


def find_latest_backup(filepath):
    matches = sorted(BACKUP_DIR.glob(f"{filepath.name}.*.bak"), reverse=True)
    return matches[0] if matches else None


# ===================================================================
#  修复: 在 stm32h7xx_it.c 的 USER CODE BEGIN 0 中插入 #pragma weak
# ===================================================================

def fix_it_file():
    """在 USER CODE BEGIN 0 中插入 #pragma weak 声明"""
    if not IT_FILE.exists():
        log(f"ERROR: {IT_FILE} 不存在")
        return False

    content = IT_FILE.read_text(encoding="utf-8")

    # 检查是否已经修复过
    if FIX_MARKER in content:
        log("stm32h7xx_it.c 已修复, 跳过")
        return True

    backup_file(IT_FILE)

    # 要插入的 pragma 块
    pragma_lines = "\n".join(f"#pragma weak {h}" for h in WEAK_HANDLERS)
    insert_block = (
        f"\n{FIX_MARKER}\n"
        f"/* 将 CubeMX 空中断处理函数设为弱符号, FreeRTOS 强符号自动覆盖 */\n"
        f"{pragma_lines}\n"
        f"{FIX_MARKER}\n"
    )

    # 定位 USER CODE BEGIN 0
    pattern = r'(/\*\s*USER CODE BEGIN 0\s*\*/)'
    match = re.search(pattern, content)
    if not match:
        log("ERROR: 未找到 USER CODE BEGIN 0, 无法修复")
        return False

    content = re.sub(pattern, rf'\1{insert_block}', content)

    IT_FILE.write_text(content, encoding="utf-8")
    log(f"[OK] stm32h7xx_it.c 已修复 — 添加 #pragma weak 到 USER CODE BEGIN 0")
    return True


# ===================================================================
#  撤销
# ===================================================================

def undo_fix():
    """从备份还原 stm32h7xx_it.c"""
    bak = find_latest_backup(IT_FILE)
    if not bak:
        log("没有找到备份, 尝试从文件中移除标记...")
        return remove_marker_from_file()
    shutil.copy2(str(bak), str(IT_FILE))
    log(f"[OK] 已还原: {bak.name} -> {IT_FILE.name}")
    return True


def remove_marker_from_file():
    """如果备份不可用, 直接从文件中移除标记块"""
    content = IT_FILE.read_text(encoding="utf-8")
    if FIX_MARKER not in content:
        log("文件中没有修复标记, 无需撤销")
        return True

    # 移除两个 FIX_MARKER 之间的内容 (包括标记行)
    pattern = re.compile(
        rf"\s*{re.escape(FIX_MARKER)}.*?{re.escape(FIX_MARKER)}\s*",
        re.DOTALL
    )
    content = pattern.sub("\n", content)
    content = re.sub(r"\n{3,}", "\n\n", content)
    IT_FILE.write_text(content, encoding="utf-8")
    log("[OK] 已从文件中移除 weak 标记")
    return True


# ===================================================================
#  主入口
# ===================================================================

def print_summary():
    print()
    print("=" * 60)
    print("  FreeRTOS <-> CubeMX 中断冲突修复完成")
    print("=" * 60)
    print()
    print("  修改文件: Core/Src/stm32h7xx_it.c")
    print("  修改内容: USER CODE BEGIN 0 添加 #pragma weak")
    print()
    for h in WEAK_HANDLERS:
        print(f"    #pragma weak {h:20s}  -- CubeMX 弱符号")
        print(f"    FreeRTOS port.c          -- 强符号 (自动覆盖)")
    print()
    print("  向量表不变 -> 仍指向标准 CMSIS 名")
    print("  链接器    -> 自动选择 FreeRTOS 强符号")
    print()
    print("  如需撤销: python tools/fix_freertos_conflict.py --undo")
    print()
    print("=" * 60)


def main():
    if len(sys.argv) > 1:
        if sys.argv[1] in ("--undo", "-u"):
            log("撤销修复...")
            undo_fix()
            return
        elif sys.argv[1] in ("--help", "-h"):
            print(__doc__)
            return
        else:
            log(f"未知参数: {sys.argv[1]}")
            return

    log("修复 FreeRTOS <-> CubeMX 中断冲突...")
    log(f"只修改: {IT_FILE.relative_to(PROJECT_ROOT)}")

    if fix_it_file():
        print_summary()
        log("提示: 清理并重新编译工程即可。")
    else:
        log("ERROR: 修复失败")


if __name__ == "__main__":
    main()
