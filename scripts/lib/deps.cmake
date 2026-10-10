# Everything the script downloads: file, SHA-256 hash and URLs (the first one that answers wins).
# Nothing goes into the system: files stay in the cache (`out/cache`), unpacked tools in
# `out/tools`. A file whose hash does not match goes no further.
#
# Each version was at least two weeks old when it was pinned, since a fresh tool release is often
# patched in its first days. An empty hash means "not pinned yet": the script downloads the file,
# prints its hash and stops until someone verifies it and enters it here (currently only NSIS: its
# source, SourceForge, could not be reached when the other hashes were pinned).

# --- llvm-mingw 20260922: Windows 10–11 (UCRT) and Windows 7–8.1 (msvcrt) --------------------------
# Release: https://github.com/mstorsjo/llvm-mingw/releases/tag/20260922; hashes from the release.
set(twa_llvm_mingw_version 20260922)
set(twa_llvm_mingw_base "https://github.com/mstorsjo/llvm-mingw/releases/download/${twa_llvm_mingw_version}")

twa_dep(llvm-mingw-ucrt-linux-x86_64
        FILE "llvm-mingw-${twa_llvm_mingw_version}-ucrt-ubuntu-22.04-x86_64.tar.xz"
        SHA256 bb7bb7654b33d5aa8712acb837c963b2e0c56352560c76105270a3268c665c21
        URLS "${twa_llvm_mingw_base}/llvm-mingw-${twa_llvm_mingw_version}-ucrt-ubuntu-22.04-x86_64.tar.xz")

twa_dep(llvm-mingw-msvcrt-linux-x86_64
        FILE "llvm-mingw-${twa_llvm_mingw_version}-msvcrt-ubuntu-22.04-x86_64.tar.xz"
        SHA256 17bbc667b96f7b1f02ce4a172d8cac4fa480927a1f649e788dee5914919566a1
        URLS "${twa_llvm_mingw_base}/llvm-mingw-${twa_llvm_mingw_version}-msvcrt-ubuntu-22.04-x86_64.tar.xz")

twa_dep(llvm-mingw-ucrt-windows-x86_64
        FILE "llvm-mingw-${twa_llvm_mingw_version}-ucrt-x86_64.zip"
        SHA256 e3ad77d117a4bea19a7a3b333341824d79a5a371004a10e25b8504e7b3047666
        URLS "${twa_llvm_mingw_base}/llvm-mingw-${twa_llvm_mingw_version}-ucrt-x86_64.zip")

twa_dep(llvm-mingw-msvcrt-windows-x86_64
        FILE "llvm-mingw-${twa_llvm_mingw_version}-msvcrt-x86_64.zip"
        SHA256 1e936a4a694fc27f9625e3311f5ec5d6d99abfeaa514fd41c52a4f8347145d1a
        URLS "${twa_llvm_mingw_base}/llvm-mingw-${twa_llvm_mingw_version}-msvcrt-x86_64.zip")

# --- Zig 0.16.0: Linux (glibc 2.31) and FreeBSD 14–15, cross-compiled from any host -------------------
# From PyPI (the ziglang package published by the Zig project): immutable files, hashes from the PyPI
# index. A wheel is a plain zip archive with the compiler inside.
set(twa_zig_version 0.16.0)
set(twa_zig_base "https://files.pythonhosted.org/packages/py3/z/ziglang")

twa_dep(zig-linux-x86_64
        FILE "ziglang-${twa_zig_version}-py3-none-manylinux_2_12_x86_64.manylinux2010_x86_64.musllinux_1_1_x86_64.whl"
        SHA256 9fcda73f62b851dd72a54b710ad40a209896db14cfb13649e62191243556342b
        URLS "${twa_zig_base}/ziglang-${twa_zig_version}-py3-none-manylinux_2_12_x86_64.manylinux2010_x86_64.musllinux_1_1_x86_64.whl")

twa_dep(zig-linux-aarch64
        FILE "ziglang-${twa_zig_version}-py3-none-manylinux_2_17_aarch64.manylinux2014_aarch64.musllinux_1_1_aarch64.whl"
        SHA256 e27d409812b11e0fb89ed0200cf2e55b6464d43f9461553104e4a4f9a94a1fd5
        URLS "${twa_zig_base}/ziglang-${twa_zig_version}-py3-none-manylinux_2_17_aarch64.manylinux2014_aarch64.musllinux_1_1_aarch64.whl")

twa_dep(zig-windows-x86_64
        FILE "ziglang-${twa_zig_version}-py3-none-win_amd64.whl"
        SHA256 089a16a4eb5a2f45151993342f8fabad24ff1a0723dc146642895c29208a3939
        URLS "${twa_zig_base}/ziglang-${twa_zig_version}-py3-none-win_amd64.whl")

twa_dep(zig-windows-aarch64
        FILE "ziglang-${twa_zig_version}-py3-none-win_arm64.whl"
        SHA256 e44a5271f7b72f7980017bb615823ed52e765f96b6482d93a2fd338cd53101bf
        URLS "${twa_zig_base}/ziglang-${twa_zig_version}-py3-none-win_arm64.whl")

# --- Ninja 1.13.2: the same generator on every host -----------------------------------------------
set(twa_ninja_base "https://github.com/ninja-build/ninja/releases/download/v1.13.2")

twa_dep(ninja-linux-x86_64 FILE ninja-1.13.2-linux.zip
        SHA256 5749cbc4e668273514150a80e387a957f933c6ed3f5f11e03fb30955e2bbead6
        URLS "${twa_ninja_base}/ninja-linux.zip")

twa_dep(ninja-linux-aarch64 FILE ninja-1.13.2-linux-aarch64.zip
        SHA256 fd2cacc8050a7f12a16a2e48f9e06fca5c14fc4c2bee2babb67b58be17a607fc
        URLS "${twa_ninja_base}/ninja-linux-aarch64.zip")

twa_dep(ninja-windows-x86_64 FILE ninja-1.13.2-win.zip
        SHA256 07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65
        URLS "${twa_ninja_base}/ninja-win.zip")

twa_dep(ninja-windows-aarch64 FILE ninja-1.13.2-winarm64.zip
        SHA256 e52f0bdef9dfb1003229dbd6508a508c4073fd017247002adc66e5e806cb0391
        URLS "${twa_ninja_base}/ninja-winarm64.zip")

twa_dep(ninja-darwin FILE ninja-1.13.2-mac.zip
        SHA256 c99048673aa765960a99cf10c6ddb9f1fad506099ff0a0e137ad8960a88f321b
        URLS "${twa_ninja_base}/ninja-mac.zip")

# --- nfpm 2.47.0: .deb and .rpm from one description, on every host -----------------------------------
set(twa_nfpm_base "https://github.com/goreleaser/nfpm/releases/download/v2.47.0")

twa_dep(nfpm-linux-x86_64 FILE nfpm_2.47.0_Linux_x86_64.tar.gz
        SHA256 0660ca602b2d2d2ae4781a06c692b3eeb9d437ffea05b831d76e41f4a3188783
        URLS "${twa_nfpm_base}/nfpm_2.47.0_Linux_x86_64.tar.gz")

twa_dep(nfpm-linux-aarch64 FILE nfpm_2.47.0_Linux_arm64.tar.gz
        SHA256 1c0f5f2999b9a974bfb04fdb0cc3306096de530ac5dbb25d739cc5f5219c919c
        URLS "${twa_nfpm_base}/nfpm_2.47.0_Linux_arm64.tar.gz")

twa_dep(nfpm-windows-x86_64 FILE nfpm_2.47.0_Windows_x86_64.zip
        SHA256 788f88a3bba0d89baa639aba54ba28b384958878700d440ce199a7ff4a567f11
        URLS "${twa_nfpm_base}/nfpm_2.47.0_Windows_x86_64.zip")

# --- NSIS 3.10: Windows installer -----------------------------------------------------------------
# Run directly on a Windows host and through Wine on Linux; `makensis` from PATH takes precedence. The
# hash is not pinned yet (see above).
twa_dep(nsis FILE nsis-3.10.zip
        SHA256 ""
        URLS "https://downloads.sourceforge.net/project/nsis/NSIS%203/3.10/nsis-3.10.zip")

# --- OpenSSL 3.0 for Linux: headers and symbol list ---------------------------------------------------
# We link against the system libssl.so.3, which we do not ship. The build needs only the 3.0 headers
# (Ubuntu 22.04, the oldest API the program meets) and stub libraries made from the symbol list in
# scripts/openssl, the same list for x86_64 and aarch64. The Ubuntu pool drops old versions, so
# Launchpad is listed as a second source.
set(twa_openssl_linux_version 3.0.2-0ubuntu1.30)

twa_dep(openssl-linux-headers FILE "libssl-dev_${twa_openssl_linux_version}_amd64.deb"
        SHA256 8a47dfa7f9bd4d54ac9dc9a1db14891a9133841bf44f12c3db086f2d4321bac6
        URLS "https://archive.ubuntu.com/ubuntu/pool/main/o/openssl/libssl-dev_${twa_openssl_linux_version}_amd64.deb"
             "https://launchpad.net/ubuntu/+archive/primary/+files/libssl-dev_${twa_openssl_linux_version}_amd64.deb")

# --- FreeBSD: OpenSSL headers and libraries from the base system ------------------------------------
# base.txz is verified with the hash from the MANIFEST of the same release (as the FreeBSD installer
# does), so only the releases are listed here; `twa_openssl_freebsd` builds the URLs.
set(twa_freebsd_14 14.4-RELEASE)
set(twa_freebsd_15 15.1-RELEASE)

# --- OpenSSL 3.5 LTS for macOS: static, built from source --------------------------------------------
twa_dep(openssl-source FILE openssl-3.5.9.tar.gz
        SHA256 603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a
        URLS "https://github.com/openssl/openssl/releases/download/openssl-3.5.9/openssl-3.5.9.tar.gz")
