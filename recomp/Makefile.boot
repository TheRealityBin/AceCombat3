CC=gcc
CFLAGS=-O2 -g -w -I../src/runtime -Igen
GEN=$(wildcard gen/jp_funcs_*.c) gen/jp_table.c $(wildcard gen/jpo1_funcs_*.c) gen/jpo1_table.c
RT=../src/runtime/runtime.c ../src/runtime/bios.c ../src/runtime/hw.c ../src/runtime/interp.c ../src/runtime/gte_stub.c ../src/runtime/gpu_soft.c ../src/runtime/boot_main.c ../src/runtime/subtitles.c
OBJ=$(patsubst %.c,obj/%.o,$(notdir $(GEN) $(RT)))
vpath %.c gen ../src/runtime
ac3boot: $(OBJ)
	$(CC) -o $@ $^
obj/%.o: %.c ../src/runtime/psx_rt.h
	$(CC) $(CFLAGS) -c $< -o $@
