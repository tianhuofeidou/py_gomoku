# -*- coding: utf-8 -*-
"""原生迁移构建/打包/校验脚本共用工具。

只使用 Python 标准库；不联网、不安装依赖、不主动提交或发布。
脚本中的路径均以仓库根目录为基准，构建产物默认写入 build/native/ 或 dist/native/。
"""
from __future__ import annotations

import hashlib
import os
import re
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_VERSION = 'v1.17.0'
NATIVE_EXES = ('pbrain-gomoku', 'gomoku-service')
_HEX64 = re.compile(r'^[0-9A-Fa-f]{64}$')
_MANIFEST_LINE = re.compile(r'^([0-9A-Fa-f]{64})\s+\*?(.+)$')
_VERSION_RE = re.compile(r'^[0-9A-Za-z][0-9A-Za-z._-]*$')


def configure_stdio() -> None:
    """Windows 控制台默认代码页可能无法输出中文，统一尽量切到 UTF-8。"""
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, 'reconfigure'):
            try:
                stream.reconfigure(encoding='utf-8', errors='replace')
            except Exception:
                pass


def eprint(*args, **kwargs) -> None:
    kwargs.setdefault('flush', True)
    print(*args, file=sys.stderr, **kwargs)


def validate_version(version: str) -> str:
    """版本标签只允许安全字符，避免被拼进路径或归档名。"""
    if not version or not _VERSION_RE.fullmatch(version) or '..' in version:
        raise ValueError(f'非法版本标签: {version!r}（示例: v1.17.0）')
    return version


def platform_tag() -> str:
    if sys.platform.startswith('win'):
        return 'win64'
    if sys.platform == 'darwin':
        return 'macos'
    if sys.platform.startswith('linux'):
        return 'linux'
    raise RuntimeError(f'暂不支持的平台: {sys.platform}')


def exe_suffix() -> str:
    return '.exe' if sys.platform.startswith('win') else ''


def run_command(cmd, *, cwd: Path | None = None, env: dict | None = None) -> int:
    """打印并执行命令，原样透传标准输出/错误，返回真实退出码。"""
    parts = [str(part) for part in cmd]
    shown = (subprocess.list2cmdline(parts) if os.name == 'nt'
             else ' '.join(shlex.quote(part) for part in parts))
    print(f'+ {shown}', flush=True)
    completed = subprocess.run(parts, cwd=str(cwd) if cwd is not None else None, env=env)
    return completed.returncode


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open('rb') as handle:
        while True:
            block = handle.read(1024 * 1024)
            if not block:
                break
            digest.update(block)
    return digest.hexdigest()


def _clean_manifest_name(raw: str) -> str:
    name = raw.strip()
    while name.startswith('./'):
        name = name[2:]
    if not name or '\\' in name:
        # 清单统一使用正斜杠相对路径；Windows 生成的清单也必须是 POSIX 风格。
        if '\\' in name:
            name = name.replace('\\', '/')
        else:
            raise ValueError('清单条目路径为空')
    path = Path(name)
    if path.is_absolute() or any(part in ('..', '') for part in path.parts):
        raise ValueError(f'清单条目包含不安全路径: {raw!r}')
    return path.as_posix()


def read_manifest(manifest_path: Path) -> dict[str, str]:
    """读取 SHA256SUMS 风格清单，返回 {相对路径: 小写sha256}。

    支持 Windows 风格 CRLF/BOM、`hash  name`、`hash *name` 及 `./` 前缀。
    空行和 `#` 注释忽略；重复路径、非 64 位十六进制或越界路径直接报错。
    """
    text = manifest_path.read_text(encoding='utf-8-sig')
    entries: dict[str, str] = {}
    for lineno, raw_line in enumerate(text.splitlines(), start=1):
        line = raw_line.rstrip('\r').strip()
        if not line or line.startswith('#'):
            continue
        match = _MANIFEST_LINE.match(line)
        if not match:
            raise ValueError(f'{manifest_path}:{lineno}: 无法解析清单行: {raw_line!r}')
        digest, raw_name = match.group(1), match.group(2)
        if not _HEX64.fullmatch(digest):
            raise ValueError(f'{manifest_path}:{lineno}: 摘要不是 SHA256: {digest!r}')
        try:
            name = _clean_manifest_name(raw_name)
        except ValueError as exc:
            raise ValueError(f'{manifest_path}:{lineno}: {exc}') from exc
        if name in entries:
            raise ValueError(f'{manifest_path}:{lineno}: 重复条目: {name}')
        entries[name] = digest.lower()
    if not entries:
        raise ValueError(f'{manifest_path}: 清单没有任何条目')
    return entries


def update_sha256_manifest(manifest_path: Path, asset_paths) -> None:
    """把资产加入/更新到同目录 SHA256SUMS.txt，保留其它条目并原子替换。"""
    manifest_path = Path(manifest_path)
    assets = [Path(p) for p in asset_paths]
    if not assets:
        raise ValueError('没有要写入清单的资产')
    manifest_dir = manifest_path.parent.resolve()
    entries: dict[str, str] = {}
    if manifest_path.is_file():
        entries = read_manifest(manifest_path)
    for asset in assets:
        resolved = asset.resolve()
        if not resolved.is_file():
            raise FileNotFoundError(f'资产不存在: {asset}')
        try:
            rel = resolved.relative_to(manifest_dir).as_posix()
        except ValueError as exc:
            raise ValueError(f'资产不在清单目录内，无法用相对路径记录: {asset} -> {manifest_dir}') from exc
        if rel.startswith('../') or rel == '..':
            raise ValueError(f'资产路径越界: {rel}')
        entries[rel] = sha256_file(resolved)
    manifest_path.parent.mkdir(parents=True, exist_ok=True)
    lines = ''.join(f'{entries[name]}  {name}\n' for name in sorted(entries))
    fd, tmp_name = tempfile.mkstemp(prefix='.SHA256SUMS.', suffix='.tmp',
                                    dir=str(manifest_path.parent))
    try:
        with os.fdopen(fd, 'w', encoding='utf-8', newline='\n') as handle:
            handle.write(lines)
        os.replace(tmp_name, manifest_path)
    except BaseException:
        try:
            os.unlink(tmp_name)
        except OSError:
            pass
        raise


def find_binary(build_dir: Path, stem: str, config: str | None = None) -> Path | None:
    """在构建目录内寻找 pbrain-gomoku / gomoku-service 可执行文件。

    优先匹配配置子目录（Release/Debug），跳过 CMake 中间目录，按路径深度排序。
    """
    build_dir = Path(build_dir)
    if not build_dir.is_dir():
        return None
    wanted = {stem, stem + '.exe'}
    candidates = []
    for path in build_dir.rglob('*'):
        if not path.is_file() or path.name not in wanted:
            continue
        parts_lower = {part.lower() for part in path.parts}
        if 'cmakefiles' in parts_lower or '_deps' in parts_lower or 'cmake-build' in parts_lower:
            continue
        candidates.append(path)
    if not candidates:
        return None

    def sort_key(path: Path):
        depth = len(path.relative_to(build_dir).parts)
        config_match = 0
        if config:
            config_lower = config.lower()
            config_match = 0 if config_lower in {p.lower() for p in path.parts[:-1]} else 1
        return (config_match, depth, path.as_posix().lower())

    candidates.sort(key=sort_key)
    return candidates[0]


def ensure_native_contract(root: Path) -> None:
    """检查公共契约中的根 CMake 与引擎源码位置是否已就位。"""
    missing = []
    if not (root / 'CMakeLists.txt').is_file():
        missing.append('CMakeLists.txt')
    bridge = root / 'engine' / 'bridge' / 'bridge.hpp'
    if not bridge.is_file():
        missing.append('engine/bridge/bridge.hpp')
    if not (root / 'engine' / 'include').is_dir():
        missing.append('engine/include/')
    if not (root / 'engine' / 'src').is_dir():
        missing.append('engine/src/')
    if missing:
        raise RuntimeError(
            '原生引擎契约文件尚未就位，缺少: ' + ', '.join(missing)
            + '。请先完成集成再运行本脚本；本脚本不会创建或覆盖引擎源码。')
