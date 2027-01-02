import os
import re
import struct
import sys
import zipfile

BAD_NAME = [
    (re.compile(r"(^|/)code_\d+\.c$"), "generated game code"),
    (re.compile(r"(^|/)(table|imports)\.c$"), "generated game code tables"),
    (re.compile(r"(^|/)imports\.json$"), "generated import table"),
    (re.compile(r"(^|/)funcs\.h$"), "generated function list"),
    (re.compile(r"\.(rpx|rpl|wux|wud|iso|wua|rvz|gci)$", re.I), "game executable or disc image"),
    (re.compile(r"\.key$", re.I), "key file"),
    (re.compile(r"(^|/)title\.(tik|tmd|cert)$", re.I), "disc ticket/metadata"),
    (re.compile(r"\.sav$", re.I), "save file"),
    (re.compile(r"(^|/)(shaders|headstart|headstart-programs|headstart-template|template|areas|spirv)\.bin$", re.I), "shader cache"),
    (re.compile(r"\.vkcache$", re.I), "Vulkan pipeline cache"),
    (re.compile(r"\.(metallib|spv)$", re.I), "compiled shader cache"),
    (re.compile(r"(^|/)(shadercache|vulkan-shaders)/", re.I), "local shader cache tree"),
    (re.compile(r"(^|/)(game|code|content|meta)/"), "game file tree"),
    (re.compile(r"(^|/)build/gen"), "recompiler output"),
    (re.compile(r"(^|/)(lib)?gamecode\.(a|lib)$"), "compiled game code"),
    (re.compile(r"(^|/)common\.key$", re.I), "Wii U common key"),
]
TEXT_EXT = {".py", ".txt", ".md", ".json", ".sh", ".command", ".bat", ".ps1", ".h", ".hpp", ".c", ".cpp", ".inl",
            ".cfg", ".ini", ".xml", ".plist", ".toml", ".yml", ".yaml", ".rsp", ""}
KEYLIKE = re.compile(rb"(?<![0-9A-Fa-f])[0-9A-Fa-f]{32}(?![0-9A-Fa-f])")
GEN_CODE = re.compile(rb"void f_[0-9A-F]{8}\(Cpu\* __restrict c\) \{")
GAME_SYMBOL = re.compile(rb"\b_?f_[0-9A-F]{8}\b")
BUILD_PATH = re.compile(rb"/(home(?!/runner/work/llvm-mingw/)|Users|root|__w|(?<!/home/runner/)work|tmp/tmp\.)/(?!\0)|[A-Za-z]:[/\\]+a[/\\]")
LINUX = ("paintsplash", "libavcodec.so.", "libavutil.so.")
MACOS = ("PaintSplash.app/Contents/MacOS/paintsplash",) + tuple("PaintSplash.app/Contents/Frameworks/lib" + n for n in ("avcodec.", "avutil.", "MoltenVK."))
DESKTOP = {"linux-x86_64": LINUX, "linux-aarch64": LINUX, "windows-x86_64": ("PaintSplash.exe", "avcodec-", "avutil-"), "windows-aarch64": ("PaintSplash.exe", "avcodec-", "avutil-"),
           "macos-arm64": MACOS, "macos-x86_64": MACOS}
MACHINE = {"windows-x86_64": 0x8664, "windows-aarch64": 0xAA64}
MACHO_CPU = {"macos-arm64": 0x0100000C, "macos-x86_64": 0x01000007}
PROGRAM = (b"\x7fELF", b"MZ", b"\xcf\xfa\xed\xfe")
FAT_MACHO = (b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca")
LIBRARIES = ("lib/arm64-v8a/libpaintsplash.so", "lib/x86_64/libpaintsplash.so")
CACHE_MAGIC = (b"PSHT", b"PSHV", b"PSHP", b"PSHU", b"PSHA", b"PSVKSC", b"PSVKPC", b"\x03\x02\x23\x07")


def machine(data):
    at = struct.unpack_from("<I", data, 60)[0] if data.startswith(b"MZ") and len(data) > 64 else len(data)
    return struct.unpack_from("<H", data, at + 4)[0] if data[at:at + 4] == b"PE\0\0" else 0


def check(name, data, problems, abi=None):
    n = name.replace("\\", "/")
    if abi in MACHINE and data.startswith(b"MZ") and machine(data) != MACHINE[abi]:
        problems.append(name + ": made for another processor than " + abi)
    if abi in MACHO_CPU:
        if data.startswith(b"\xcf\xfa\xed\xfe") and len(data) >= 8 and struct.unpack_from("<I", data, 4)[0] != MACHO_CPU[abi]:
            problems.append(name + ": made for another processor than " + abi)
        elif data.startswith(FAT_MACHO) and len(data) >= 8 and 1 <= struct.unpack_from(">I", data, 4)[0] <= 16:
            problems.append(name + ": fat Mach-O binary in single-arch " + abi)
    for pat, why in BAD_NAME:
        if pat.search(n):
            problems.append(name + ": " + why)
            return
    if data.startswith(CACHE_MAGIC):
        problems.append(name + ": shader template, Vulkan cache or SPIR-V content")
    if len(data) >= 14:
        kind, raw, comp = struct.unpack_from("<III", data)
        if kind in (1, 2, 3, 4, 5, 6) and 0 < raw <= 16 * 1024 * 1024 and 2 <= comp <= len(data) - 12 and data[12] & 15 == 8 and int.from_bytes(data[12:14], "big") % 31 == 0:
            problems.append(name + ": local shader recipe stream")
    if GEN_CODE.search(data):
        problems.append(name + ": generated game code")
    if (n.endswith(".so") or data.startswith(PROGRAM)) and GAME_SYMBOL.search(data):
        problems.append(name + ": compiled game code (f_XXXXXXXX symbols)")
    if data.startswith(PROGRAM) and ("/" not in n or ".app/" in n or n.startswith("lib/")) and BUILD_PATH.search(data):
        problems.append(name + ": path of the build machine")
    if os.path.splitext(n)[1].lower() in TEXT_EXT and b"\0" not in data[:8192] and KEYLIKE.search(data):
        problems.append(name + ": key-like string")


def check_library(path, names, abi, problems):
    if abi in DESKTOP:
        for start in DESKTOP[abi]:
            if len([n for n in names if n.startswith(start)]) != 1:
                problems.append(path + ": needs exactly one " + start)
        return
    wanted = ["lib/%s/libpaintsplash.so" % abi] if abi else LIBRARIES
    found = [lib for lib in LIBRARIES if lib in names]
    if len(found) != 1 or found[0] not in wanted:
        problems.append(path + ": needs exactly one of " + ", ".join(wanted) + ", has " + (", ".join(found) or "none"))
    abis = sorted({n.split("/")[1] for n in names if n.startswith("lib/") and n.endswith(".so")})
    if len(abis) > 1:
        problems.append(path + ": libraries for more than one processor: " + ", ".join(abis))


def main(paths):
    abi = None
    if paths[:1] == ["--abi"]:
        abi, paths = paths[1] if len(paths) > 1 else "", paths[2:]
    if not paths or abi == "":
        print("usage: guard.py [--abi arm64-v8a|x86_64|linux-x86_64|linux-aarch64|windows-x86_64|windows-aarch64|macos-arm64|macos-x86_64] ARTIFACT...")
        return 2
    problems = []
    for path in paths:
        if zipfile.is_zipfile(path):
            with zipfile.ZipFile(path) as z:
                names = z.namelist()
                check_library(path, names, abi, problems)
                for name in names:
                    check(name, z.read(name), problems, abi)
        elif os.path.isdir(path):
            rels = []
            for root, dirs, files in os.walk(path):
                for f in files:
                    full = os.path.join(root, f)
                    rel = os.path.relpath(full, path)
                    rels.append(rel)
                    with open(full, "rb") as fh:
                        check(rel, fh.read(), problems, abi)
            check_library(path, rels, abi, problems)
        else:
            problems.append(path + ": not a zip or directory")
    for p in problems:
        print(p)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
