# DeskBoxLite Makefile (MinGW-w64 GCC 14.2)

SHELL    := cmd.exe
CXX      := g++
WINDRES  := windres

BUILD_DIR := build
OBJ_DIR   := $(BUILD_DIR)/obj
TARGET    := $(BUILD_DIR)/DeskBoxLite.exe
TEST_BIN  := $(BUILD_DIR)/test_core.exe

COMMON_FLAGS := -std=c++20 -O2 -Wall -Wextra -MMD -MP -DUNICODE -D_UNICODE -DNOMINMAX -Isrc
CXXFLAGS     := $(COMMON_FLAGS) -ffunction-sections -fdata-sections -municode -mwindows
LDFLAGS      := -municode -mwindows -s -Wl,--gc-sections -static-libgcc -static-libstdc++ -Wl,-Bstatic -lpthread -Wl,-Bdynamic
TEST_CXXFLAGS := $(COMMON_FLAGS)
TEST_LDFLAGS  := -static-libgcc -static-libstdc++ -Wl,-Bstatic -lpthread -Wl,-Bdynamic

LIBS := -ld2d1 -ldwrite -ldwmapi -lshell32 -lole32 -loleaut32 -luuid -loleacc \
        -lcomctl32 -luxtheme -lgdi32 -luser32 -lshlwapi -ladvapi32 -lpsapi

CORE_SRCS := $(wildcard src/core/*.cpp)
FS_SRCS   := $(wildcard src/fs/*.cpp)
WIN_SRCS  := $(wildcard src/win/*.cpp)
UI_SRCS   := $(wildcard src/ui/*.cpp)
APP_SRCS  := $(wildcard src/app/*.cpp)
MAIN_SRC  := $(wildcard src/main.cpp)

ALL_SRCS  := $(CORE_SRCS) $(FS_SRCS) $(WIN_SRCS) $(UI_SRCS) $(APP_SRCS) $(MAIN_SRC)
ALL_OBJS  := $(patsubst src/%.cpp,$(OBJ_DIR)/%.o,$(ALL_SRCS))
RES_OBJ   := $(OBJ_DIR)/app.res.o

TEST_EXTRA_SRCS := src/win/AnimationDriver.cpp src/win/Backdrop.cpp src/win/DesktopDoubleClick.cpp src/win/DesktopLayer.cpp src/win/SnapCalculator.cpp src/fs/FileOperations.cpp src/fs/IconCache.cpp
TEST_SRCS       := $(CORE_SRCS) $(TEST_EXTRA_SRCS)
TEST_CORE_OBJS  := $(patsubst src/%.cpp,$(OBJ_DIR)/test/%.o,$(TEST_SRCS))
TEST_MAIN_OBJ   := $(OBJ_DIR)/test/test_core.o

.PHONY: all clean core tests run-tests

all: $(TARGET)

core: $(patsubst src/%.cpp,$(OBJ_DIR)/%.o,$(CORE_SRCS)) $(RES_OBJ)

$(TARGET): $(ALL_OBJS) $(RES_OBJ)
	@if not exist "$(BUILD_DIR)" mkdir "$(BUILD_DIR)"
	$(CXX) $(LDFLAGS) -o $@ $(ALL_OBJS) $(RES_OBJ) $(LIBS)

$(OBJ_DIR)/%.o: src/%.cpp
	@if not exist "$(subst /,\,$(dir $@))" mkdir "$(subst /,\,$(dir $@))"
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(RES_OBJ): resources/app.rc resources/app.ico resources/app.manifest
	@if not exist "$(subst /,\,$(dir $@))" mkdir "$(subst /,\,$(dir $@))"
	$(WINDRES) -I resources -i resources/app.rc -o $@

$(OBJ_DIR)/test/%.o: src/%.cpp
	@if not exist "$(subst /,\,$(dir $@))" mkdir "$(subst /,\,$(dir $@))"
	$(CXX) $(TEST_CXXFLAGS) -c $< -o $@

$(TEST_MAIN_OBJ): tests/test_core.cpp
	@if not exist "$(subst /,\,$(dir $@))" mkdir "$(subst /,\,$(dir $@))"
	$(CXX) $(TEST_CXXFLAGS) -c $< -o $@

$(TEST_BIN): $(TEST_CORE_OBJS) $(TEST_MAIN_OBJ)
	@if not exist "$(BUILD_DIR)" mkdir "$(BUILD_DIR)"
	$(CXX) $(TEST_LDFLAGS) -o $@ $(TEST_CORE_OBJS) $(TEST_MAIN_OBJ) $(LIBS)

tests: $(TEST_BIN)

run-tests: $(TEST_BIN)
	$(TEST_BIN)

clean:
	@if exist "$(subst /,\,$(OBJ_DIR))" rmdir /s /q "$(subst /,\,$(OBJ_DIR))"
	@if exist "$(subst /,\,$(TARGET))" del /q /f "$(subst /,\,$(TARGET))"
	@if exist "$(subst /,\,$(TEST_BIN))" del /q /f "$(subst /,\,$(TEST_BIN))"

-include $(ALL_OBJS:.o=.d)
-include $(TEST_CORE_OBJS:.o=.d) $(TEST_MAIN_OBJ:.o=.d)
