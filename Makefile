# Build and run the story frame.
#
# Everything below is overridable, either in the environment or on the
# command line:  make run BUILD_DIR=/tmp/build
#
# The build tree is deliberately not under /tmp: a Debug tree is ~16GB and
# /tmp is a 31GB tmpfs on this machine, so putting it there fills the tmpfs
# and takes the shell down with it.

BUILD_DIR ?= /media/null/ares/dev/telescript-build
DEPS_DIR  ?= /media/null/ares/dev/telescript-deps
JOBS      ?= 24

# The project builds with GCC. A clang new enough to be on PATH here rejects
# tg_owt, and CC/CXX may already point at one, so name the compilers.
CC_BIN  ?= gcc
CXX_BIN ?= g++

# Debian multiarch keeps the Qt shader baker somewhere the project's own
# find_program hints do not look.
QSB ?= /usr/lib/qt6/bin/qsb

# Any values work: the frame never reaches a server.
API_ID   ?= 17349
API_HASH ?= 344583e45741c457fe1862106095a5eb

BIN_DIR  := $(BUILD_DIR)/bin
APP      := $(BIN_DIR)/Telegram
PORTABLE := $(BIN_DIR)/TelegramForcePortable
LOG      := $(PORTABLE)/log.txt
PACK_SRC := Telegram/Resources/story

# -g1 keeps the tree near 16GB instead of blowing past 30.
CMAKE_FLAGS := \
	-G Ninja \
	-DCMAKE_BUILD_TYPE=Debug \
	-DCMAKE_C_COMPILER=$(CC_BIN) \
	-DCMAKE_CXX_COMPILER=$(CXX_BIN) \
	-DCMAKE_C_FLAGS_DEBUG="-g1 -O0" \
	-DCMAKE_CXX_FLAGS_DEBUG="-g1 -O0" \
	-DCMAKE_PREFIX_PATH=$(DEPS_DIR) \
	-DQSB_EXECUTABLE=$(QSB) \
	-DTDESKTOP_API_ID=$(API_ID) \
	-DTDESKTOP_API_HASH=$(API_HASH) \
	-DDESKTOP_APP_DISABLE_CRASH_REPORTS=ON \
	-DDESKTOP_APP_DISABLE_AUTOUPDATE=ON

.PHONY: all build configure reconfigure run start stop restart headless \
	pack reset log tail clean distclean help

all: build

help:
	@echo 'make build        compile (configures first if needed)'
	@echo 'make run          build, then start it on your desktop'
	@echo 'make stop         stop this build only, never your real Telegram'
	@echo 'make restart      stop, build, run'
	@echo 'make headless     run under Xvfb :99 and save a screenshot'
	@echo 'make pack         copy the story pack where you can edit it live'
	@echo 'make reset        forget story progress, keep the account'
	@echo 'make log          tail the app log'
	@echo 'make reconfigure  re-run cmake from scratch'
	@echo 'make distclean    delete the whole build tree'
	@echo
	@echo 'BUILD_DIR=$(BUILD_DIR)'
	@echo 'DEPS_DIR=$(DEPS_DIR)'

$(BUILD_DIR)/build.ninja:
	@echo '>> configuring into $(BUILD_DIR)'
	@cmake -S . -B $(BUILD_DIR) $(CMAKE_FLAGS)

configure: $(BUILD_DIR)/build.ninja

reconfigure:
	@rm -rf $(BUILD_DIR)/CMakeCache.txt $(BUILD_DIR)/CMakeFiles
	@cmake -S . -B $(BUILD_DIR) $(CMAKE_FLAGS)

build: $(BUILD_DIR)/build.ninja
	@ninja -C $(BUILD_DIR) -j $(JOBS) Telegram

# The real Telegram client's process is also called "Telegram", so matching
# by name would kill it too. Match the executable instead, and tolerate the
# " (deleted)" suffix /proc grows after a rebuild replaces the binary.
stop:
	@for p in $$(pgrep -x Telegram 2>/dev/null); do \
		exe=$$(readlink -f /proc/$$p/exe 2>/dev/null); \
		exe=$${exe% (deleted)}; \
		if [ "$$exe" = "$(APP)" ]; then \
			kill $$p && echo ">> stopped $$p"; \
		fi; \
	done; true

run start: build stop
	@mkdir -p $(PORTABLE)
	@cd $(BIN_DIR) && nohup ./Telegram >/dev/null 2>&1 & \
		sleep 2; echo ">> running: $(APP)"

restart: stop run

headless: build stop
	@mkdir -p $(PORTABLE)
	@pkill -x Xvfb 2>/dev/null; true
	@Xvfb :99 -screen 0 1280x900x24 >/dev/null 2>&1 & sleep 2
	@cd $(BIN_DIR) && DISPLAY=:99 QT_QPA_PLATFORM=xcb WAYLAND_DISPLAY= \
		nohup ./Telegram >/dev/null 2>&1 & sleep 20
	@import -display :99 -window root $(BUILD_DIR)/screenshot.png \
		&& echo ">> $(BUILD_DIR)/screenshot.png"

# Copies the bundled pack next to the data folder, where the runtime prefers
# it. Edit those files and just restart, no rebuild.
pack:
	@mkdir -p $(PORTABLE)/story
	@cp -r $(PACK_SRC)/. $(PORTABLE)/story/
	@echo ">> editable pack at $(PORTABLE)/story"

reset:
	@rm -f $(PORTABLE)/story/progress.json
	@echo '>> progress cleared'

log tail:
	@tail -f $(LOG)

clean:
	@ninja -C $(BUILD_DIR) -t clean

distclean:
	@rm -rf $(BUILD_DIR)
