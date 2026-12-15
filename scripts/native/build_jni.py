#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""构建 Android JNI 共享库（arm64-v8a / x86_64）并可按需打包。

依赖外部 Android NDK（通过 --ndk 或 ANDROID_NDK_HOME / ANDROID_NDK_ROOT /
ANDROID_NDK_LATEST_HOME 或 ANDROID_HOME|ANDROID_SDK_ROOT/ndk/<版本> 发现）。
本脚本不自动下载/安装 NDK，不修改 android/ 目录，不上传或发布。
JNI 共享库 CMake 目标需在根 CMake 或 engine/ 下的 CMakeLists.txt 中已定义；
可通过 --target 显式指定。
"""
from __future__ import annotations

import argparse
import os
import re
import sys
import tempfile
import zipfile
from pathlib import Path

try:
    from ._common import (DEFAULT_VERSION, ROOT, configure_stdio, eprint,
                          ensure_native_contract, run_command, sha256_file,
                          update_sha256_manifest, validate_version)
except ImportError:
    from _common import (DEFAULT_VERSION, ROOT, configure_stdio, eprint,
                         ensure_native_contract, run_command, sha256_file,
                         update_sha256_manifest, validate_version)

ADD_LIB_SHARED = re.compile(
    r'add_library\s*\(\s*([A-Za-z0-9_.+-]+)\s+(?:SHARED|MODULE)\b', re.IGNORECASE)


def discover_ndk(explicit: str | None) -> Path | None:
    def valid(path: Path) -> bool:
        return (path / 'build' / 'cmake' / 'android.toolchain.cmake').is_file()

    if explicit:
        path = Path(explicit)
        if not path.is_absolute():
            path = Path.cwd() / path
        return path.resolve() if valid(path.resolve()) else None

    env_names = (
        'ANDROID_NDK_HOME', 'ANDROID_NDK_ROOT', 'ANDROID_NDK',
        'ANDROID_NDK_LATEST_HOME',
    )
    for name in env_names:
        value = os.environ.get(name)
        if value:
            path = Path(value)
            if valid(path):
                return path.resolve()
    for sdk_name in ('ANDROID_HOME', 'ANDROID_SDK_ROOT'):
        value = os.environ.get(sdk_name)
        if not value:
            continue
        ndk_root = Path(value) / 'ndk'
        if not ndk_root.is_dir():
            continue
        versions = [p for p in ndk_root.iterdir() if p.is_dir() and valid(p)]
        if versions:
            versions.sort(key=lambda p: p.name)
            return versions[-1].resolve()
    return None


def discover_jni_target(root: Path) -> str | None:
    """从根目录与 engine/ 下 CMakeLists.txt 收集 SHARED/MODULE 目标，优先含 jni 的目标。"""
    cmake_files = [root / 'CMakeLists.txt']
    if (root / 'engine').is_dir():
        cmake_files.extend(sorted((root / 'engine').rglob('CMakeLists.txt')))
    targets = []
    for path in cmake_files:
        if not path.is_file():
            continue
        try:
            text = path.read_text(encoding='utf-8', errors='replace')
        except OSError:
            continue
        for match in ADD_LIB_SHARED.finditer(text):
            targets.append(match.group(1))
    if not targets:
        return None
    jni_targets = [name for name in targets if 'jni' in name.lower()]
    if not jni_targets:
        return None
    jni_targets.sort(key=lambda name: (0 if 'gomoku' in name.lower() else 1, name))
    return jni_targets[0]


def find_built_so(build_dir: Path, target: str) -> Path:
    expected = f'lib{target}.so'
    exact = [p for p in build_dir.rglob(expected) if p.is_file()
             and 'CMakeFiles' not in p.parts]
    if exact:
        exact.sort(key=lambda p: (len(p.parts), p.as_posix()))
        return exact[0]
    candidates = [p for p in build_dir.rglob('*.so') if p.is_file()
                  and 'CMakeFiles' not in p.parts and 'lib' in p.name
                  and 'gomoku' in p.name.lower()]
    if len(candidates) == 1:
        return candidates[0]
    if not candidates:
        raise FileNotFoundError(
            f'未在 {build_dir} 找到 {expected} 或 lib*gomoku*.so；请核对 --target')
    names = ', '.join(str(p) for p in sorted(candidates))
    raise RuntimeError(f'找到多个候选共享库，无法确定目标输出: {names}；请用 --target 明确指定')


def package_jni(out_dir: Path, version: str, libs: list[tuple[str, Path]],
                package_dir: Path, force: bool) -> Path:
    """打包 jniLibs 目录为 android-jni zip（内含 SHA256SUMS.txt）。"""
    package_dir.mkdir(parents=True, exist_ok=True)
    archive_name = f'gomoku-native-{version}-android-jni.zip'
    archive_path = package_dir / archive_name
    if archive_path.exists() and not force:
        raise FileExistsError(f'资产已存在，拒绝覆盖（确认后加 --force）: {archive_path}')
    manifest_lines = []
    for _abi, lib in sorted(libs, key=lambda item: item[1].name):
        manifest_lines.append(f'{sha256_file(lib)}  {lib.name}\n')
    manifest_text = ''.join(manifest_lines)

    fd, tmp_name = tempfile.mkstemp(prefix=f'.{archive_name}.', suffix='.tmp',
                                    dir=str(package_dir))
    os.close(fd)
    tmp_path = Path(tmp_name)
    try:
        with zipfile.ZipFile(tmp_path, 'w', compression=zipfile.ZIP_DEFLATED) as zf:
            for abi, lib in sorted(libs, key=lambda item: (item[0], item[1].name)):
                zf.write(lib, arcname=f'jniLibs/{abi}/{lib.name}')
            zf.writestr('SHA256SUMS.txt', manifest_text.encode('utf-8'))
        if archive_path.exists() and force:
            archive_path.unlink()
        os.replace(tmp_path, archive_path)
    except BaseException:
        try:
            tmp_path.unlink()
        except OSError:
            pass
        raise
    update_sha256_manifest(package_dir / 'SHA256SUMS.txt', [archive_path])
    return archive_path


def main(argv=None) -> int:
    configure_stdio()
    parser = argparse.ArgumentParser(description='构建 Android JNI 共享库')
    parser.add_argument('--ndk', default=None, help='Android NDK 根目录')
    parser.add_argument('--target', default=None, help='JNI CMake 共享库目标名')
    parser.add_argument('--abis', default='arm64-v8a,x86_64',
                        help='逗号分隔的 ABI 列表，默认 arm64-v8a,x86_64')
    parser.add_argument('--api', type=int, default=24, help='ANDROID_PLATFORM API，默认 24')
    parser.add_argument('--build-dir', default=None,
                        help='构建根目录，默认 build/native/android-jni')
    parser.add_argument('--out-dir', default=None,
                        help='jniLibs 输出目录，默认 build/native/android-jni/libs')
    parser.add_argument('--jobs', '-j', type=int, default=2, help='并行构建数，默认 2')
    parser.add_argument('--cmake', default='cmake', help='cmake 可执行文件')
    parser.add_argument('--generator', default='Ninja',
                        help='CMake 生成器，默认 Ninja（Android NDK 常用）')
    parser.add_argument('--package-dir', default=None,
                        help='可选：把 JNI 共享库打 zip 并写 SHA256SUMS.txt 到此目录')
    parser.add_argument('--version', default=DEFAULT_VERSION, help=f'版本标签，默认 {DEFAULT_VERSION}')
    parser.add_argument('--force', action='store_true', help='允许覆盖同名的 JNI 打包资产')
    parser.add_argument('--check-environment', action='store_true',
                        help='只检查 NDK 环境，找到返回 0，未找到返回 2')
    args = parser.parse_args(argv)

    if args.jobs < 1:
        eprint('--jobs 必须 >= 1')
        return 2
    ndk = discover_ndk(args.ndk)
    if args.check_environment:
        if ndk is None:
            eprint('[jni] 未找到 Android NDK（检查 --ndk、ANDROID_NDK_HOME 或 ANDROID_HOME/ndk）')
            return 2
        print(f'[jni] Android NDK: {ndk}')
        return 0
    if ndk is None:
        eprint('[jni] 未找到 Android NDK；本脚本不联网下载，请先配置受控 NDK 路径')
        return 3
    toolchain = ndk / 'build' / 'cmake' / 'android.toolchain.cmake'
    if not toolchain.is_file():
        eprint(f'[jni] 无效 NDK（缺少 {toolchain}）: {ndk}')
        return 3

    root = ROOT
    try:
        ensure_native_contract(root)
    except RuntimeError as exc:
        eprint(str(exc))
        return 2

    target = args.target or discover_jni_target(root)
    if not target:
        eprint('[jni] 未能从 CMakeLists.txt 发现 JNI SHARED 目标；请通过 --target 指定')
        return 2

    try:
        version = validate_version(args.version)
    except ValueError as exc:
        eprint(str(exc))
        return 2

    abis = [item.strip() for item in args.abis.split(',') if item.strip()]
    if not abis:
        eprint('--abis 不能为空')
        return 2
    build_root = Path(args.build_dir) if args.build_dir else root / 'build' / 'native' / 'android-jni'
    if not build_root.is_absolute():
        build_root = Path.cwd() / build_root
    build_root = build_root.resolve()
    out_root = Path(args.out_dir) if args.out_dir else build_root / 'libs'
    if not out_root.is_absolute():
        out_root = Path.cwd() / out_root
    out_root = out_root.resolve()

    built: list[tuple[str, Path]] = []
    for abi in abis:
        if '/' in abi or '\\' in abi or '..' in abi:
            eprint(f'非法 ABI 名: {abi!r}')
            return 2
        abi_build = build_root / abi
        configure_cmd = [
            args.cmake,
            '-S', str(root),
            '-B', str(abi_build),
            f'-DCMAKE_TOOLCHAIN_FILE={toolchain}',
            f'-DANDROID_ABI={abi}',
            f'-DANDROID_PLATFORM=android-{args.api}',
            '-DCMAKE_BUILD_TYPE=Release',
            '-DGOMOKU_BUILD_TESTS=OFF',
        ]
        if args.generator:
            configure_cmd.extend(['-G', args.generator])
        code = run_command(configure_cmd)
        if code != 0:
            eprint(f'[jni] {abi} configure 失败，退出码 {code}')
            return code if code > 0 else 1
        build_cmd = [
            args.cmake,
            '--build', str(abi_build),
            '--config', 'Release',
            '--parallel', str(args.jobs),
            '--target', target,
        ]
        code = run_command(build_cmd)
        if code != 0:
            eprint(f'[jni] {abi} 构建失败，退出码 {code}')
            return code if code > 0 else 1
        try:
            so_path = find_built_so(abi_build, target)
        except (FileNotFoundError, RuntimeError) as exc:
            eprint(f'[jni] {abi}: {exc}')
            return 4
        dest_dir = out_root / 'jniLibs' / abi
        dest_dir.mkdir(parents=True, exist_ok=True)
        dest = dest_dir / so_path.name
        if dest.exists():
            dest.unlink()
        dest.write_bytes(so_path.read_bytes())
        print(f'[jni] {abi}: {dest}')
        built.append((abi, dest))

    if args.package_dir:
        package_dir = Path(args.package_dir)
        if not package_dir.is_absolute():
            package_dir = Path.cwd() / package_dir
        package_dir = package_dir.resolve()
        try:
            archive = package_jni(out_root, version, built, package_dir, args.force)
        except (OSError, ValueError) as exc:
            eprint(f'[jni] 打包失败: {exc}')
            return 5
        print(f'[jni] 资产: {archive}')
        print(f'[jni] 摘要清单: {package_dir / "SHA256SUMS.txt"}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
