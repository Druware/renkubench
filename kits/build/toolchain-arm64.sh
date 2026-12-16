# toolchain-arm64.sh: compiler and flags for the arm64 kit (sourced by kit-container.sh in $G).
#
# These are the flags of the existing cross-clang arm64 kit (clang 19, GNU cross binutils, the
# configured clang tree), copied from `jam -dx` output for SimpleTest/Application targets. They
# must stay unchanged: the acceptance test (SPEC §4.2) is that every existing kit binary comes out
# byte-identical. All paths are relative to the generated directory $G.

T=objects/haiku/arm64/release/tests
CC="clang -target aarch64-unknown-haiku -B $G/cross-tools-arm64/bin/aarch64-unknown-haiku-"
AR=$G/cross-tools-arm64/bin/aarch64-unknown-haiku-ar
GCCSYS=$(only_dir 'build_packages/gcc_syslibs-*-arm64')
GCCDEV=$(only_dir 'build_packages/gcc_syslibs_devel-*-arm64')
COMMON="-O2 -Wall -Wno-multichar -Wpointer-arith -Wsign-compare -Wno-unused-private-field -Wno-gnu-designator -Wno-builtin-requires-header -fno-strict-aliasing -fno-delete-null-pointer-checks -march=armv8-a+crc -nostdinc -U__WINT_TYPE__ -Xclang -fwchar-type=int -Xclang -fsigned-wchar -DARCH_arm64 -D__HAIKU_PRIMARY_PACKAGING_ARCH=\"arm64\" -DHAIKU_DISTRO_COMPATIBILITY_DEFAULT -DHAIKU_TARGET_PLATFORM_HAIKU -DHAIKU_REGULAR_BUILD -iquote ../build/user_config_headers -iquote ../build/config_headers -I clang_headers"
CXXINC="-I $GCCDEV/develop/headers/c++ -I $GCCDEV/develop/headers/c++/aarch64-unknown-haiku -I $GCCDEV/develop/headers/c++/backward -I $GCCDEV/develop/headers/c++/ext"
SYSINC="-I ../headers/glibc -I ../headers/posix -I $GCCDEV/develop/headers/gcc/include -I $GCCDEV/develop/headers/gcc/include-fixed -I ../headers -I ../headers/os -I ../headers/os/app -I ../headers/os/interface -I ../headers/os/kernel -I ../headers/os/storage -I ../headers/os/support -I ../headers/private/."
CXXFLAGS="-Wno-ctor-dtor-privacy -Woverloaded-virtual -Wno-non-c-typedef-for-linkage -Wno-non-power-of-two-alignment"
GLUE=objects/haiku/arm64/release/system/glue
LINK_PRE="-fuse-ld=bfd -fno-strict-aliasing -fno-delete-null-pointer-checks -march=armv8-a+crc -Xlinker --no-undefined -Xlinker -soname=_APP_ -nostdlib $GLUE/arch/arm64/crti.o $GLUE/crtbeginS.o $GLUE/start_dyn.o $GLUE/init_term_dyn.o"
LIBS_C="objects/haiku/arm64/release/system/libroot/libroot.so $GCCSYS/lib/libgcc_s.so.1 $GCCDEV/develop/lib/libgcc.a $GLUE/crtendS.o $GLUE/arch/arm64/crtn.o"
LIBS_BE="objects/haiku/arm64/release/kits/libbe.so $GCCSYS/lib/libstdc++.so $LIBS_C"
