.DEFAULT_GOAL := all

TITLE       := Temple Run 2 PS3
APPID       := TRUN00002
CONTENTID   := UP0001-TRUN00002_00-TEMPLERUN2PS3001
TARGET      := templerun2_ps3

include $(PSL1GHT)/ppu_rules

CFLAGS      := -O2 -Wall -Wno-unused-function -Wno-unused-variable -mcpu=cell $(MACHDEP) -Isrc -Iout_build -I$(PSL1GHT)/ppu/include -I$(PORTLIBS)/include -I$(PS3DEV)/portlibs/ppu/include
LDFLAGS     := $(MACHDEP) -L$(PSL1GHT)/ppu/lib -L$(PORTLIBS)/lib -L$(PS3DEV)/portlibs/ppu/lib
LIBS        := -lrsx -lgcm_sys -laudio -lio -lsysutil -lsysmodule -lrt -llv2 -lm

CFILES      := $(wildcard src/*.c)
COBJS       := $(patsubst src/%.c,out_build/%.o,$(CFILES))
SHOBJS      := out_build/tr_vert.vpo.o out_build/tr_frag.fpo.o

all: $(TARGET).elf $(TARGET).self

pkg: $(TARGET).pkg

out_build/tr_vert.vpo.o: shaders/tr_vert.vp
	@mkdir -p out_build
	cgcomp -a -v $< out_build/tr_vert.vpo
	@printf '#pragma once\nextern const u8 tr_vert_vpo[];\n' > out_build/tr_vert_vpo.h
	bin2s -a 32 out_build/tr_vert.vpo | $(AS) -o $@

out_build/tr_frag.fpo.o: shaders/tr_frag.fp
	@mkdir -p out_build
	cgcomp -a -f $< out_build/tr_frag.fpo
	@printf '#pragma once\nextern const u8 tr_frag_fpo[];\n' > out_build/tr_frag_fpo.h
	bin2s -a 32 out_build/tr_frag.fpo | $(AS) -o $@

out_build/%.o: src/%.c out_build/tr_vert.vpo.o out_build/tr_frag.fpo.o
	@mkdir -p out_build
	$(CC) $(CFLAGS) -c $< -o $@

$(TARGET).elf: $(SHOBJS) $(COBJS)
	$(CC) $(LDFLAGS) $(SHOBJS) $(COBJS) $(LIBS) -o $@

clean:
	rm -rf out_build pkg $(TARGET).elf $(TARGET).self $(TARGET).pkg $(TARGET).gnpdrm.pkg
