[Back to Paint Splash](../README.md)

# Building Paint Splash

You build the Android and Linux versions on Linux, the Windows version on Windows and the Mac version on a Mac. No build contains game code.

The releases are built on GitHub by the [workflow files](../.github/workflows), which also list the packages each system needs. `release.yml` builds the two APKs and, through `linux.yml` and `windows.yml`, the Linux and Windows packages; `macos.yml` adds the Mac package. `android.yml` builds the two APKs for every push.

## Android, on Linux

You need JDK 25 and the Android SDK with platform 37.2, build tools 37.0.0, CMake 4.4.5 and NDK 30.0.16248370.

```sh
# LLVM 23.1.8 for the on-device recompiler, into build/llvm/install
bash tools/android/build-llvm.sh

# the bundled Turnip driver, into ~/.cache/paintsplash-turnip/out
bash tools/android/build-turnip.sh

# the APK
cd android
./gradlew -PpaintsplashPublicRelease=true :app:assembleRelease
```

Both scripts look for the NDK in `~/Android/Sdk/ndk/`; set `ANDROID_NDK` to point them elsewhere. Signing needs a key: set `PAINTSPLASH_KEYSTORE`, `PAINTSPLASH_KEYSTORE_PASSWORD` and `PAINTSPLASH_KEY_ALIAS`, or write `android/keystore.properties`. The APK is written to `android/app/build/outputs/apk/release/`.

For a device with an x86_64 processor, run `ANDROID_ABI=x86_64 bash tools/android/build-llvm.sh` and add `-PpaintsplashAbi=x86_64` to the Gradle command. That APK has no Turnip driver.

## Linux

On Ubuntu 22.04 or newer, on the processor you build for. You need clang and clang++ (the releases use clang 23 on ARM and the NDK's clang on x86_64), CMake, Ninja, NASM, pkg-config, `glslc` (the Android NDK has one for x86_64; `tools/linux/build-glslc.sh` builds it into `build/glslc-linux`) and the development packages listed in [`linux.yml`](../.github/workflows/linux.yml).

```sh
export CC=clang CXX=clang++
bash tools/linux/build-llvm.sh        # LLVM 23.1.8, into build/llvm-linux/install
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DPAINTSPLASH_DESKTOP=ON \
  -DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -DGLSLC=/path/to/glslc
ninja -C build/linux paintsplash
tools/linux/package.sh build/linux out VERSION
tools/linux/flatpak.sh out VERSION
```

The program is `build/linux/paintsplash`; `package.sh` makes the AppImage and the `.tar.gz` in `out`, and `flatpak.sh` puts the program from the `.tar.gz` into a Flatpak, together with gamescope's Vulkan layer, which it downloads and builds.

## Windows

In an MSYS2 shell on Windows, with CMake, Ninja, NASM, Python, ImageMagick and `glslc`. The compiler is llvm-mingw; `get-tools.sh` downloads it.

```sh
bash tools/windows/get-tools.sh build/llvm-mingw
ROOT=$(cygpath -m "$PWD")
export LLVM_MINGW=$ROOT/build/llvm-mingw PATH=$PWD/build/llvm-mingw/bin:$PATH
bash tools/windows/build-llvm.sh      # into build/llvm-windows/install
cmake -S . -B build/windows -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=$ROOT/cmake/mingw.cmake -DGLSLC=C:/path/to/glslc.exe
ninja -C build/windows paintsplash
bash tools/windows/package.sh build/windows out VERSION
```

For an ARM processor, set `WINDOWS_ARCH=aarch64` first and build on a Windows PC with an ARM processor; `tools/windows/build-glslc.sh` builds `glslc` there.

## Mac

On a Mac (Apple silicon or Intel), with Xcode's compiler, CMake, Ninja, `glslc` and clang 23 from Homebrew (`llvm`, or `llvm@23` once `llvm` is newer).

```sh
export MACOSX_DEPLOYMENT_TARGET=13.3
LLVM_BUILD_DIR=$PWD/build/llvm-macos bash tools/linux/build-llvm.sh
cmake -S . -B build/macos -G Ninja -DCMAKE_BUILD_TYPE=Release -DPAINTSPLASH_DESKTOP=ON \
  -DGLSLC=/path/to/glslc
ninja -C build/macos paintsplash
tools/macos/package.sh build/macos out VERSION
```

For Intel Macs (including cross-compiling from Apple silicon), install `nasm` (optional; FFmpeg skips x86 assembly without it) and pass `LLVM_ARCH=x86_64` and `-DCMAKE_OSX_ARCHITECTURES=x86_64`:

```sh
export MACOSX_DEPLOYMENT_TARGET=13.3
LLVM_ARCH=x86_64 LLVM_BUILD_DIR=$PWD/build/llvm-macos-x86_64 bash tools/linux/build-llvm.sh
cmake -S . -B build/macos-x86_64 -G Ninja -DCMAKE_BUILD_TYPE=Release -DPAINTSPLASH_DESKTOP=ON \
  -DCMAKE_OSX_ARCHITECTURES=x86_64 -DGLSLC=/path/to/glslc
ninja -C build/macos-x86_64 paintsplash
tools/macos/package.sh build/macos-x86_64 out VERSION
```
