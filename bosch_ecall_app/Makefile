# CN:
# 这个 Makefile 设计为放在 QuecOpen SDK 工程树里编译。它会尝试包含上一级的
# sdk.mk，以获得交叉编译器、SDK include path 和链接参数。本地 Windows PC
# 通常不能直接编译，除非已经配置了完整 QuecOpen toolchain。
#
# EN:
# This Makefile is intended to be built with a QuecOpen SDK tree. It uses
# ../sdk.mk when present, otherwise it can use the imported SDK sibling folder.
# A normal local Windows PC usually cannot build it directly unless the complete
# QuecOpen toolchain has been configured.

CURR_DIR := $(shell pwd)
EMPTY :=
SPACE := $(EMPTY) $(EMPTY)

ifneq ($(findstring $(SPACE),$(CURR_DIR)),)
$(error ERROR: Project path contains spaces: '$(CURR_DIR)'. Move the SDK/app to a path without spaces before building)
endif

# CN:
# 优先使用 SDK 树内常规布局：bosch_ecall_app/ 放在 SDK 根目录下一层，
# 因此 ../sdk.mk 可用。当前工作区也支持把完整 SDK 作为兄弟目录导入；
# 若 ../sdk.mk 不存在，则自动使用下面这个 imported SDK 路径。
#
# EN:
# Prefer the normal SDK-tree layout where bosch_ecall_app/ is one level below
# the SDK root and ../sdk.mk exists. This workspace also supports the complete
# SDK imported as a sibling directory; if ../sdk.mk is missing, fall back to that
# imported SDK path. Override with `make SDK_MK=/path/to/sdk.mk` if needed.
SDK_MK ?=
DEFAULT_SDK_MK := ../sdk.mk
IMPORTED_SDK_MK := ../ql-ol-extsdk-ag590eeuebr01a022m1_ocpu_beta20260312_01.001.01/ql-ol-extsdk-ag590eeuebr01a022m1_ocpu_beta20260312_01.001.01/sdk.mk

ifeq ($(strip $(SDK_MK)),)
ifneq ($(wildcard $(DEFAULT_SDK_MK)),)
SDK_MK := $(DEFAULT_SDK_MK)
else ifneq ($(wildcard $(IMPORTED_SDK_MK)),)
SDK_MK := $(IMPORTED_SDK_MK)
endif
endif

ifneq ($(strip $(SDK_MK)),)
-include $(SDK_MK)
endif

# CN: 生成的目标程序名，以及本项目自己的 C object。
# EN: Target executable name and this project's own C objects.
QL_TARGET_EXE = bosch_ecall_app
QL_TARGET_OBJS = src/main.o src/msd_defines.o
QL_TARGET_DEPS = $(QL_TARGET_OBJS:.o=.d)

# CN: 使用 SDK 提供的 CFLAGS/LDFLAGS，并额外加入本项目 include 目录、GNSS location 库和 pthread。
# EN: Reuse SDK CFLAGS/LDFLAGS, then add this project's include path, the GNSS location lib, and pthread.
CFLAGS := $(QL_SDK_CFLAGS) $(QL_SDK_HARD_CFLAGS)
CFLAGS += -Iinclude -MMD -MP
LDFLAGS := $(QL_SDK_LDFLAGS) $(QL_SDK_LIBS) -lql_location -lpthread

.PHONY: all check-sdk clean

all: check-sdk $(QL_TARGET_EXE)

# CN:
# 如果没有 sdk.mk 或 SDK 变量缺失，直接报错，避免误以为本地普通 gcc 就能编译。
#
# EN:
# Fail early when sdk.mk or SDK variables are missing, so the user does not
# accidentally assume a normal host gcc build is enough.
check-sdk:
	@if [ -z "$(CC)" ] || [ -z "$(QL_SDK_CFLAGS)" ]; then \
		echo "ERROR: SDK build variables are missing."; \
		echo "Looked for SDK_MK='$(SDK_MK)'."; \
		echo "Place this folder under a QuecOpen SDK root, keep the imported SDK sibling directory, or run make SDK_MK=/path/to/sdk.mk."; \
		exit 1; \
	fi

%.o: %.c
	$(CC) -o $@ -c $^ $(CFLAGS)

$(QL_TARGET_EXE): $(QL_TARGET_OBJS)
	$(CC) -o $@ $(QL_TARGET_OBJS) $(LDFLAGS)

-include $(QL_TARGET_DEPS)

clean:
	$(RM) $(QL_TARGET_OBJS) $(QL_TARGET_DEPS) $(QL_TARGET_EXE)
