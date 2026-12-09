BUILD_DIR = build
include $(N64_INST)/include/n64.mk

SRC = src/main.c
assets_png = $(wildcard assets/*.png)
assets_conv = $(addprefix filesystem/,$(notdir $(assets_png:%.png=%.sprite)))

all: drivegame.z64

# 32x32 textures, 16-bit colour so they fit in TMEM
filesystem/%.sprite: assets/%.png
	@mkdir -p $(dir $@)
	@echo "    [SPRITE] $@"
	@$(N64_MKSPRITE) --format RGBA16 -o filesystem "$<"

$(BUILD_DIR)/drivegame.dfs: $(assets_conv)
$(BUILD_DIR)/drivegame.elf: $(SRC:%.c=$(BUILD_DIR)/%.o)

drivegame.z64: N64_ROM_TITLE="Drive Game"
drivegame.z64: $(BUILD_DIR)/drivegame.dfs

clean:
	rm -rf $(BUILD_DIR) filesystem drivegame.z64

-include $(wildcard $(BUILD_DIR)/*/*.d)

.PHONY: all clean
