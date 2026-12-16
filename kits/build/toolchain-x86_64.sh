# toolchain-x86_64.sh: compiler and flags for the x86_64 kit (sourced by kit-container.sh in $G).
#
# Haiku's standard gcc 13 cross toolchain (/tools/cross-tools-x86_64 in the
# renkuos-cross-compiler:x86_64-clang19 image) and a tree configured with
# --cross-tools-prefix for it. Flags copied from `jam -dx` output for SimpleTest/Application
# targets in such a tree. All paths are relative to the generated directory $G.

T=objects/haiku/x86_64/release/tests
CROSS=/tools/cross-tools-x86_64
CC="$CROSS/bin/x86_64-unknown-haiku-gcc"
AR=$CROSS/bin/x86_64-unknown-haiku-ar
GCCLIB=$(only_dir "$CROSS/lib/gcc/x86_64-unknown-haiku/*")
GCCSYS=$(only_dir 'build_packages/gcc_syslibs-*-x86_64')
GCCDEV=$(only_dir 'build_packages/gcc_syslibs_devel-*-x86_64')
COMMON="-O2 -Wall -Wno-multichar -Wpointer-arith -Wsign-compare -fno-strict-aliasing -fno-delete-null-pointer-checks -nostdinc -DARCH_x86_64 -D__HAIKU_PRIMARY_PACKAGING_ARCH=\"x86_64\" -DHAIKU_DISTRO_COMPATIBILITY_DEFAULT -DHAIKU_TARGET_PLATFORM_HAIKU -DHAIKU_REGULAR_BUILD -iquote ../build/user_config_headers -iquote ../build/config_headers"
CXXINC="-I $GCCDEV/develop/headers/c++ -I $GCCDEV/develop/headers/c++/x86_64-unknown-haiku -I $GCCDEV/develop/headers/c++/backward -I $GCCDEV/develop/headers/c++/ext"
SYSINC="-I ../headers/glibc -I ../headers/posix -I $GCCDEV/develop/headers/gcc/include -I $GCCDEV/develop/headers/gcc/include-fixed -I ../headers -I ../headers/os -I ../headers/os/app -I ../headers/os/interface -I ../headers/os/kernel -I ../headers/os/storage -I ../headers/os/support -I ../headers/private/."
CXXFLAGS="-Wno-ctor-dtor-privacy -Woverloaded-virtual"
GLUE=objects/haiku/x86_64/release/system/glue
LINK_PRE="-fno-strict-aliasing -fno-delete-null-pointer-checks -Xlinker --no-undefined -Xlinker -soname=_APP_ -nostdlib $GLUE/arch/x86_64/crti.o $GCCLIB/crtbeginS.o $GLUE/start_dyn.o $GLUE/init_term_dyn.o"
LIBS_C="objects/haiku/x86_64/release/system/libroot/libroot.so $GCCSYS/lib/libgcc_s.so.1 $GCCDEV/develop/lib/libgcc.a $GCCLIB/crtendS.o $GLUE/arch/x86_64/crtn.o"
LIBS_BE="objects/haiku/x86_64/release/kits/libbe.so $GCCSYS/lib/libstdc++.so $LIBS_C"
