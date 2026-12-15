#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""配置并构建根 CMake 原生目标（三平台通用）。

默认构建 CMake 默认全部目标（包含公共契约目标 gomoku_core、pbrain-gomoku、
gomoku-service，以及 CTest 所需测试可执行文件）；--target 可只构建指定目标。
脚本只创建/使用构建目录，不修改源码、不删除已有构建目录、不联网安装依赖。
实际编译/测试由集成验收（accept）统一执行。
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

try:
    from ._common import (NATIVE_EXES, ROOT, configure_stdio, eprint,
                          ensure_native_contract, find_binary, platform_tag,
                          run_command)
except ImportError:  # 直接以脚本方式运行：python scripts/native/build_native.py
    from _common import (NATIVE_EXES, ROOT, configure_stdio, eprint,
                         ensure_native_contract, find_binary, platform_tag,
                         run_command)


def main(argv=None) -> int:
    configure_stdio()
    parser = argparse.ArgumentParser(description='构建原生 gomoku_core 与协议/服务可执行文件')
    parser.add_argument('--build-dir', default=None,
                        help='构建目录，默认 build/native/<平台>')
    parser.add_argument('--config', default='Release', help='构建配置，默认 Release')
    parser.add_argument('--generator', default=None, help='传给 cmake -G 的生成器')
    parser.add_argument('--jobs', '-j', type=int, default=2,
                        help='并行构建数，默认 2（受控资源上限）')
    parser.add_argument('--cmake', default='cmake', help='cmake 可执行文件，默认 PATH 中的 cmake')
    parser.add_argument('--skip-configure', action='store_true',
                        help='跳过 configure，复用已有构建目录')
    parser.add_argument('--skip-build', action='store_true',
                        help='只做配置与契约检查，不调用 cmake --build')
    parser.add_argument('--target', action='append', default=None,
                        help='只构建指定目标（可重复）；默认构建 CMake 默认全部目标以包含 CTest 测试')
    parser.add_argument('--cmake-arg', action='append', default=[],
                        help='追加传给 cmake -S 的参数，例如 -DGOMOKU_PYTHON_REFERENCE_ROOT=...')
    args = parser.parse_args(argv)

    if args.jobs < 1:
        eprint('--jobs 必须 >= 1')
        return 2

    root = ROOT
    try:
        ensure_native_contract(root)
    except RuntimeError as exc:
        eprint(str(exc))
        return 2

    if args.build_dir:
        build_dir = Path(args.build_dir)
        if not build_dir.is_absolute():
            build_dir = Path.cwd() / build_dir
    else:
        build_dir = root / 'build' / 'native' / platform_tag()
    build_dir = build_dir.resolve()

    targets = args.target or None

    if not args.skip_configure:
        configure_cmd = [
            args.cmake,
            '-S', str(root),
            '-B', str(build_dir),
            f'-DCMAKE_BUILD_TYPE={args.config}',
            f'-DGOMOKU_PYTHON={sys.executable}',
        ]
        if args.generator:
            configure_cmd.extend(['-G', args.generator])
        configure_cmd.extend(args.cmake_arg)
        code = run_command(configure_cmd)
        if code != 0:
            eprint(f'[build_native] CMake configure 失败，退出码 {code}')
            return code if code > 0 else 1
    elif not (build_dir / 'CMakeCache.txt').is_file():
        eprint(f'--skip-configure 需要已配置的构建目录: {build_dir}/CMakeCache.txt 不存在')
        return 2

    if not args.skip_build:
        build_cmd = [
            args.cmake,
            '--build', str(build_dir),
            '--config', args.config,
            '--parallel', str(args.jobs),
        ]
        if targets:
            build_cmd.extend(['--target', *targets])
        code = run_command(build_cmd)
        if code != 0:
            eprint(f'[build_native] 构建失败，退出码 {code}')
            return code if code > 0 else 1

    print(f'[build_native] 构建目录: {build_dir}')
    target_desc = ', '.join(targets) if targets else '全部默认目标（含测试可执行文件）'
    print(f'[build_native] 平台: {platform_tag()}，配置: {args.config}，目标: {target_desc}')
    for name in NATIVE_EXES:
        if targets is not None and name not in targets:
            continue
        found = find_binary(build_dir, name, args.config)
        if found is None:
            eprint(f'[build_native] 构建结束但未找到可执行文件: {name}')
            return 4
        print(f'[build_native] {name}: {found}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
