CXX      = g++
CXXFLAGS = -std=c++17 -Wall -Wextra -Werror -Wswitch-enum -MMD -MP
LDFLAGS  = -lstdc++fs

BUILD_DIR = ../build/compiler
BIN_DIR   = ../bin
TARGET    = $(BIN_DIR)/slidsc

SRCS      = main.cpp lex.cpp numeric.cpp grammar.cpp resolve.cpp constfold.cpp classify.cpp desugar.cpp optimize.cpp codegen.cpp strings.cpp widen.cpp token.cpp parse.cpp ast.cpp diagnostic.cpp
OBJS      = $(addprefix $(BUILD_DIR)/, $(SRCS:.cpp=.o))
DEPS      = $(OBJS:.o=.d)

.PHONY: all clean print-bins

all: $(BUILD_DIR) $(BIN_DIR) $(TARGET)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BIN_DIR):
	mkdir -p $(BIN_DIR)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDFLAGS)

$(BUILD_DIR)/%.o: %.cpp
	$(CXX) $(CXXFLAGS) -I$(BUILD_DIR) -c -o $@ $<

# help.txt is the --help text: wrapped in a raw string literal and #included
# by main.cpp, so editing it rebuilds main.o.
$(BUILD_DIR)/help.inc: help.txt | $(BUILD_DIR)
	{ printf 'R"SLIDSHELP('; cat $<; printf ')SLIDSHELP"\n'; } > $@

$(BUILD_DIR)/main.o: $(BUILD_DIR)/help.inc

clean:
	rm -f $(OBJS) $(DEPS) $(TARGET) $(BUILD_DIR)/help.inc

# One line per binary, "<absolute path> <directory>", for make.sh's
# name-clash check (the same format as lib/slids.mk's print-bins).
print-bins:
	@echo "$(abspath $(TARGET)) $(CURDIR)"

-include $(DEPS)
