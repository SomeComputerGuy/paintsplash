#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
import os
import re
import sys

root = sys.argv[1] if len(sys.argv) > 1 else "."
java_dir = os.path.join(root, "android/app/src/main/java/io/github/somecomputerguy/paintsplash")
native_java = {}
for fname in sorted(os.listdir(java_dir)) if os.path.isdir(java_dir) else []:
    if not fname.endswith(".java"):
        continue
    cls = fname[:-5]
    text = open(os.path.join(java_dir, fname), encoding="utf-8").read()
    native_java[cls] = set(re.findall(r"\bnative\s+[\w\[\].]+\s+(\w+)\s*\(", text))
exports = {}
reverse = set()
java_methods = set()
main_java = os.path.join(root, "android/app/src/main/java/io/github/somecomputerguy/paintsplash/Native.java")
if os.path.exists(main_java):
    java_methods = set(re.findall(r"\bstatic\s+(?:synchronized\s+)?[\w\[\].]+\s+(\w+)\s*\(", open(main_java, encoding="utf-8").read()))
src = os.path.join(root, "runtime/src")
for dirpath, _, files in os.walk(src):
    for name in files:
        if not name.endswith((".cpp", ".c", ".cc")):
            continue
        text = open(os.path.join(dirpath, name), encoding="utf-8", errors="ignore").read()
        calls = "\n".join(line for line in text.splitlines() if not line.lstrip().startswith("#define"))
        for macro, cls in re.findall(r"#define\s+(\w+)\([^)]*\)[^\n]*Java_io_github_somecomputerguy_paintsplash_(\w+)_##", text):
            exports.setdefault(cls, set()).update(re.findall(macro + r"\([^)]*?,\s*(\w+)\s*\)", calls))
        for cls, name in re.findall(r"Java_io_github_somecomputerguy_paintsplash_(\w+)_(\w+)", text):
            exports.setdefault(cls, set()).add(name)
        reverse |= set(re.findall(r"GetStaticMethodID\([^,]+,\s*\"(\w+)\"", text))
        named = dict(re.findall(r"\b(\w+)\s*=\s*\"(\w+)\"", text))
        for var in re.findall(r"GetStaticMethodID\([^,]+,\s*(\w+)\s*,", text):
            if var in named:
                reverse.add(named[var])
problems = []
for cls in sorted(set(native_java) | set(exports)):
    for name in sorted(native_java.get(cls, set()) - exports.get(cls, set())):
        problems.append(f"{cls}.{name}: declared in Java, no JNI export")
    for name in sorted(exports.get(cls, set()) - native_java.get(cls, set())):
        problems.append(f"{cls}.{name}: JNI export, no Java declaration")
for name in sorted(reverse - java_methods):
    problems.append(f"reverse call {name}: no static method in Native.java")
if problems:
    print("\n".join(problems))
    sys.exit(1)
print("jni names: ok")
