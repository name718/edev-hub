# 编译器和编译选项
CC     = clang
CFLAGS = -std=c11 -Wall -Wextra -Werror -Iinclude -g -pthread -fsanitize=address

# 声明伪目标（它们是命令名，不是磁盘上的文件）
.PHONY: test clean

# 1. 编译 test_smoke
build/test_smoke: tests/test_smoke.c include/edev_common.h
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_smoke.c -o build/test_smoke

# 2. 编译 test_ringbuf（需要把 ringbuf.c 一起编进去）
build/test_ringbuf: tests/test_ringbuf.c src/core/ringbuf.c include/edev_ringbuf.h include/edev_common.h
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_ringbuf.c src/core/ringbuf.c -o build/test_ringbuf

# 3. 编译 test_proto（需要把 proto.c 一起编进去）
build/test_proto: tests/test_proto.c src/core/proto.c include/edev_proto.h include/edev_common.h
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_proto.c src/core/proto.c -o build/test_proto

# 4. 编译 Day 6 日志前端
build/async_log.o: src/core/async_log.c include/edev_log.h include/edev_common.h
	mkdir -p build
	$(CC) $(CFLAGS) -c src/core/async_log.c -o build/async_log.o

# 5. 敲 make test 时，编译模块并运行所有测试
test: build/test_smoke build/test_ringbuf build/test_proto build/async_log.o
	./build/test_smoke
	./build/test_ringbuf
	./build/test_proto

# 6. 敲 make clean 时，删掉编译产物
clean:
	rm -rf build
