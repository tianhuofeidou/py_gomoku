#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把已构建的原生协议/服务可执行文件打包为平台资产并写入 SHA256SUMS.txt。

资产命名：
  gomoku-native-<version>-win64.zip
  gomoku-native-<version>-macos.zip
  gomoku-native-<version>-linux.tar.gz
归档内容：pbrain-gomoku(.exe)、gomoku-service(.exe)、SHA256SUMS.txt。
本脚本只写本地构建/分发目录，不上传、不发布、不联网、不修改源码。
"""
from __future__ import annotations

import argparse
import io
import os
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

try:
    from ._common import (DEFAULT_VERSION, NATIVE_EXES, ROOT, configure_stdio,
                          eprint, find_binary, platform_tag, sha256_file,
                          update_sha256_manifest, validate_version)
except ImportError:
    from _common import (DEFAULT_VERSION, NATIVE_EXES, ROOT, configure_stdio,
                         eprint, find_binary, platform_tag, sha256_file,
                         update_sha256_manifest, validate_version)


def _resolve_binary(explicit: str | None, build_dir: Path | None, name: str,
                    config: str) -> Path:
    if explicit:
        path = Path(explicit)
        if not path.is_absolute():
            path = Path.cwd() / path
        if not path.is_file():
            raise FileNotFoundError(f'指定的 {name} 不存在: {path}')
        return path.resolve()
    if build_dir is not None:
        found = find_binary(build_dir, name, config)
        if found is not None:
            return found.resolve()
        raise FileNotFoundError(f'在构建目录未找到 {name}: {build_dir}')
    raise ValueError(f'缺少 {name} 路径：请提供 --{name} 或 --build-dir')


def _write_zip(archive_path: Path, binaries: list[Path], manifest_text: str) -> None:
    with zipfile.ZipFile(archive_path, 'w', compression=zipfile.ZIP_DEFLATED) as zf:
        for binary in binaries:
            zf.write(binary, arcname=binary.name)
        zf.writestr('SHA256SUMS.txt', manifest_text.encode('utf-8'))


def _write_tar_gz(archive_path: Path, binaries: list[Path], manifest_text: str) -> None:
    with tarfile.open(archive_path, 'w:gz') as tf:
        for binary in binaries:
            tf.add(binary, arcname=binary.name, recursive=False)
        data = manifest_text.encode('utf-8')
        info = tarfile.TarInfo('SHA256SUMS.txt')
        info.size = len(data)
        info.mode = 0o644
        tf.addfile(info, io.BytesIO(data))


def main(argv=None) -> int:
    configure_stdio()
    parser = argparse.ArgumentParser(description='打包原生引擎资产并生成 SHA256SUMS.txt')
    parser.add_argument('--build-dir', default=None,
                        help='build_native.py 产出的构建目录')
    parser.add_argument('--pbrain', default=None, help='pbrain-gomoku 可执行文件路径')
    parser.add_argument('--service', default=None, help='gomoku-service 可执行文件路径')
    parser.add_argument('--config', default='Release', help='多配置构建的配置名')
    parser.add_argument('--out-dir', default=None,
                        help='资产输出目录，默认 dist/native')
    parser.add_argument('--version', default=DEFAULT_VERSION,
                        help=f'版本标签，默认 {DEFAULT_VERSION}')
    parser.add_argument('--platform', default=None,
                        help='覆盖平台标签（win64/macos/linux），默认当前平台')
    parser.add_argument('--format', choices=('zip', 'tar.gz'), default=None,
                        help='归档格式，默认 Windows/macOS 为 zip、Linux 为 tar.gz')
    parser.add_argument('--force', action='store_true',
                        help='允许覆盖同名本地资产（只覆盖本脚本的输出文件）')
    args = parser.parse_args(argv)

    try:
        version = validate_version(args.version)
    except ValueError as exc:
        eprint(str(exc))
        return 2

    plat = args.platform or platform_tag()
    if not plat or '/' in plat or '\\' in plat or '..' in plat:
        eprint(f'非法平台标签: {plat!r}')
        return 2
    fmt = args.format or ('tar.gz' if plat.startswith('linux') else 'zip')

    root = ROOT
    build_dir = None
    if args.build_dir:
        build_dir = Path(args.build_dir)
        if not build_dir.is_absolute():
            build_dir = Path.cwd() / build_dir
        build_dir = build_dir.resolve()

    try:
        pbrain = _resolve_binary(args.pbrain, build_dir, 'pbrain-gomoku', args.config)
        service = _resolve_binary(args.service, build_dir, 'gomoku-service', args.config)
    except (FileNotFoundError, ValueError) as exc:
        eprint(str(exc))
        return 2

    out_dir = Path(args.out_dir) if args.out_dir else root / 'dist' / 'native'
    if not out_dir.is_absolute():
        out_dir = Path.cwd() / out_dir
    out_dir = out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    archive_name = f'gomoku-native-{version}-{plat}.{fmt}'
    archive_path = out_dir / archive_name
    if archive_path.exists() and not args.force:
        eprint(f'资产已存在，拒绝覆盖（确认后加 --force）: {archive_path}')
        return 3

    binaries = [pbrain, service]
    inner_manifest = ''.join(
        f'{sha256_file(binary)}  {binary.name}\n'
        for binary in sorted(binaries, key=lambda p: p.name)
    )

    fd, tmp_name = tempfile.mkstemp(prefix=f'.{archive_name}.', suffix='.tmp', dir=str(out_dir))
    os.close(fd)
    tmp_path = Path(tmp_name)
    try:
        if fmt == 'zip':
            _write_zip(tmp_path, binaries, inner_manifest)
        else:
            _write_tar_gz(tmp_path, binaries, inner_manifest)
        if archive_path.exists() and args.force:
            archive_path.unlink()
        os.replace(tmp_path, archive_path)
    except BaseException:
        try:
            tmp_path.unlink()
        except OSError:
            pass
        raise

    try:
        update_sha256_manifest(out_dir / 'SHA256SUMS.txt', [archive_path])
    except Exception as exc:
        eprint(f'写入 SHA256SUMS.txt 失败: {exc}')
        return 5

    print(f'[package_native] 资产: {archive_path}')
    print(f'[package_native] 摘要清单: {out_dir / "SHA256SUMS.txt"}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
