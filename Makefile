ifndef PS5_PAYLOAD_SDK
$(error Set PS5_PAYLOAD_SDK to the installed SDK directory)
endif
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
CFLAGS += -std=gnu11 -O2 -Wall -Wextra -pthread
LDLIBS += -lkernel_sys -lSceSystemService -lSceUserService
all: ps5-playtime-control.elf
ps5-playtime-control.elf: src/main.c src/game_name.h src/web.h src/web_page.h
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)
clean:
	rm -f ps5-playtime-control.elf
.PHONY: all clean
