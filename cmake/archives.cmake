# liblzma for 7z archives (LZMA/LZMA2) in the mod pack import: library only
FetchContent_Declare(xz URL https://github.com/tukaani-project/xz/archive/refs/tags/v5.8.1.tar.gz
                     URL_HASH SHA256=bdbc23fbf9098843357e71e49685724fda2c320c29cb1b25fd90505f14bb0b3d)
foreach(opt XZ_NLS XZ_DOC XZ_TOOL_XZ XZ_TOOL_XZDEC XZ_TOOL_LZMADEC XZ_TOOL_LZMAINFO XZ_TOOL_SCRIPTS XZ_DOXYGEN)
  set(${opt} OFF CACHE BOOL "" FORCE)
endforeach()
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(xz)
# libarchive's find_package(LibLZMA) takes these as found (no library file exists at configure time;
# its try-compile checks then fail quietly: LZMA_API_STATIC is a Windows matter, the MT encoder unused)
set(LIBLZMA_INCLUDE_DIR ${xz_SOURCE_DIR}/src/liblzma/api CACHE PATH "" FORCE)
set(LIBLZMA_LIBRARY liblzma CACHE STRING "" FORCE)
foreach(v LIBLZMA_HAS_AUTO_DECODER LIBLZMA_HAS_EASY_ENCODER LIBLZMA_HAS_LZMA_PRESET)
  set(${v} 1 CACHE INTERNAL "")
endforeach()
# mod pack import (runtime/src/android/archive.cpp): zip, RAR 4/5 and 7z archives, read only, no crypto
FetchContent_Declare(libarchive URL https://github.com/libarchive/libarchive/archive/refs/tags/v3.7.7.tar.gz
                     URL_HASH SHA256=fa62384995e8aa4f5a901c184fb5c91e56a29e24c05b6881a7f8fd5bbea694d2)
foreach(opt ENABLE_MBEDTLS ENABLE_NETTLE ENABLE_OPENSSL ENABLE_LIBB2 ENABLE_LZ4 ENABLE_LZO ENABLE_ZSTD ENABLE_BZip2
            ENABLE_LIBXML2 ENABLE_EXPAT ENABLE_PCREPOSIX ENABLE_PCRE2POSIX ENABLE_LIBGCC ENABLE_CNG ENABLE_TAR ENABLE_CPIO ENABLE_CAT
            ENABLE_UNZIP ENABLE_XATTR ENABLE_ACL ENABLE_ICONV ENABLE_TEST ENABLE_INSTALL ENABLE_COVERAGE ENABLE_WERROR)
  set(${opt} OFF CACHE BOOL "" FORCE)
endforeach()
set(ENABLE_ZLIB ON CACHE BOOL "" FORCE)
set(ENABLE_LZMA ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)  # libarchive 3.7 declares an older minimum, which CMake 4 refuses
FetchContent_MakeAvailable(libarchive)
unset(CMAKE_POLICY_VERSION_MINIMUM)
