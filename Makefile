CC      ?= gcc
CFLAGS  ?= -Wall -Wextra -Wpedantic -std=c11 -O2 -pthread -D_POSIX_C_SOURCE=200809L
LDFLAGS ?= -pthread -lm

SRCS = backend/main.c \
       backend/philosopher.c \
       backend/resource_hierarchy.c \
       backend/chandy_misra.c \
       backend/logger.c \
       backend/statistics.c

OBJS = $(SRCS:.c=.o)

ifeq ($(OS),Windows_NT)
  TARGET = backend/dp_sim.exe
else
  TARGET = backend/dp_sim
endif

.PHONY: all clean asan tsan debug test

all: $(TARGET)

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDFLAGS)

debug: CFLAGS = -Wall -Wextra -Wpedantic -std=c11 -g -O1 -pthread -D_POSIX_C_SOURCE=200809L
debug: $(TARGET)

# AddressSanitizer + UndefinedBehaviorSanitizer (recommended on Linux: Ubuntu / Kali)
asan: CFLAGS = -Wall -Wextra -Wpedantic -std=c11 -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -pthread -D_POSIX_C_SOURCE=200809L
asan: LDFLAGS = -fsanitize=address,undefined -pthread -lm
asan: $(TARGET)

# ThreadSanitizer (recommended on Linux for data-race verification)
tsan: CFLAGS = -Wall -Wextra -Wpedantic -std=c11 -g -O1 -fno-omit-frame-pointer -fsanitize=thread -pthread -D_POSIX_C_SOURCE=200809L
tsan: LDFLAGS = -fsanitize=thread -pthread -lm
tsan: $(TARGET)

test: $(TARGET)
	bash tests/run_tests.sh

clean:
ifeq ($(OS),Windows_NT)
	-del /Q backend\*.o backend\dp_sim.exe 2>NUL
else
	rm -f backend/*.o backend/dp_sim
endif
