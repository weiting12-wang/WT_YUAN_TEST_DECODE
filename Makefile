CXX = g++
CC  = gcc

# 檔案
CXX_SRC = sc710dec.cpp
C_SRC   = sample_util.c

CXX_OBJ = $(CXX_SRC:.cpp=.o)
C_OBJ   = sample_util.o  # 明確指定
OBJS    = $(CXX_OBJ) $(C_OBJ)

# 標頭與連結
CFLAGS = -I./include \
         -I../../../st_sample/include \
         -I../../../st_sample/include/mtl \
         -I../../../st_sample/include/src

LDFLAGS = -lX11 -L./lib/ -lqcap -lmtl -pthread -Wl,-rpath-link=./lib/

# 最終輸出
TARGET = sc710_NVENC_DEC

# Build 目標
$(TARGET): $(OBJS)
	$(CXX) $^ -o $@ $(LDFLAGS)

# C++ 編譯
sc710dec.o: sc710dec.cpp
	$(CXX) -g -c $< $(CFLAGS) -o $@

# C 編譯
sample_util.o: sample_util.c
	$(CC) -g -c $< $(CFLAGS) -o $@

# 清除
clean:
	rm -f $(TARGET) *.o



