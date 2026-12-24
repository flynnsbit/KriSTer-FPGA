# Glass-faithful Verilator sim of kv260_dirtfox_top (NUM_CABS=1)
# Put verilator on PATH (override with: make VERILATOR=/path/to/verilator)
VERILATOR ?= verilator

R   := ../rtl
N   := ../ns2_rtl
T   := $(N)/third_party
OBJ := obj_dir

SRCS := \
	$(R)/kv260_dirtfox_top.sv \
	$(R)/kv260_clk_rst.sv \
	$(R)/kv260_ctrl_regs.sv \
	$(R)/kv260_video_out.sv \
	$(R)/ns2_axi_ddr4_mem.sv \
	$(N)/savestate/ss_m68k_park.sv \
	$(N)/savestate/ss_m6809_park.sv \
	$(N)/ns2_board.sv \
	$(N)/ns2_main.sv \
	$(N)/ns2_cpu.sv \
	$(N)/ns2_c148.sv \
	$(N)/ns2_key.sv \
	$(N)/ns2_video.sv \
	$(N)/ns2_c123.sv \
	$(N)/ns2_roz.sv \
	$(N)/ns2_c45.sv \
	$(N)/ns2_c169.sv \
	$(N)/ns2_c355.sv \
	$(N)/ns2_sprite_a.sv \
	$(N)/ns2_c65.sv \
	$(N)/ns2_c68.sv \
	$(N)/ns2_c139.sv \
	$(N)/ns2_m740.sv \
	$(N)/ns2_hd63705.v \
	$(N)/ns2_hd63705_ctrl.v \
	$(N)/ns2_hd63705_alu.v \
	$(N)/ns2_hd63705_regs.v \
	$(N)/ns2_sound.sv \
	$(N)/ns2_ym_fifo.sv \
	$(N)/ns2_c140.sv \
	$(N)/ns2_rom_cache.sv \
	$(N)/ns2_wram_cache.sv \
	$(N)/ns2_mem.sv \
	$(N)/ns2_bank_arb.sv \
	$(N)/ns2_tile_filter.sv \
	$(N)/ns2_controls.sv \
	$(T)/fx68k/fx68k.sv \
	$(T)/fx68k/fx68kAlu.sv \
	$(T)/fx68k/uaddrPla.sv \
	$(T)/mc6809/mc6809is.v \
	$(wildcard $(T)/jt51/hdl/*.v)

.PHONY: all sim run clean

all: $(OBJ)/Vkv260_dirtfox_top

# Verilator itself runs in Docker (hdlc/sim:osvb); that image has no C++
# compiler, so --cc only, then the host g++ links against a copied runtime.
VLT_ROOT := $(abspath vlt_root)

$(OBJ)/Vkv260_dirtfox_top: tb_kv260_dirtfox.cpp $(SRCS) Makefile
	rm -rf $(OBJ)
	verilator --cc --exe --no-timing --no-assert -O3 -j 8 --threads 1 \
		-CFLAGS "-O3 -std=c++17" \
		--x-assign fast --x-initial fast \
		-Wno-fatal -Wno-WIDTH -Wno-BLKANDNBLK -Wno-MULTIDRIVEN \
		-Wno-UNOPTFLAT -Wno-CASEINCOMPLETE -Wno-LATCH -Wno-BLKSEQ \
		-Wno-UNSIGNED -Wno-CMPCONST -Wno-SYMRSVDWORD -Wno-LITENDIAN \
		-Wno-ENUMVALUE -Wno-TIMESCALEMOD -Wno-REDEFMACRO \
		-I$(R) -I$(N) -I$(T)/fx68k -I$(T)/jt51/hdl \
		-GNUM_CABS=1 \
		--top-module kv260_dirtfox_top \
		--Mdir $(OBJ) \
		$(SRCS) tb_kv260_dirtfox.cpp -o Vkv260_dirtfox_top
	docker run --rm -v $(abspath ..):$(abspath ..) hdlc/sim:osvb \
		chown -R $(shell id -u):$(shell id -g) $(abspath $(OBJ))
	# Host g++ cannot consume the Docker-generated PCH (.gch include path).
	# Compile the model and the copied runtime directly.
	rm -f $(OBJ)/*.o $(OBJ)/Vkv260_dirtfox_top
	cd $(OBJ) && \
	  INC="-I. -I$(VLT_ROOT)/include -I$(VLT_ROOT)/include/vltstd" && \
	  DEF="-DVERILATOR=1 -DVM_COVERAGE=0 -DVM_SC=0 -DVM_TIMING=1 -DVM_TRACE=0 -DVM_TRACE_FST=0 -DVM_TRACE_VCD=0 -DVM_TRACE_SAIF=0 -DVM_VPI=0" && \
	  CXXFLAGS="-O3 -std=c++17 -fcoroutines -Wno-unused-parameter -Wno-unused-variable" && \
	  g++ $$CXXFLAGS $$INC $$DEF -c $(VLT_ROOT)/include/verilated.cpp -o verilated.o && \
	  g++ $$CXXFLAGS $$INC $$DEF -c $(VLT_ROOT)/include/verilated_dpi.cpp -o verilated_dpi.o && \
	  g++ $$CXXFLAGS $$INC $$DEF -c $(VLT_ROOT)/include/verilated_timing.cpp -o verilated_timing.o && \
	  g++ $$CXXFLAGS $$INC $$DEF -c $(VLT_ROOT)/include/verilated_threads.cpp -o verilated_threads.o && \
	  g++ $$CXXFLAGS $$INC $$DEF -c ../tb_kv260_dirtfox.cpp -o tb_kv260_dirtfox.o && \
	  fail=0; \
	  for f in Vkv260_dirtfox_top*.cpp; do \
	    g++ $$CXXFLAGS $$INC $$DEF -c "$$f" -o "$${f%.cpp}.o" & \
	  done; \
	  for job in $$(jobs -p); do wait $$job || fail=1; done; \
	  test $$fail -eq 0 && \
	  g++ -O3 -o Vkv260_dirtfox_top *.o -lz -pthread -latomic
	ln -sfn $(N)/63705.uc 63705.uc
	ln -sfn $(T)/fx68k/microrom.mem microrom.mem
	ln -sfn $(T)/fx68k/nanorom.mem nanorom.mem

sim: $(OBJ)/Vkv260_dirtfox_top

run: sim
	./$(OBJ)/Vkv260_dirtfox_top +verilator+noassert

clean:
	rm -rf $(OBJ) 63705.uc microrom.mem nanorom.mem
