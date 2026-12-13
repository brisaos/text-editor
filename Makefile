BRISA_OS_DIR ?= ../../os
OS_BUILD     ?= $(BRISA_OS_DIR)/build
BUILD_DIR    ?= build

MUSL_CXX := REALGCC=g++ musl-gcc
CXXFLAGS := -std=c++17 -fno-exceptions -fno-rtti -nostdinc++ -Wall -Wextra -Werror -O2 -ffunction-sections -fdata-sections

INC_FLAGS := -isystem $(OS_BUILD)/uapi \
             -isystem $(OS_BUILD)/freetype/include \
             -isystem $(OS_BUILD)/harfbuzz/include \
             -isystem $(OS_BUILD)/imagelibs/include \
             -isystem $(OS_BUILD)/wayland/include \
             -isystem $(OS_BUILD)/protocols \
             -isystem $(OS_BUILD)/xkbcommon/include \
             -I$(BRISA_OS_DIR)/src/gfx \
             -I$(BRISA_OS_DIR)/src/ui \
             -Isrc

GFX_OBJS := $(BUILD_DIR)/gfx_canvas.o $(BUILD_DIR)/gfx_text.o $(BUILD_DIR)/gfx_image.o
LIBS     := $(OS_BUILD)/libui.a \
            $(GFX_OBJS) \
            $(OS_BUILD)/protocols/libwl_protocols.a \
            $(OS_BUILD)/wayland/lib/libwayland-client.a \
            $(OS_BUILD)/wayland/lib/libffi.a \
            $(OS_BUILD)/xkbcommon/lib/libxkbcommon.a \
            $(OS_BUILD)/freetype/lib/libfreetype.a \
            $(OS_BUILD)/harfbuzz/lib/libharfbuzz.a \
            $(OS_BUILD)/imagelibs/lib/libplutosvg.a \
            $(OS_BUILD)/imagelibs/lib/libplutovg.a \
            $(OS_BUILD)/imagelibs/lib/libpng.a \
            $(OS_BUILD)/imagelibs/lib/libz.a \
            $(OS_BUILD)/imagelibs/lib/libjpeg.a \
            -lm

CORE_SRCS := src/i18n_local.cpp src/config.cpp src/buffer.cpp src/file_io.cpp src/search.cpp src/syntax.cpp src/editor_view.cpp src/tab_strip.cpp src/status_bar.cpp src/find_bar.cpp src/file_dialog.cpp src/editor_app.cpp
APP_SRCS  := src/main.cpp
SRCS      := $(CORE_SRCS) $(APP_SRCS)

CORE_OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(CORE_SRCS))
APP_OBJS  := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(APP_SRCS))
OBJS      := $(CORE_OBJS) $(APP_OBJS)
DEPS      := $(OBJS:.o=.d) $(GFX_OBJS:.o=.d)

.PHONY: all unit-test check install clean

all: $(BUILD_DIR)/editor

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/gfx_%.o: $(BRISA_OS_DIR)/src/gfx/%.cpp | $(BUILD_DIR)
	$(MUSL_CXX) $(CXXFLAGS) -MMD -MP $(INC_FLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	mkdir -p $(dir $@)
	$(MUSL_CXX) $(CXXFLAGS) -MMD -MP $(INC_FLAGS) -c $< -o $@

$(BUILD_DIR)/editor: $(OBJS) $(GFX_OBJS) $(OS_BUILD)/libui.a
	$(MUSL_CXX) -static $(CXXFLAGS) -Wl,--gc-sections $(OBJS) $(LIBS) -o $@

install: all
	mkdir -p $(DESTDIR)/bin $(DESTDIR)/usr/share/apps $(DESTDIR)/usr/share/editor/locale
	cp $(BUILD_DIR)/editor $(DESTDIR)/bin/editor
	chmod 0755 $(DESTDIR)/bin/editor
	cp share/apps/editor.app $(DESTDIR)/usr/share/apps/editor.app
	chmod 0644 $(DESTDIR)/usr/share/apps/editor.app
	cp share/locale/*.lang $(DESTDIR)/usr/share/editor/locale/
	chmod 0644 $(DESTDIR)/usr/share/editor/locale/*.lang

unit-test: $(BUILD_DIR)/test_editor
	$(abspath $(BUILD_DIR))/test_editor

$(BUILD_DIR)/test_editor: tests/test_editor.cpp $(CORE_OBJS) $(GFX_OBJS) $(OS_BUILD)/libui.a | $(BUILD_DIR)
	$(MUSL_CXX) -static $(CXXFLAGS) -Wl,--gc-sections $(INC_FLAGS) \
		tests/test_editor.cpp $(CORE_OBJS) $(LIBS) -o $@

ANALYZER_FLAGS ?= -fanalyzer -Wno-analyzer-use-of-uninitialized-value -Wno-analyzer-possible-null-dereference -Wno-analyzer-possible-null-argument -Wno-analyzer-malloc-leak

check:
	for f in $(SRCS) tests/test_editor.cpp; do \
		[ -f "$$f" ] || continue; \
		$(MUSL_CXX) $(CXXFLAGS) $(ANALYZER_FLAGS) $(INC_FLAGS) -c "$$f" -o /dev/null || exit 1; \
	done

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS)
