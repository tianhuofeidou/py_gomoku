#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""校验 SHA256SUMS.txt 与本地资产是否一致。

默认读取 dist/SHA256SUMS.txt 并校验其中全部条目；可用 --require 要求指定
资产名存在（支持通配符），可用 --strict-extra 检查目录内是否有未列入清单
的普通文件。本脚本不下载、不上传、不联网，校验失败返回非零退出码。
"""
from __future__ import annotations

import argparse
import fnmatch
import sys
from pathlib import Path

try:
    from ._common import (ROOT, configure_stdio, eprint, read_manifest,
                          sha256_file)
except ImportError:
    from _common import ROOT, configure_stdio, eprint, read_manifest, sha256_file


def main(argv=None) -> int:
    configure_stdio()
    parser = argparse.ArgumentParser(description='校验 SHA256SUMS.txt 与资产文件')
    parser.add_argument('--manifest', default=None,
                        help='SHA256SUMS.txt 路径，默认 <dir>/SHA256SUMS.txt')
    parser.add_argument('--dir', default=None,
                        help='资产目录，默认 dist（仓库根下）')
    parser.add_argument('--require', action='append', default=[],
                        metavar='NAME',
                        help='必须存在于清单且校验通过的资产名，可重复；支持 * ? 通配符')
    parser.add_argument('--strict-extra', action='store_true',
                        help='若资产目录内存在清单外的普通文件则失败（清单自身除外）')
    args = parser.parse_args(argv)

    if args.dir:
        base_dir = Path(args.dir)
        if not base_dir.is_absolute():
            base_dir = Path.cwd() / base_dir
        base_dir = base_dir.resolve()
    elif args.manifest:
        base_dir = Path(args.manifest).resolve().parent
    else:
        base_dir = (ROOT / 'dist').resolve()

    manifest_path = Path(args.manifest) if args.manifest else base_dir / 'SHA256SUMS.txt'
    if not manifest_path.is_absolute():
        manifest_path = Path.cwd() / manifest_path
    manifest_path = manifest_path.resolve()

    if not manifest_path.is_file():
        eprint(f'[assets] 清单不存在: {manifest_path}')
        return 2
    try:
        entries = read_manifest(manifest_path)
    except (OSError, ValueError) as exc:
        eprint(f'[assets] 读取清单失败: {exc}')
        return 2

    errors: list[str] = []
    for name, expected in sorted(entries.items()):
        path = manifest_path.parent / name
        if not path.is_file():
            errors.append(f'缺少文件: {name}')
            continue
        try:
            actual = sha256_file(path)
        except OSError as exc:
            errors.append(f'读取失败: {name}: {exc}')
            continue
        if actual != expected:
            errors.append(f'SHA256 不匹配: {name}（清单 {expected}，实际 {actual}）')

    for pattern in args.require:
        matches = [name for name in entries if fnmatch.fnmatchcase(name, pattern)]
        if not matches:
            errors.append(f'清单缺少必需资产: {pattern}')

    if args.strict_extra:
        listed = set(entries)
        for path in sorted(manifest_path.parent.iterdir()):
            if not path.is_file():
                continue
            if path.resolve() == manifest_path:
                continue
            rel = path.name
            if rel not in listed:
                errors.append(f'资产目录存在未列入清单的文件: {rel}')

    if errors:
        eprint(f'[assets] 校验失败，共 {len(errors)} 项:')
        for item in errors:
            eprint('  - ' + item)
        return 1
    print(f'[assets] 校验通过：{len(entries)} 个条目，清单 {manifest_path}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
