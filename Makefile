# 编译器
CC       := gcc

# 目录与文件
SRC_DIR   := src
BUILD_DIR := build
TARGET    := $(BUILD_DIR)/app

# 清理构建产物
clean:
	rm -rf $(BUILD_DIR)
