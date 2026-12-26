CXX := g++
CXXFLAGS := -O3 -std=c++17 -pthread -MMD -MP

SRC_DIR := src
OBJ_DIR := src/obj
BIN_DIR := src/bin

COMMON_SRCS := \
	librlac++/crc.cpp \
	librlac++/durbin.cpp \
	librlac++/lpc.cpp \
	librlac++/md5.cpp \
	librlac++/metadata.cpp \
	librlac++/multichannel.cpp \
	librlac++/rice.cpp \
	librlac++/zigzag.cpp

ENCODE_SRCS := $(COMMON_SRCS) \
	librlac++/bitwriter.cpp \
	librlac++/blocks.cpp \
	librlac++/encoder.cpp \
	librlac++/frames.cpp \
	librlac++/heuristics.cpp \
	librlac++/rle.cpp \
	main/encoder.cpp

DECODE_SRCS := $(COMMON_SRCS) \
	librlac++/bitreader.cpp \
	librlac++/decoder.cpp \
	librlac++/membitreader.cpp \
	main/decoder.cpp

ENCODE_OBJS := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(ENCODE_SRCS))
DECODE_OBJS := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(DECODE_SRCS))
ALL_OBJS := $(sort $(ENCODE_OBJS) $(DECODE_OBJS))
DEPS := $(ALL_OBJS:.o=.d)

.PHONY: all encode decode clean

all: $(BIN_DIR)/encode $(BIN_DIR)/decode

encode: $(BIN_DIR)/encode

decode: $(BIN_DIR)/decode

$(BIN_DIR)/encode: $(ENCODE_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@

$(BIN_DIR)/decode: $(DECODE_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -rf $(OBJ_DIR) $(BIN_DIR)/encode $(BIN_DIR)/decode

-include $(DEPS)
