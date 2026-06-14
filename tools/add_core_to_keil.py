#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
一键将指定源目录下的 .c/.h/.s 文件添加进 Keil MDK 工程 (.uvprojx)
=====================================================================

用法:
    # 基本用法 (自动在 MDK-ARM/ 下查找 uvprojx, 源目录为 Core/)
    python add_core_to_keil.py

    # 同步模式: 新增文件 + 自动移除已删除的文件
    python add_core_to_keil.py --sync
    python add_core_to_keil.py -s Core --sync

    # 指定项目根目录 (脚本不限于某个工程目录)
    python add_core_to_keil.py --project-dir D:/Projects/L431
    python add_core_to_keil.py -p ../F103

    # 指定工程文件和源目录
    python add_core_to_keil.py --uvprojx MDK-ARM/MyProject.uvprojx
    python add_core_to_keil.py -u MyProject.uvprojx -s Src

功能:
    1. 递归扫描指定源目录下所有子目录中的 .c / .h / .s 文件
    2. 按子目录结构在 .uvprojx 中创建同名 Group
    3. 将文件加入对应 Group (跳过已在工程中的文件)
    4. 自动更新编译器 Include Paths (添加含 .h 的目录)
    5. 保留工程中已有的所有 Group 和文件
    6. 自动备份原 .uvprojx
    7. [--sync] 同步模式: 自动移除源目录中已删除文件的工程条目, 清理空 Group

支持:
    - 任意深度的子目录嵌套
    - 正斜杠 / 路径 (Keil 兼容)
    - 只添加未入工程的新文件
    - [--sync] 双向同步: 新增 + 删除
    - ARMCC v5 / v6 均可
    - 跨项目通用 (不限于特定芯片或工程)

原理:
    直接文本操作 .uvprojx (XML), 避免 XML 解析器破坏 Keil 格式。
    添加: 在 </Groups> 之前插入新 Group 的 XML 块。
    删除: 匹配 <File> 块, 移除磁盘上不存在的文件条目, 清理空 Group。
"""

import os
import re
import sys
import shutil
import argparse
from pathlib import Path
from datetime import datetime

# ============ Keil FileType 编号 ============
FILETYPE_MAP = {
    ".c": "1",    # C source
    ".h": "5",    # Header text
    ".s": "2",    # Assembly
    ".S": "2",
}

# 不需要加入工程的扩展名
SKIP_EXTS = {".o", ".obj", ".lib", ".d", ".crf", ".dep", ".map"}

# 脚本所在目录 (用于定位默认备份目录)
SCRIPT_DIR = Path(__file__).resolve().parent


def log(msg):
    print(f"[add_to_keil] {msg}")


# ===================================================================
#  参数解析
# ===================================================================

def parse_args():
    parser = argparse.ArgumentParser(
        description="一键将指定源目录下的 .c/.h/.s 文件添加进 Keil MDK 工程 (.uvprojx)"
    )
    parser.add_argument(
        "--uvprojx", "-u",
        default=None,
        help="Keil 工程文件路径 (.uvprojx)。"
             "不指定时自动查找 MDK-ARM/ 下的 .uvprojx 文件。"
    )
    parser.add_argument(
        "--source-dir", "-s",
        default=None,
        help="要扫描的源代码目录 (默认: uvprojx 所在目录的父级/Core)"
    )
    parser.add_argument(
        "--backup-dir", "-b",
        default=None,
        help="备份目录 (默认: 脚本所在目录/.backup)"
    )
    parser.add_argument(
        "--project-dir", "-p",
        default=None,
        help="项目根目录 (默认: 当前工作目录)。"
             "脚本不再绑定到固定工程，可在任意位置运行。"
    )
    parser.add_argument(
        "--group-prefix", "-g",
        default=None,
        help="Group 名称前缀 (默认: 源目录名, 如 Core / Src / App)"
    )
    parser.add_argument(
        "--sync", "-c",
        action="store_true",
        help="同步模式: 新增文件, 同时移除源目录中已删除文件的工程条目, 清理空 Group。"
    )
    return parser.parse_args()


# ===================================================================
#  路径工具
# ===================================================================

def _relative_to(path, base):
    """
    计算 path 相对于 base 的路径, 使用正斜杠 (Keil 兼容)。
    跨驱动器时回退到绝对路径。
    """
    try:
        return os.path.relpath(str(path), str(base)).replace(os.sep, "/")
    except ValueError:
        # 跨驱动器时, 返回绝对路径
        return str(path).resolve().as_posix()


def auto_detect_uvprojx(project_root):
    """
    自动查找工程目录下的 .uvprojx 文件。
    优先查找 MDK-ARM/ 目录下的, 其次查找根目录下的。
    返回 Path 对象, 未找到时返回 None。
    """
    # 优先查找 MDK-ARM/ 下的
    mdk_dir = project_root / "MDK-ARM"
    if mdk_dir.is_dir():
        uvprojx_files = list(mdk_dir.glob("*.uvprojx"))
        if len(uvprojx_files) == 1:
            return uvprojx_files[0]
        elif len(uvprojx_files) > 1:
            names = ", ".join(p.name for p in uvprojx_files)
            log(f"WARNING: MDK-ARM/ 下找到多个 .uvprojx 文件 ({names}), 请用 --uvprojx 指定")
            return None

    # 回退: 查找当前目录 (脚本所在目录的父级) 下的
    root_uvprojx = list(project_root.glob("*.uvprojx"))
    if len(root_uvprojx) == 1:
        return root_uvprojx[0]
    elif len(root_uvprojx) > 1:
        names = ", ".join(p.name for p in root_uvprojx)
        log(f"WARNING: 工程根目录下找到多个 .uvprojx 文件 ({names}), 请用 --uvprojx 指定")
        return None

    return None


def resolve_paths(args):
    """
    解析并规范化所有路径。
    返回: (uvprojx_path, uvprojx_dir, source_dir, backup_dir, group_prefix)
    """
    # 定位项目根目录: 优先 --project-dir, 其次当前工作目录
    # 不再绑死在 SCRIPT_DIR.parent, 脚本可在任意位置运行
    if args.project_dir:
        project_root = Path(args.project_dir).resolve()
    else:
        project_root = Path.cwd()

    # ---------- 定位 .uvprojx 文件 ----------
    if args.uvprojx:
        uvprojx_path = Path(args.uvprojx).resolve()
        if not uvprojx_path.exists():
            log(f"ERROR: 找不到工程文件: {uvprojx_path}")
            sys.exit(1)
    else:
        log("未指定 --uvprojx, 尝试自动检测...")
        uvprojx_path = auto_detect_uvprojx(project_root)
        if uvprojx_path is None:
            log("ERROR: 无法自动检测 .uvprojx 文件, 请用 --uvprojx 指定工程文件路径")
            sys.exit(1)
        log(f"自动检测到工程文件: {uvprojx_path}")

    uvprojx_dir = uvprojx_path.parent.resolve()

    # ---------- 源目录 ----------
    if args.source_dir:
        source_dir = Path(args.source_dir).resolve()
    else:
        source_dir = uvprojx_dir.parent / "Core"

    if not source_dir.exists():
        log(f"ERROR: 源目录不存在: {source_dir}")
        log(f"提示: 用 --source-dir / -s 指定正确的源目录")
        sys.exit(1)

    # ---------- 备份目录 ----------
    if args.backup_dir:
        backup_dir = Path(args.backup_dir).resolve()
    else:
        backup_dir = SCRIPT_DIR / ".backup"

    # ---------- Group 前缀 ----------
    group_prefix = args.group_prefix if args.group_prefix else source_dir.name

    return uvprojx_path, uvprojx_dir, source_dir, backup_dir, group_prefix


# ===================================================================
#  文件操作
# ===================================================================

def backup_file(filepath, backup_dir):
    """备份原文件到备份目录 (带时间戳)"""
    backup_dir.mkdir(parents=True, exist_ok=True)
    timestamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    bak_name = f"{filepath.name}.{timestamp}.bak"
    bak_path = backup_dir / bak_name
    shutil.copy2(str(filepath), str(bak_path))
    log(f"备份: {bak_path.name}")
    return bak_path


def get_file_type(ext):
    return FILETYPE_MAP.get(ext.lower(), "5")


def scan_source_files(source_dir, uvprojx_dir):
    """
    扫描源目录下所有 .c/.h/.s 文件

    返回: [(group_name, file_name, file_type, file_path_keil), ...]

    group_name:      相对于 source_dir 的目录 (如 "Inc", "Src", "Src/subdir")
                      空字符串表示 source_dir 根目录下的文件
    file_path_keil:  从 uvprojx_dir 到文件的相对路径 (如 "../Core/Inc/main.h")
    """
    results = []
    if not source_dir.exists():
        log(f"ERROR: 源目录不存在: {source_dir}")
        return results

    for entry in sorted(source_dir.rglob("*")):
        if not entry.is_file():
            continue
        ext = entry.suffix.lower()
        if ext in SKIP_EXTS or ext not in FILETYPE_MAP:
            continue

        # 相对于 source_dir 的父目录
        try:
            rel_parent = entry.parent.relative_to(source_dir)
        except ValueError:
            continue

        group_name = str(rel_parent).replace(os.sep, "/")
        if group_name == ".":
            group_name = ""

        file_name = entry.name
        file_type = get_file_type(ext)

        # Keil 路径: 从 uvprojx_dir 到文件, 用正斜杠
        file_path_keil = _relative_to(entry, uvprojx_dir)

        results.append((group_name, file_name, file_type, file_path_keil))

    return results


# ===================================================================
#  XML 生成
# ===================================================================

def build_group_xml(group_name, files):
    """
    生成 Group 的 XML 文本块

    <Group>
        <GroupName>Core/Inc</GroupName>
        <Files>
            <File>
                <FileName>main.h</FileName>
                <FileType>5</FileType>
                <FilePath>../Core/Inc/main.h</FilePath>
            </File>
            ...
        </Files>
    </Group>
    """
    lines = []
    lines.append("        <Group>")
    lines.append(f"            <GroupName>{group_name}</GroupName>")
    lines.append("            <Files>")

    for fname, ftype, fpath in files:
        lines.append("                <File>")
        lines.append(f"                    <FileName>{fname}</FileName>")
        lines.append(f"                    <FileType>{ftype}</FileType>")
        lines.append(f"                    <FilePath>{fpath}</FilePath>")
        lines.append("                </File>")

    lines.append("            </Files>")
    lines.append("        </Group>")
    return "\n".join(lines)


def extract_all_existing_paths(content):
    """
    从 uvprojx 内容中提取所有已存在的 FilePath。
    用于去重判断。
    """
    paths = set()
    for m in re.finditer(r'<FilePath>([^<]+)</FilePath>', content):
        paths.add(m.group(1).strip())
    return paths


# ===================================================================
#  同步: 移除已删除文件的条目
# ===================================================================

def remove_orphan_files(content, source_dir, uvprojx_dir):
    """
    删除 .uvprojx 内容中引用已不存在文件的 <File> 条目
    (仅限 source_dir 范围内的文件，不碰 Drivers/Middlewares 等)。
    同时清理因此变空的 <Files> 和 <Group>。

    返回: (modified_content, removed_file_count, removed_group_count)
    """
    source_dir = source_dir.resolve()
    removed_files = 0
    removed_groups = 0

    # 1) 移除 <File> 块: 文件不存在于 source_dir 下时删除
    def drop_missing(m):
        nonlocal removed_files
        block = m.group(0)
        fp_m = re.search(r'<FilePath>([^<]+)</FilePath>', block)
        if not fp_m:
            return block
        fpath = fp_m.group(1).strip()
        full = (uvprojx_dir / fpath).resolve()
        try:
            full.relative_to(source_dir)
        except ValueError:
            return block               # 不在源目录范围内 → 保留
        if not full.exists():
            removed_files += 1
            return ""
        return block

    content = re.sub(r'<File>.*?</File>', drop_missing, content, flags=re.DOTALL)

    # 2) 清理空的 <Files></Files>
    content = re.sub(r'<Files>\s*</Files>', '', content, flags=re.DOTALL)

    # 3) 清理空的 <Group> (只剩 GroupName 没有 Files)
    def count_empty(m):
        nonlocal removed_groups
        removed_groups += 1
        return ""
    content = re.sub(
        r'<Group>\s*<GroupName>[^<]+</GroupName>\s*</Group>',
        count_empty, content, flags=re.DOTALL
    )

    return content, removed_files, removed_groups


# ===================================================================
#  Include Path 更新
# ===================================================================

def ensure_include_paths(content, source_files, uvprojx_dir, source_dir):
    """
    确保所有包含 .h 文件的源目录子目录都出现在
    <VariousControls> 的 <IncludePath> 中。
    """
    # 收集包含 .h 的目录 (非根目录)
    header_dirs = set()
    for group_name, fname, ftype, fpath in source_files:
        if ftype == "5" and group_name:  # .h file, not in root
            header_dirs.add(group_name)

    if not header_dirs:
        return content

    # 找到 <VariousControls> 中的 <IncludePath>
    # 使用非贪婪 .*? 匹配中间任意内容 (兼容自闭合 / 分离闭合各种格式)
    pattern = (
        r'(<VariousControls>'
        r'.*?'
        r'<IncludePath>)'
        r'([^<]*)'
        r'(</IncludePath>)'
    )
    match = re.search(pattern, content, flags=re.DOTALL)
    if not match:
        log("WARNING: 未找到 IncludePath 位置, 跳过 Include 路径更新")
        return content

    prefix = match.group(1)
    current_paths_str = match.group(2)
    suffix = match.group(3)

    existing = set(p.strip() for p in current_paths_str.split(";") if p.strip())
    added = []

    for d in sorted(header_dirs):
        # Header 目录的路径: 从 uvprojx_dir 到 source_dir/<d>
        header_abs = (source_dir / d).resolve()
        keil_path = _relative_to(header_abs, uvprojx_dir)
        if keil_path not in existing:
            existing.add(keil_path)
            added.append(keil_path)

    if added:
        new_paths_str = ";".join(sorted(existing))
        content = content.replace(
            match.group(0),
            f"{prefix}{new_paths_str}{suffix}"
        )
        log(f"已添加 Include 路径: {', '.join(added)}")
    else:
        log("IncludePath 无需更新")

    return content


# ===================================================================
#  主流程
# ===================================================================

def main():
    args = parse_args()

    uvprojx_path, uvprojx_dir, source_dir, backup_dir, group_prefix = resolve_paths(args)

    log(f"项目根目录: {source_dir.parent}")
    log(f"工程文件:   {uvprojx_path}")
    log(f"源目录:     {source_dir}")
    log(f"Group 前缀: {group_prefix}")
    log(f"备份目录:   {backup_dir}")

    # ---------- 扫描文件 ----------
    source_files = scan_source_files(source_dir, uvprojx_dir)
    log(f"源目录下共找到 {len(source_files)} 个可添加文件")

    # ---------- 读入 uvprojx ----------
    backup_file(uvprojx_path, backup_dir)
    content = uvprojx_path.read_text(encoding='utf-8')

    # ---------- [--sync] 移除已删除文件 ----------
    if args.sync:
        content, removed_files, removed_groups = remove_orphan_files(
            content, source_dir, uvprojx_dir
        )
        if removed_files:
            log(f"同步: 移除 {removed_files} 个已删除文件的条目")
        if removed_groups:
            log(f"同步: 清理 {removed_groups} 个空 Group")
        if not removed_files and not removed_groups:
            log("同步: 无需要清理的条目")

    # ---------- 提取已有路径用于去重 ----------
    existing_paths = extract_all_existing_paths(content)
    log(f"工程中已有 {len(existing_paths)} 个文件")

    # ---------- 按目录分组, 跳过已在工程中的文件 ----------
    groups_dict = {}
    for grp, fname, ftype, fpath in source_files:
        if fpath in existing_paths:
            continue  # 跳过已在工程中的文件
        key = f"{group_prefix}/{grp}" if grp else group_prefix
        if key not in groups_dict:
            groups_dict[key] = []
        groups_dict[key].append((fname, ftype, fpath))

    if not groups_dict:
        log("所有文件已在工程中, 无需添加")
        # 仍然检查 IncludePath (可能有新增的 header 目录)
        content = ensure_include_paths(content, source_files, uvprojx_dir, source_dir)
        uvprojx_path.write_text(content, encoding='utf-8')
        return

    # ---------- 生成新 Group XML 块 ----------
    new_groups_xml = ""
    for grp_name in sorted(groups_dict.keys()):
        files = groups_dict[grp_name]
        if not files:
            continue
        group_xml = build_group_xml(grp_name, files)
        new_groups_xml += group_xml + "\n"
        log(f"新建 Group: {grp_name} ({len(files)} 个文件)")

    # ---------- 在 </Groups> 之前插入 ----------
    insert_pos = content.rfind("</Groups>")
    if insert_pos < 0:
        log("ERROR: 未找到 </Groups> 标签, 工程文件格式可能不支持")
        sys.exit(1)

    content = content[:insert_pos] + new_groups_xml + content[insert_pos:]

    # ---------- 更新 IncludePath ----------
    content = ensure_include_paths(content, source_files, uvprojx_dir, source_dir)

    # ---------- 写回 ----------
    uvprojx_path.write_text(content, encoding='utf-8')

    total_new = sum(len(v) for v in groups_dict.values())
    log(f"\n====== 完成 ======")
    log(f"新增文件:        {total_new}")
    log(f"新建 Group:      {len(groups_dict)}")
    log(f"已存在跳过:      {len(source_files) - total_new}")
    log(f"\n请在 Keil 中: Project → Manage → Manage Project Items 刷新显示。")


if __name__ == "__main__":
    main()
