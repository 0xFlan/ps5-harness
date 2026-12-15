UNAME_S := $(shell uname -s)
WINDOWS :=
EXE :=
ifeq ($(OS),Windows_NT)
  WINDOWS := 1
  EXE := .exe
endif
CXX ?= c++
CC ?= cc
OPENSSL_CFLAGS := $(shell pkg-config --cflags openssl 2>/dev/null)
OPENSSL_LIBS := $(shell pkg-config --libs openssl 2>/dev/null)
ifeq ($(OPENSSL_LIBS),)
OPENSSL_PREFIX := $(shell brew --prefix openssl 2>/dev/null)
OPENSSL_CFLAGS := $(if $(OPENSSL_PREFIX),-I$(OPENSSL_PREFIX)/include,)
OPENSSL_LIBS := $(if $(OPENSSL_PREFIX),-L$(OPENSSL_PREFIX)/lib -lssl -lcrypto,-lssl -lcrypto)
endif
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Iinclude $(OPENSSL_CFLAGS)
ifeq ($(WINDOWS),1)
  # Winsock needs the Windows 8+ API set for WSAPoll and GetAdaptersAddresses.
  # The compatibility header is force included so every unit sees one socket
  # model. Warnings are errors on this platform by contract.
  CXXFLAGS += -D_WIN32_WINNT=0x0602 -DWIN32_LEAN_AND_MEAN -DNOMINMAX \
              -include include/ps5h/platform.h -Werror -pthread
endif
VERSION := $(shell cat VERSION)

# P2 package check. The SFO and icon come from host-only Python generators;
# eboot.bin and the ELF need the payload SDK. Require them whenever a console
# build is on disk, otherwise validate the two generated assets so a host-only
# checkout (CI) still tests clean.
PS5_TITLE_ID     := $(shell sed -n 's/^TITLE_ID[[:space:]]*:=[[:space:]]*//p' platform/ps5/title.mk)
PS5_PACKAGE      := .deps/ps5-build/$(PS5_TITLE_ID)
PS5_PACKAGE_MODE := $(if $(wildcard $(PS5_PACKAGE)/eboot.bin),,--assets-only)

ifeq ($(WINDOWS),1)
PLATFORM_LIBS := -lcurl $(OPENSSL_LIBS) -lws2_32 -liphlpapi -pthread
else ifeq ($(UNAME_S),Linux)
PLATFORM_LIBS := -lcurl $(OPENSSL_LIBS) -ldl -pthread
else
PLATFORM_LIBS := -lcurl $(OPENSSL_LIBS)
endif

# The local-model runtime is llama.cpp linked into this binary. It is kept out
# of the unit-test objects (which do not need a 500 MiB model or its server).
LLAMA_HOST ?= $(abspath .deps/llama-host)
ifeq ($(UNAME_S),Linux)
LLAMA_FRAMEWORKS :=
else
LLAMA_FRAMEWORKS := -framework Accelerate -framework Foundation -framework Metal -framework MetalKit -framework CoreFoundation -framework Security
endif
LLAMA_LIBS := \
  $(LLAMA_HOST)/tools/server/libllama-server-impl.a \
  $(LLAMA_HOST)/tools/server/libserver-context.a \
  $(LLAMA_HOST)/common/libllama-common.a \
  $(LLAMA_HOST)/common/libllama-common-base.a \
  $(LLAMA_HOST)/tools/mtmd/libmtmd.a \
  $(LLAMA_HOST)/src/libllama.a \
  $(LLAMA_HOST)/ggml/src/libggml.a \
  $(LLAMA_HOST)/ggml/src/libggml-cpu.a \
  $(LLAMA_HOST)/ggml/src/ggml-blas/libggml-blas.a \
  $(LLAMA_HOST)/ggml/src/ggml-metal/libggml-metal.a \
  $(LLAMA_HOST)/ggml/src/libggml-base.a \
  $(LLAMA_HOST)/vendor/hash/libvendor-hash.a \
  $(LLAMA_HOST)/tools/ui/libllama-ui.a \
  $(LLAMA_HOST)/vendor/cpp-httplib/libcpp-httplib.a \
  -lm $(LLAMA_FRAMEWORKS)

LIB_SRC := $(filter-out src/main.cpp src/local_model.cpp src/desktop_client.cpp,$(wildcard src/*.cpp))
LIB_OBJ := $(patsubst src/%.cpp,build/%.o,$(LIB_SRC))

# The in-process model is optional on a host build. The console package always
# links it (platform/ps5/Makefile); a host without the pinned llama.cpp archives
# still builds every other feature, and --local-model then reports that this
# build cannot run a model instead of failing at link time.
LLAMA_READY := $(wildcard $(LLAMA_HOST)/tools/server/libllama-server-impl.a)
ifeq ($(LLAMA_READY),)
LOCAL_MODEL_OBJ :=
LOCAL_MODEL_SRC :=
LOCAL_MODEL_LIBS :=
LOCAL_MODEL_DEFS :=
else
LOCAL_MODEL_OBJ := build/local_model.o
LOCAL_MODEL_SRC := src/local_model.cpp
LOCAL_MODEL_LIBS := $(LLAMA_LIBS)
LOCAL_MODEL_DEFS := -DPS5H_LOCAL_MODEL
endif
CXXFLAGS += $(LOCAL_MODEL_DEFS)

all: build/harness$(EXE)

# Standalone host builds. `desktop-bundle` builds and stages the native window
# plus its backend; both still need the system curl/OpenSSL libraries.
.PHONY: host desktop desktop-bundle
host: build/harness$(EXE)

# Native desktop windows. Each platform uses its own OS toolkit: AppKit on
# macOS, Win32 on Windows and GTK3 on Linux. No WebView, browser or Electron.
ifeq ($(WINDOWS),1)
DESKTOP_GUI_SRC := desktop/windows/main.cpp
DESKTOP_GUI_FLAGS :=
DESKTOP_GUI_LIBS := -mwindows -lcomctl32 -lgdi32 -luser32 -lole32 -lshell32
else ifeq ($(UNAME_S),Linux)
DESKTOP_GUI_SRC := desktop/linux/main.cpp
DESKTOP_GUI_FLAGS := $(shell pkg-config --cflags gtk+-3.0)
DESKTOP_GUI_LIBS := $(shell pkg-config --libs gtk+-3.0)
else
DESKTOP_GUI_SRC := desktop/macos/main.mm
DESKTOP_GUI_FLAGS := -fobjc-arc
DESKTOP_GUI_LIBS := -framework Cocoa
endif

build/desktop_client.o: src/desktop_client.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/desktop_gui.o: $(DESKTOP_GUI_SRC) | build
	$(CXX) $(CXXFLAGS) $(DESKTOP_GUI_FLAGS) -c $< -o $@

ifeq ($(WINDOWS),1)
DESKTOP_HISTORY_OBJ := build/win32_history_panel.o build/win32_history_flow.o
build/win32_history_panel.o: desktop/windows/history_panel.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/win32_history_flow.o: desktop/windows/history_flow.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@
else
DESKTOP_HISTORY_OBJ :=
endif

# The macOS control test is the same AppKit window compiled with the test hook.
# It drives the real pickers and Open folder action against a live backend.
ifeq ($(UNAME_S),Darwin)
MACOS_CONTROL_BIN := build/ps5h-desktop-test$(EXE)
build/desktop_gui_test.o: desktop/macos/main.mm | build
	$(CXX) $(CXXFLAGS) $(DESKTOP_GUI_FLAGS) -DPS5H_TEST_HOOKS -c $< -o $@
build/ps5h-desktop-test$(EXE): build/desktop_client.o build/desktop_gui_test.o build/desktop_sessions.o build/desktop_model.o build/desktop_access.o build/paths.o build/platform.o build/json.o build/net.o | build/harness$(EXE)
	$(CXX) $(CXXFLAGS) build/desktop_client.o build/desktop_gui_test.o build/desktop_sessions.o build/desktop_model.o build/desktop_access.o build/paths.o build/platform.o build/json.o build/net.o -o $@ $(DESKTOP_GUI_LIBS) $(PLATFORM_LIBS)
else
MACOS_CONTROL_BIN :=
endif

build/ps5h-desktop$(EXE): build/desktop_client.o build/desktop_gui.o build/desktop_sessions.o build/desktop_model.o build/desktop_access.o $(DESKTOP_HISTORY_OBJ) build/paths.o build/platform.o build/json.o build/net.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(DESKTOP_GUI_LIBS) $(PLATFORM_LIBS)

# Windows control test: the same Win32 window with PS5H_TEST_HOOKS, driven by
# --controls-test through the real combobox and Open folder handlers.
ifeq ($(WINDOWS),1)
WIN32_CONTROLS_BIN := build/ps5h-desktop-controls$(EXE)
build/win32_desktop_test.o: desktop/windows/main.cpp | build
	$(CXX) $(CXXFLAGS) -DPS5H_TEST_HOOKS -c $< -o $@
build/ps5h-desktop-controls$(EXE): build/desktop_client.o build/win32_desktop_test.o build/desktop_sessions.o build/desktop_model.o build/desktop_access.o $(DESKTOP_HISTORY_OBJ) build/json.o build/net.o build/paths.o build/platform.o | build/harness$(EXE)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(DESKTOP_GUI_LIBS) $(PLATFORM_LIBS)
else
WIN32_CONTROLS_BIN :=
endif

desktop-bundle: build/harness$(EXE) build/ps5h-desktop$(EXE)
	python3 tools/build_desktop.py

desktop: desktop-bundle
	@echo "Desktop bundle staged in build/desktop/"

build:
	@mkdir -p build

build/%.o: src/%.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/harness$(EXE): $(LIB_OBJ) $(LOCAL_MODEL_OBJ) build/main.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LOCAL_MODEL_LIBS) $(PLATFORM_LIBS)

build/core_test.o: tests/core_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/core_test$(EXE): $(LIB_OBJ) build/core_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/resources_test.o: tests/resources_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/resources_test$(EXE): $(LIB_OBJ) build/resources_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/runtime_test.o: tests/runtime_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/runtime_test$(EXE): $(LIB_OBJ) build/runtime_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/hardening_test.o: tests/hardening_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/hardening_test$(EXE): $(LIB_OBJ) build/hardening_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/agents_test.o: tests/agents_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/agents_test$(EXE): $(LIB_OBJ) build/agents_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/skills_test.o: tests/skills_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/skills_test$(EXE): $(LIB_OBJ) build/skills_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/memory_test.o: tests/memory_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/memory_test$(EXE): $(LIB_OBJ) build/memory_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/context_test.o: tests/context_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/context_test$(EXE): $(LIB_OBJ) build/context_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/hooks_test.o: tests/hooks_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/hooks_test$(EXE): $(LIB_OBJ) build/hooks_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/recall_test.o: tests/recall_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/recall_test$(EXE): $(LIB_OBJ) build/recall_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/subagent_test.o: tests/subagent_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/subagent_test$(EXE): $(LIB_OBJ) build/subagent_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/acp_test.o: tests/acp_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/acp_test$(EXE): $(LIB_OBJ) build/acp_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/permissions_test.o: tests/permissions_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/permissions_test$(EXE): $(LIB_OBJ) build/permissions_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/mcp_fixture$(EXE): tests/mcp_fixture.cpp build/json.o | build
	$(CXX) $(CXXFLAGS) $^ -o $@

build/mcp_test.o: tests/mcp_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/mcp_test$(EXE): $(LIB_OBJ) build/mcp_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/recon_test.o: tests/recon_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/recon_test$(EXE): $(LIB_OBJ) build/recon_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/mission_test.o: tests/mission_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/mission_test$(EXE): $(LIB_OBJ) build/mission_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/session_test.o: tests/session_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/session_test$(EXE): $(LIB_OBJ) build/session_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/power_tools_test.o: tests/power_tools_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/power_tools_test$(EXE): $(LIB_OBJ) build/power_tools_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/stream_test.o: tests/stream_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/stream_test$(EXE): $(LIB_OBJ) build/stream_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/checkpoint_test.o: tests/checkpoint_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/checkpoint_test$(EXE): $(LIB_OBJ) build/checkpoint_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/web_tools_test.o: tests/web_tools_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/web_tools_test$(EXE): $(LIB_OBJ) build/web_tools_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/media_tools_test.o: tests/media_tools_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/media_tools_test$(EXE): $(LIB_OBJ) build/media_tools_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/console_ui_test.o: tests/console_ui_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/console_ui_test$(EXE): $(LIB_OBJ) build/console_ui_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/garlic_test.o: tests/garlic_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/garlic_test$(EXE): $(LIB_OBJ) build/garlic_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/federation_test.o: tests/federation_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/federation_test$(EXE): $(LIB_OBJ) build/federation_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/compute_agent_test.o: tests/compute_agent_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/compute_agent_test$(EXE): $(LIB_OBJ) build/compute_agent_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

# server_test needs the network-gate test hook in server.cpp. Compile a
# separate test object so the production listener remains free of test code.
SERVER_TEST_DEFS := -DPS5H_TEST_HOOKS
LIB_OBJ_NO_SERVER := $(filter-out build/server.o,$(LIB_OBJ))

build/server_test.o: tests/server_test.cpp | build
	$(CXX) $(CXXFLAGS) $(SERVER_TEST_DEFS) -c $< -o $@

build/server_test_server.o: src/server.cpp | build
	$(CXX) $(CXXFLAGS) $(SERVER_TEST_DEFS) -c $< -o $@

build/server_test$(EXE): $(LIB_OBJ_NO_SERVER) build/server_test.o build/server_test_server.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/home_tile_test.o: tests/home_tile_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/home_tile_test$(EXE): $(LIB_OBJ) build/home_tile_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

# Native desktop history and reopen path. This links the same DesktopClient
# calls the AppKit and Win32 windows use against a seeded local backend.
build/desktop_sessions_test.o: tests/desktop_sessions_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/desktop_sessions_test$(EXE): $(LIB_OBJ) build/desktop_client.o build/desktop_sessions_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

# Shared model/effort/reasoning picker logic, plus the same live backend calls
# the macOS and Win32 windows make.
build/desktop_model_test.o: tests/desktop_model_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/desktop_model_test$(EXE): $(LIB_OBJ) build/desktop_client.o build/desktop_model_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

# The Win32 history and reopen test creates the real owner-drawn list control
# and sends the real selection notification. It skips on non-Windows hosts.
build/win32_history_test.o: tests/win32_history_test.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

ifeq ($(WINDOWS),1)
build/win32_history_test$(EXE): $(LIB_OBJ) build/desktop_client.o $(DESKTOP_HISTORY_OBJ) build/win32_history_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS) -lgdi32 -luser32
else
build/win32_history_test$(EXE): build/win32_history_test.o
	$(CXX) $(CXXFLAGS) $^ -o $@
endif

# The provider round-trip test needs the cleartext-loopback policy, which only
# exists in builds defining PS5H_TEST_HOOKS. Production targets never set it.
E2E_DEFS := -DPS5H_TEST_HOOKS

build/harness_e2e$(EXE): $(LIB_SRC) $(LOCAL_MODEL_SRC) src/main.cpp | build
	$(CXX) $(CXXFLAGS) $(E2E_DEFS) $^ -o $@ $(LOCAL_MODEL_LIBS) $(PLATFORM_LIBS)

build/e2e_agent_test$(EXE): tests/e2e_agent_test.cpp $(LIB_SRC) | build
	$(CXX) $(CXXFLAGS) $(E2E_DEFS) $^ -o $@ $(PLATFORM_LIBS)

build/policy_surface_test$(EXE): tests/policy_surface_test.cpp src/policy.cpp src/net.cpp | build
	$(CXX) $(CXXFLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/ps5_package_test$(EXE): tests/ps5_package_test.cpp | build
	$(CXX) $(CXXFLAGS) $< -o $@

# Browser check for the PS5 controller path: a simulated DualSense changes
# Reasoning effort and activates Apply on the real page. The test skips when
# node or Chrome is absent.
ifeq ($(WINDOWS),1)
win32-controls-test: build/ps5h-desktop-controls$(EXE)
	./build/ps5h-desktop-controls$(EXE) --controls-test
else
win32-controls-test:
	@echo "win32-controls-test: SKIP (Windows only)"
endif

# Repeatable cross-host proof: compile the Win32 backend, desktop app and all
# Windows test executables from this tree with MinGW-w64 in a fresh temporary
# directory, then run the full Windows test set and native app test modes under
# Wine. Set PS5H_WIN_PREFIX, WINE or WINEPREFIX when the tools are not in the
# default locations.
win32-wine-test:
	python3 tools/win32_wine_test.py

ps5-controls-test: build/harness_e2e$(EXE)
	@if command -v node >/dev/null 2>&1; then \
		node tests/ps5_controls_browser_test.mjs; \
	else \
		echo "ps5_controls_browser_test: SKIP (node unavailable)"; \
	fi

# Browser-engine check for the console reconnect path. Chrome is driven over
# the DevTools protocol with no npm dependency. This target runs whenever node
# is present; the test itself skips clearly if Chrome or openssl is absent.
reconnect-test: build/harness$(EXE)
	@if command -v node >/dev/null 2>&1; then \
		CHROME_BIN="$(RECONNECT_CHROME)" node tests/reconnect_browser_test.mjs; \
	else \
		echo "reconnect_browser_test: SKIP (node unavailable)"; \
	fi

# Build a self-hosted user bundle. The package is produced from this checkout;
# the bundle explicitly excludes .deps, build outputs, configs and secrets.
release:
	$(MAKE) -C platform/ps5 clean
	$(MAKE) -C platform/ps5 package
	python3 tools/make_release.py

# Build one zip that also contains the on-console GGUF. Set LOCAL_MODEL to the
# downloaded Qwen3.5-0.8B-Q4_K_M.gguf path.
LOCAL_MODEL ?= $(HOME)/Downloads/Qwen3.5-0.8B-Q4_K_M.gguf
local-kit:
	$(MAKE) -C platform/ps5 package
	python3 tools/make_release.py --model "$(LOCAL_MODEL)"

test: build/harness$(EXE) build/harness_e2e$(EXE) build/policy_surface_test$(EXE) build/core_test$(EXE) build/resources_test$(EXE) build/runtime_test$(EXE) build/hardening_test$(EXE) build/agents_test$(EXE) build/skills_test$(EXE) build/memory_test$(EXE) build/context_test$(EXE) build/hooks_test$(EXE) build/recall_test$(EXE) build/subagent_test$(EXE) build/acp_test$(EXE) build/permissions_test$(EXE) build/mcp_fixture$(EXE) build/mcp_test$(EXE) build/recon_test$(EXE) build/mission_test$(EXE) build/session_test$(EXE) build/power_tools_test$(EXE) build/stream_test$(EXE) build/checkpoint_test$(EXE) build/web_tools_test$(EXE) build/media_tools_test$(EXE) build/console_ui_test$(EXE) build/federation_test$(EXE) build/garlic_test$(EXE) build/compute_agent_test$(EXE) build/server_test$(EXE) build/home_tile_test$(EXE) build/desktop_sessions_test$(EXE) build/desktop_model_test$(EXE) build/win32_history_test$(EXE) $(WIN32_CONTROLS_BIN) $(MACOS_CONTROL_BIN) build/e2e_agent_test$(EXE) build/ps5_package_test$(EXE)
	./build/policy_surface_test$(EXE)
	./build/core_test$(EXE)
	./build/resources_test$(EXE)
	./build/runtime_test$(EXE)
	./build/hardening_test$(EXE)
	./build/agents_test$(EXE)
	./build/skills_test$(EXE)
	./build/memory_test$(EXE)
	./build/context_test$(EXE)
	./build/hooks_test$(EXE)
	./build/recall_test$(EXE)
	./build/subagent_test$(EXE)
	./build/acp_test$(EXE)
	./build/permissions_test$(EXE)
	./build/mcp_test$(EXE) ./build/mcp_fixture$(EXE)
	./build/recon_test$(EXE)
	./build/mission_test$(EXE)
	./build/session_test$(EXE)
	./build/power_tools_test$(EXE)
	./build/stream_test$(EXE)
	./build/checkpoint_test$(EXE)
	./build/web_tools_test$(EXE)
	./build/media_tools_test$(EXE)
	./build/console_ui_test$(EXE)
	./build/desktop_sessions_test$(EXE)
	./build/desktop_model_test$(EXE)
	./build/win32_history_test$(EXE)
ifneq ($(MACOS_CONTROL_BIN),)
	./build/ps5h-desktop-test$(EXE) --control-test
endif
	./build/federation_test$(EXE)
	./build/garlic_test$(EXE)
	./build/compute_agent_test$(EXE)
	./build/server_test$(EXE)
	./build/home_tile_test$(EXE)
ifneq ($(WINDOWS),1)
	@$(MAKE) ps5-controls-test
	@$(MAKE) reconnect-test
	@$(MAKE) -C platform/ps5 host-assets
	./build/ps5_package_test$(EXE) $(PS5_PACKAGE) $(PS5_PACKAGE_MODE)
else
	./build/ps5h-desktop-controls$(EXE) --controls-test
	@echo "reconnect-test: SKIP (no Chrome driver on the Windows runner)"
	@echo "ps5_package_test: SKIP (PS5 assets are not built on Windows)"
endif
	./build/e2e_agent_test$(EXE)

tools: build/harness$(EXE)
	./build/harness$(EXE) --tools --endpoints examples/endpoints

examples/plugins/hello/hello.so: examples/plugins/hello/hello.c | build
	$(CC) -std=c11 -O2 -shared -fPIC -Iinclude $< -o $@

plugin-example: examples/plugins/hello/hello.so

# Fuzzing. The HTTP backend is stubbed so fuzzing never touches a socket, and
# manifests are generated with a fixed public base URL so policy checks cannot
# trigger DNS.
#
# Apple's clang ships no libFuzzer runtime, so the default targets use a
# deterministic ASan+UBSan driver. `make fuzz-libfuzzer` builds the real
# coverage-guided targets where the runtime exists (Linux/LLVM).
FUZZ_FLAGS := -std=c++20 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude -DPS5H_HTTP_STUB
FUZZ_SRCS := src/json.cpp src/core.cpp src/endpoints.cpp src/policy.cpp src/http.cpp
FUZZ_RECON_SRCS := src/recon.cpp src/paths.cpp src/sha256.cpp src/core.cpp src/json.cpp
FUZZ_MISSION_SRCS := src/mission_parse.cpp src/json.cpp
FUZZ_LIBS := $(if $(filter Linux,$(UNAME_S)),-pthread,)
FUZZ_ASAN_OPTIONS := detect_leaks=1:halt_on_error=1
ifeq ($(UNAME_S),Darwin)
# Apple's AddressSanitizer has no LeakSanitizer. `make leaks-check` uses the
# system leaks tool on plain builds instead.
FUZZ_ASAN_OPTIONS := detect_leaks=0:halt_on_error=1
endif

build/fuzz_json_driver: fuzz/driver.cpp fuzz/fuzz_json.cpp $(FUZZ_SRCS) | build
	$(CXX) $(FUZZ_FLAGS) $^ -o $@

build/fuzz_manifest_driver: fuzz/driver.cpp fuzz/fuzz_manifest.cpp $(FUZZ_SRCS) | build
	$(CXX) $(FUZZ_FLAGS) $^ -o $@

build/fuzz_recon_driver: fuzz/driver.cpp fuzz/fuzz_recon.cpp $(FUZZ_RECON_SRCS) | build
	$(CXX) $(FUZZ_FLAGS) $^ -o $@ $(FUZZ_LIBS)

build/fuzz_mission_driver: fuzz/driver.cpp fuzz/fuzz_mission.cpp $(FUZZ_MISSION_SRCS) | build
	$(CXX) $(FUZZ_FLAGS) $^ -o $@

fuzz: build/fuzz_json_driver build/fuzz_manifest_driver build/fuzz_recon_driver build/fuzz_mission_driver

fuzz-run: fuzz
	ASAN_OPTIONS=$(FUZZ_ASAN_OPTIONS) UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./build/fuzz_json_driver 20000
	ASAN_OPTIONS=$(FUZZ_ASAN_OPTIONS) UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./build/fuzz_manifest_driver 20000
	ASAN_OPTIONS=$(FUZZ_ASAN_OPTIONS) UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./build/fuzz_recon_driver 20000
	ASAN_OPTIONS=$(FUZZ_ASAN_OPTIONS) UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./build/fuzz_mission_driver 20000

LIBFUZZER_FLAGS := -std=c++20 -g -O1 -fsanitize=fuzzer,address -fno-omit-frame-pointer -Iinclude -DPS5H_HTTP_STUB

fuzz-libfuzzer: build/fuzz_json build/fuzz_manifest build/fuzz_recon build/fuzz_mission

build/fuzz_json: fuzz/fuzz_json.cpp src/json.cpp | build
	$(CXX) $(LIBFUZZER_FLAGS) $^ -o $@

build/fuzz_manifest: fuzz/fuzz_manifest.cpp $(FUZZ_SRCS) | build
	$(CXX) $(LIBFUZZER_FLAGS) $^ -o $@

build/fuzz_recon: fuzz/fuzz_recon.cpp $(FUZZ_RECON_SRCS) | build
	$(CXX) $(LIBFUZZER_FLAGS) $^ -o $@ $(FUZZ_LIBS)

build/fuzz_mission: fuzz/fuzz_mission.cpp $(FUZZ_MISSION_SRCS) | build
	$(CXX) $(LIBFUZZER_FLAGS) $^ -o $@

# Plain -O1 builds for the system leaks tool on macOS. ASan's allocator and
# leak checker cannot coexist there, so this covers the leak leg separately.
PLAIN_FUZZ_FLAGS := -std=c++20 -g -O1 -Iinclude -DPS5H_HTTP_STUB

build/fuzz_recon_plain: fuzz/driver.cpp fuzz/fuzz_recon.cpp $(FUZZ_RECON_SRCS) | build
	$(CXX) $(PLAIN_FUZZ_FLAGS) $^ -o $@ $(FUZZ_LIBS)

build/fuzz_mission_plain: fuzz/driver.cpp fuzz/fuzz_mission.cpp $(FUZZ_MISSION_SRCS) | build
	$(CXX) $(PLAIN_FUZZ_FLAGS) $^ -o $@

# Deterministic host tests under the same sanitizers as the fuzz drivers. The
# tests cover path containment and mission execution as well as the parsers.
SAN_FLAGS := -std=c++20 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude
SAN_ASAN_OPTIONS := detect_leaks=1:halt_on_error=1
ifeq ($(UNAME_S),Darwin)
SAN_ASAN_OPTIONS := detect_leaks=0:halt_on_error=1
endif

build/recon_test_san: tests/recon_test.cpp $(LIB_SRC) | build
	$(CXX) $(SAN_FLAGS) $^ -o $@ $(PLATFORM_LIBS)

build/mission_test_san: tests/mission_test.cpp $(LIB_SRC) | build
	$(CXX) $(SAN_FLAGS) $^ -o $@ $(PLATFORM_LIBS)

sanitize-test: build/recon_test_san build/mission_test_san
	ASAN_OPTIONS=$(SAN_ASAN_OPTIONS) UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./build/recon_test_san
	ASAN_OPTIONS=$(SAN_ASAN_OPTIONS) UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./build/mission_test_san

leaks-check: build/fuzz_recon_plain build/fuzz_mission_plain
ifeq ($(UNAME_S),Darwin)
	leaks -atExit -- ./build/fuzz_recon_plain 2000
	leaks -atExit -- ./build/fuzz_mission_plain 20000
else
	@echo "macOS leaks tool unavailable; use make fuzz-run for LeakSanitizer"
endif

clean:
	rm -rf build examples/plugins/hello/hello.so

.PHONY: all test release local-kit ps5-controls-test win32-controls-test win32-wine-test reconnect-test tools plugin-example fuzz fuzz-run fuzz-libfuzzer sanitize-test leaks-check clean
