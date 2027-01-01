# Pixel Neko OS - Plants vs. Zombies (64-bit native port) + Native GOTY Trainer
# Builds both $(OUT_DIR)/pvz.pxe and $(OUT_DIR)/pvz_trainer.pxe

SDK_DIR ?= ../../sdk
OUT_DIR ?= ../../build/games
OBJ_DIR ?= $(OUT_DIR)/obj_pvz

.PHONY: all clean pvz trainer

all: pvz trainer

pvz:
	@$(MAKE) -f Makefile.pvz SDK_DIR="$(SDK_DIR)" OUT_DIR="$(OUT_DIR)" OBJ_DIR="$(OBJ_DIR)/pvz"

trainer:
	@$(MAKE) -f Makefile.trainer SDK_DIR="$(SDK_DIR)" OUT_DIR="$(OUT_DIR)" OBJ_DIR="$(OBJ_DIR)/trainer"

clean:
	@rm -rf "$(OBJ_DIR)" "$(OUT_DIR)/pvz.pxe" "$(OUT_DIR)/pvz_trainer.pxe"
