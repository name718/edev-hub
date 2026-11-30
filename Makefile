# 编译器和编译选项
CC     = clang
CFLAGS = -std=c11 -Wall -Wextra -Werror -Iinclude -g -fsanitize=address

# 声明伪目标（它们是命令名，不是磁盘上的文件）
.PHONY: test clean

# 1. 如何编译出 build/test_smoke
build/test_smoke: tests/test_smoke.c include/edev_common.h
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_smoke.c -o build/test_smoke

# 2. 敲 make test 时，先确保 build/test_smoke 编译好，再运行它
test: build/test_smoke
	./build/test_smoke

# 3. 敲 make clean 时，删掉编译产物
clean:
	rm -rf build
