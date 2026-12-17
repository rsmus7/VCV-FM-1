# VibeFM – VCV Rack plugin
# SPDX-License-Identifier: GPL-3.0-or-later

RACK_DIR ?= ../Rack-SDK

# Rack's ARCH_OS/ARCH_CPU detection, needed for the conditionals below
include $(RACK_DIR)/arch.mk

FLAGS += -Isrc -Idep -Idep/wamr/core/iwasm/include -Idep/wamr/core/iwasm/common \
	-Idep/wamr/core/iwasm/interpreter -Idep/wamr/core/shared/utils \
	-Idep/wamr/core/shared/mem-alloc -Idep/wamr/core/shared/platform/include \
	-I$(WAMR_PLATFORM_DIR) $(if $(ARCH_WIN),,-Idep/wamr/core/shared/platform/common/posix)

CFLAGS += -std=gnu11

# WAMR target CPU / platform: derived from Rack's arch detection
# (honors CROSS_COMPILE / CC, set by cross toolchains and CI)
ifeq ($(ARCH_ARM64),1)
WAMR_TARGET := -DBUILD_TARGET_AARCH64
else
WAMR_TARGET := -DBUILD_TARGET_X86_64
endif

ifeq ($(ARCH_WIN),1)
WAMR_PLATFORM := -DBH_PLATFORM_WINDOWS -DHAVE_STRUCT_TIMESPEC -D_WINSOCK_DEPRECATED_NO_WARNINGS
else ifeq ($(ARCH_MAC),1)
WAMR_PLATFORM := -DBH_PLATFORM_DARWIN
else
WAMR_PLATFORM := -DBH_PLATFORM_LINUX
endif

WAMR_DEFINES := $(WAMR_PLATFORM) $(WAMR_TARGET) -D_GNU_SOURCE \
	-DWASM_ENABLE_INTERP=1 -DWASM_ENABLE_FAST_INTERP=0 -DWASM_ENABLE_AOT=0 \
	-DWASM_ENABLE_JIT=0 -DWASM_ENABLE_LLVM_LIBRARY=0 \
	-DWASM_ENABLE_LIBC_WASI=0 -DWASM_ENABLE_LIBC_BUILTIN=0 \
	-DWASM_ENABLE_BULK_MEMORY=1 -DWASM_ENABLE_BULK_MEMORY_OPT=1 \
	-DWASM_ENABLE_SHARED_MEMORY=1 -DWASM_ENABLE_MULTI_MODULE=0 \
	-DWASM_ENABLE_APP_FRAMEWORK=0 -DWASM_ENABLE_BASE_LIB=0 \
	-DWASM_ENABLE_MINI_LOADER=0 -DWASM_ENABLE_SIMD=0 \
	-DWASM_ENABLE_GC=0 -DWASM_ENABLE_REF_TYPES=1 \
	-DWASM_ENABLE_STRINGREF=0 -DWASM_ENABLE_TAIL_CALL=1 \
	-DWASM_ENABLE_EXTENDED_CONST_EXPR=1 -DWASM_ENABLE_RELAXED_SIMD=0 \
	-DWASM_ENABLE_THREADS=1 -DWASM_ENABLE_ESP_THREAD=0 \
	-DWASM_ENABLE_DEBUG_INTERP=0 -DWASM_ENABLE_FAST_JIT=0 \
	-DWASM_ENABLE_LAZY_JIT=0 -DWASM_ENABLE_WAMR_COMPILER=0 \
	-DWASM_ENABLE_DUMP_CALL_STACK=0 -DWASM_ENABLE_PERF_PROFILING=0 \
	-DWASM_ENABLE_AOT_INTRINSICS=0 -DWASM_ENABLE_QUICK_AOT_ENTRY=0 \
	-DWASM_ENABLE_OPCODE_COUNTER=0 -DWASM_ENABLE_MODULE_INST_CONTEXT=0 \
	-DWASM_ENABLE_SHRUNK_MEMORY=1 -DWASM_ENABLE_WORD_ALIGN_READ=0 \
	-DWASM_ENABLE_HW_BOUND_CHECK=0 -DWASM_DISABLE_HW_BOUND_CHECK=1 \
	-DWASM_DISABLE_STACK_HW_BOUND_CHECK=0 -DWASM_DISABLE_WAKEUP_BLOCKING_OP=0 \
	-DWASM_DISABLE_WRITE_GS_BASE=0 -DWASM_ENABLE_FUZZ_TEST=0 \
	-DWASM_ENABLE_LOG=0 -DWASM_ENABLE_WASM_CACHE=0 \
	-DWASM_ENABLE_LOAD_CUSTOM_SECTION=0 -DWASM_ENABLE_CUSTOM_NAME_SECTION=0 \
	-DWASM_ENABLE_WASM_EXCEPTION=0 -DWASM_ENABLE_MEMORY_MAPPING=0 \
	-DWASM_ENABLE_MULTI_MEMORY=0 -DWASM_ENABLE_MEMORY64=0 \
	-DWASM_ENABLE_GC_EE=0 -DWASM_ENABLE_GC_RUN_TIME=0 \
	-DWASM_ENABLE_SIMDE=0 -DWASM_ENABLE_SPHINXSDK=0 \
	-DWASM_ENABLE_C_WASM_API=0 -DWASM_ENABLE_EVM=0 \
	-DWASM_ENABLE_SGX_PLATFORM=0 -DWASM_ENABLE_SYSCALL=0 \
	-DWASM_ENABLE_VM_AGENT=0 -DWASM_ENABLE_TRACE_CALL_STACK=0 \
	-DWASM_GLOBAL_HEAP_SIZE=16777216 -DWASM_POOL_ENABLE=1 \
	-DBH_ENABLE_GC_CORRUPTION_CHECK=0 -DBH_ENABLE_GC_VERIFY=0 \
	-DBH_FREE=wasm_runtime_free -DBH_MALLOC=wasm_runtime_malloc \
	-DWASM_ENABLE_WASM_TIME=0 -DWASM_ENABLE_WASM_CACHE=0

ifeq ($(ARCH_WIN),1)
WAMR_PLATFORM_SOURCES := $(filter-out %win_file.c, $(wildcard dep/wamr/core/shared/platform/windows/*.c)) \
	dep/wamr/core/shared/platform/windows/win_atomic.cpp \
	dep/wamr/core/shared/platform/common/memory/mremap.c
else
WAMR_PLATFORM_SOURCES := dep/wamr/core/shared/platform/$(if $(ARCH_MAC),darwin,linux)/platform_init.c \
	$(filter-out %posix_clock.c %posix_file.c %posix_socket.c %posix_ipc.c, $(wildcard dep/wamr/core/shared/platform/common/posix/*.c)) \
	dep/wamr/core/shared/platform/common/memory/mremap.c
endif

ifeq ($(ARCH_WIN),1)
WAMR_ARCH_SRC := dep/wamr/core/iwasm/common/arch/invokeNative_mingw_x64.s
WAMR_PLATFORM_DIR := dep/wamr/core/shared/platform/windows
else ifeq ($(ARCH_ARM64),1)
WAMR_ARCH_SRC := dep/wamr/core/iwasm/common/arch/invokeNative_aarch64.s
else
WAMR_ARCH_SRC := dep/wamr/core/iwasm/common/arch/invokeNative_em64.s
endif

ifeq ($(ARCH_MAC),1)
WAMR_PLATFORM_DIR := dep/wamr/core/shared/platform/darwin
else ifneq ($(ARCH_WIN),1)
WAMR_PLATFORM_DIR := dep/wamr/core/shared/platform/linux
endif

WAMR_SOURCES := $(filter-out %wasm_interp_fast.c %wasm_mini_loader.c, $(wildcard dep/wamr/core/iwasm/interpreter/*.c)) \
	$(filter-out %wasm_application.c, $(wildcard dep/wamr/core/iwasm/common/*.c)) \
	$(wildcard dep/wamr/core/shared/utils/*.c) \
	$(wildcard dep/wamr/core/shared/mem-alloc/*.c) \
	$(wildcard dep/wamr/core/shared/mem-alloc/ems/*.c) \
	$(WAMR_PLATFORM_SOURCES) \
	$(wildcard dep/wamr/core/shared/platform/shared/*.c)

MINIZ_SOURCES := dep/miniz.c dep/miniz_tinfl.c dep/miniz_tdef.c dep/miniz_zip.c

# invokeNative is hand-written assembly; Rack's compile.mk has no .s rule.
# On GNU as the #ifndef lines pass through as comments; on Apple's assembler
# the file must be preprocessed (Darwin symbol name is _invokeNative).
OBJECTS += build/$(WAMR_ARCH_SRC).o
build/$(WAMR_ARCH_SRC).o: $(WAMR_ARCH_SRC)
	@mkdir -p $(dir $@)
ifeq ($(ARCH_WIN),1)
	$(CC) $(CFLAGS) $(WAMR_DEFINES) -c -o $@ $<
else
	$(CC) $(CFLAGS) $(WAMR_DEFINES) -x assembler-with-cpp -c -o $@ $<
endif

SOURCES += $(filter src/%.cpp,$(wildcard src/*.cpp)) \
	$(MINIZ_SOURCES) $(WAMR_SOURCES)

# WAMR is C (plus one .cpp for Windows atomics); suppress its warnings
$(foreach s,$(WAMR_SOURCES),$(eval build/$(s).o: CFLAGS += $(WAMR_DEFINES) -w))
$(foreach s,$(WAMR_SOURCES),$(eval build/$(s).o: CXXFLAGS += $(WAMR_DEFINES) -w))

ifeq ($(ARCH_WIN),1)
LDFLAGS += -lws2_32 -lntdll -lpthread
else
LDFLAGS += -lpthread -ldl -lm
endif

DISTRIBUTABLES += res $(wildcard LICENSE*)

include $(RACK_DIR)/plugin.mk
